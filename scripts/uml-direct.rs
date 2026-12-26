//! A SurfaceView child layer is valid only for its original ANativeWindow.
//! Binder releases can arrive out of order and on arbitrary threads.
use super::{Retirement, Scanout};
use smithay::backend::renderer::ExternalBufferData;
use smithay::reexports::wayland_server::{protocol::wl_buffer::WlBuffer, Resource};
use smithay::utils::{Buffer, Physical, Rectangle, Size};
use std::ffi::c_void;
use std::os::fd::{FromRawFd, IntoRawFd, OwnedFd};
use std::sync::{Arc, OnceLock};
use std::sync::atomic::{AtomicI32, Ordering};
use std::time::{Duration, Instant};

type Ptr = *mut c_void;
type Submit = unsafe extern "C" fn(
    Ptr,
    Ptr,
    *mut ndk_sys::AHardwareBuffer,
    i32,
    Ptr,
    unsafe extern "C" fn(Ptr, i32),
);
#[link(name = "android")]
extern "C" {
    fn ASurfaceControl_createFromWindow(window: Ptr, name: *const libc::c_char) -> Ptr;
    fn ASurfaceControl_release(layer: Ptr);
    fn ASurfaceTransaction_create() -> Ptr;
    fn ASurfaceTransaction_delete(tx: Ptr);
    fn ASurfaceTransaction_setVisibility(tx: Ptr, layer: Ptr, visible: i8);
    fn ASurfaceTransaction_setZOrder(tx: Ptr, layer: Ptr, z: i32);
    fn ASurfaceTransaction_setGeometry(
        tx: Ptr,
        layer: Ptr,
        src: *const i32,
        dst: *const i32,
        transform: i32,
    );
    fn ASurfaceTransaction_setBufferTransparency(tx: Ptr, layer: Ptr, mode: i8);
    fn ASurfaceTransaction_reparent(tx: Ptr, layer: Ptr, parent: Ptr);
    fn ASurfaceTransaction_apply(tx: Ptr);
    fn ASurfaceTransaction_setOnComplete(tx: Ptr, context: Ptr, callback: unsafe extern "C" fn(Ptr, Ptr));
    fn ASurfaceTransactionStats_getLatchTime(stats: Ptr) -> i64;
}
// Completion latency includes callback dispatch. Never use the timing
// callback for buffer retirement, which remains release-fence driven.
struct Timing {
    submitted: Instant,
    monotonic: i64,
    queued_us: u64,
    pending: bool,
}

unsafe extern "C" fn on_present(context: Ptr, stats: Ptr) {
    let timing = Box::from_raw(context.cast::<Timing>());
    let complete = timing.submitted.elapsed().as_micros() as u64;
    let latch = ASurfaceTransactionStats_getLatchTime(stats);
    if latch < timing.monotonic { return; }
    static WINDOW: std::sync::Mutex<Vec<[u64; 4]>> = std::sync::Mutex::new(Vec::new());
    if let Ok(mut samples) = WINDOW.lock() {
        samples.push([timing.queued_us, ((latch - timing.monotonic) / 1000) as u64, complete, timing.pending as u64]);
        if samples.len() == 120 {
            let pending: u64 = samples.iter().map(|sample| sample[3]).sum();
            let mut p95 = [0; 3];
            for (field, value) in p95.iter_mut().enumerate() {
                samples.select_nth_unstable_by_key(113, |sample| sample[field]);
                *value = samples[113][field];
            }
            log::info!("UML-WL p95_us n=120 complete={} queue={} latch={} pending={}", p95[2], p95[0], p95[1], pending);
            samples.clear();
        }
    }
}

unsafe extern "C" fn on_release(context: Ptr, fd: i32) {
    let lease = Arc::from_raw(context.cast::<Retirement>());
    lease.displayed.store(true, std::sync::atomic::Ordering::Release);
    if fd >= 0 {
        let mut status = libc::pollfd { fd, events: libc::POLLIN, revents: 0 };
        if libc::poll(&mut status, 1, 0) == 1 && status.revents == libc::POLLIN {
            drop(OwnedFd::from_raw_fd(fd));
            return;
        }
        let sender = lease.notices.clone();
        if sender
            .send(super::Notice::Display(
                OwnedFd::from_raw_fd(fd),
                lease.clone(),
            ))
            .is_err()
        {
            lease.failed.store(true, std::sync::atomic::Ordering::Release);
        }
    }
}

#[derive(Default)]
pub struct Layer {
    surface: Ptr,
    frames: u64,
    geometry: Option<([i32; 4], [i32; 4])>,
    transparency: Option<i8>,
    parent_size: Option<Size<i32, Physical>>,
    background_only: bool,
}
impl Layer {
    pub fn active(&self) -> bool {
        !self.surface.is_null()
    }

    pub fn present(
        &mut self,
        window: Ptr,
        buffer: &WlBuffer,
        source: Rectangle<f64, Buffer>,
        dst: Rectangle<i32, Physical>,
        opaque: bool,
    ) -> bool {
        if window.is_null() {
            return false;
        }
        let Some(image) = buffer
            .data::<ExternalBufferData>()
            .and_then(|d| d.get::<Scanout>())
        else {
            return false;
        };
        let Some(lease) = &image.lease else {
            return false;
        };
        if source.loc.x != 0.0
            || source.loc.y != 0.0
            || source.size.w != image.size.w as f64
            || source.size.h != image.size.h as f64
        {
            return false;
        }
        static FN: OnceLock<Option<Submit>> = OnceLock::new();
        let Some(submit) = FN.get_or_init(|| unsafe {
            let submit = libloading::Library::new("libandroid.so")
                .ok()?
                .get::<Submit>(b"ASurfaceTransaction_setBufferWithRelease\0")
                .ok()
                .map(|f| *f);
            log::info!("UML-WL SurfaceControl release API={}", submit.is_some());
            submit
        }) else {
            return false;
        };
        let Ok(fence) = image.acquire.as_ref().map(OwnedFd::try_clone).transpose() else {
            return false;
        };
        unsafe {
            if self.surface.is_null() {
                self.surface = ASurfaceControl_createFromWindow(window, c"UML-WL direct".as_ptr());
                if self.surface.is_null() {
                    log::warn!("UML-WL SurfaceControl creation failed");
                    return false;
                }
            }
            let tx = ASurfaceTransaction_create();
            if self.geometry.is_none() {
                ASurfaceTransaction_setVisibility(tx, self.surface, 1);
                ASurfaceTransaction_setZOrder(tx, self.surface, 1);
            }
            let transparency = if image.alpha && !opaque { 1 } else { 2 };
            if self.transparency != Some(transparency) {
                ASurfaceTransaction_setBufferTransparency(tx, self.surface, transparency);
                self.transparency = Some(transparency);
            }
            let src = [0, 0, image.size.w, image.size.h];
            let target = [
                dst.loc.x,
                dst.loc.y,
                dst.loc.x + dst.size.w,
                dst.loc.y + dst.size.h,
            ];
            if self.geometry != Some((src, target)) {
                ASurfaceTransaction_setGeometry(tx, self.surface, src.as_ptr(), target.as_ptr(), 0);
                self.geometry = Some((src, target));
            }
            submit(
                tx,
                self.surface,
                image.buffer.0,
                fence.map_or(-1, IntoRawFd::into_raw_fd),
                Arc::into_raw(lease.clone()).cast_mut().cast(),
                on_release,
            );
            static MEASURE: OnceLock<bool> = OnceLock::new();
            if *MEASURE.get_or_init(|| std::env::var("UML_PRESENT_STATS").as_deref() == Ok("1")) {
                let pending = image.acquire.as_ref().is_some_and(|fence| {
                    use std::os::fd::AsRawFd;
                    let mut status = libc::pollfd { fd: fence.as_raw_fd(), events: libc::POLLIN, revents: 0 };
                    libc::poll(&mut status, 1, 0) == 0
                });
                let mut now = std::mem::zeroed();
                libc::clock_gettime(libc::CLOCK_MONOTONIC, &mut now);
                let timing = Timing {
                    submitted: Instant::now(),
                    monotonic: now.tv_sec * 1_000_000_000 + now.tv_nsec,
                    queued_us: image.received.elapsed().as_micros() as u64,
                    pending,
                };
                ASurfaceTransaction_setOnComplete(tx, Box::into_raw(Box::new(timing)).cast(), on_present);
            }
            ASurfaceTransaction_apply(tx);
            ASurfaceTransaction_delete(tx);
        }
        self.frames += 1;
        if self.frames == 1 || self.frames % 240 == 0 {
            log::info!(
                "UML-WL direct {}x{} frames={}",
                dst.size.w,
                dst.size.h,
                self.frames
            );
        }
        true
    }
    // SurfaceView needs a new parent buffer at each size change. Clear it
    // once so uncovered margins cannot expose an earlier EGL composition.
    pub fn parent_matches(&self, size: Size<i32, Physical>) -> bool {
        self.parent_size == Some(size)
    }
    pub fn needs_background(&self, size: Size<i32, Physical>) -> bool {
        !self.background_only || !self.parent_matches(size)
    }
    pub fn parent_submitted(&mut self, size: Option<Size<i32, Physical>>, direct: bool) {
        if !direct && !self.surface.is_null() {
            *self = Self::default();
        }
        self.parent_size = size;
        self.background_only = direct;
    }
}
impl Drop for Layer {
    fn drop(&mut self) {
        if self.surface.is_null() {
            return;
        }
        unsafe {
            let tx = ASurfaceTransaction_create();
            ASurfaceTransaction_setVisibility(tx, self.surface, 0);
            ASurfaceTransaction_reparent(tx, self.surface, std::ptr::null_mut());
            ASurfaceTransaction_apply(tx);
            ASurfaceTransaction_delete(tx);
            ASurfaceControl_release(self.surface);
        }
    }
}

// Load optional NDK symbols at runtime so the same library runs on API 29.
static VSYNC_TID: AtomicI32 = AtomicI32::new(0);

pub fn register_vsync_thread() {
    VSYNC_TID.store(unsafe { libc::gettid() }, Ordering::Release);
}

struct Hint {
    session: Ptr,
    target: i64,
    update: unsafe extern "C" fn(Ptr, i64) -> i32,
    report: unsafe extern "C" fn(Ptr, i64) -> i32,
    close: unsafe extern "C" fn(Ptr),
}
impl Hint {
    unsafe fn open() -> Option<Self> {
        let lib = libloading::Library::new("libandroid.so").ok()?;
        let manager = lib
            .get::<unsafe extern "C" fn() -> Ptr>(b"APerformanceHint_getManager\0")
            .ok()?();
        if manager.is_null() {
            return None;
        }
        let create = lib
            .get::<unsafe extern "C" fn(Ptr, *const i32, usize, i64) -> Ptr>(
                b"APerformanceHint_createSession\0",
            )
            .ok()?;
        let update = *lib
            .get(b"APerformanceHint_updateTargetWorkDuration\0")
            .ok()?;
        let report = *lib
            .get(b"APerformanceHint_reportActualWorkDuration\0")
            .ok()?;
        let close = *lib.get(b"APerformanceHint_closeSession\0").ok()?;
        let target = 8_333_333;
        let threads = [libc::gettid(), VSYNC_TID.load(Ordering::Acquire)];
        let mut session = std::ptr::null_mut();
        if threads[1] > 0 {
            session = create(manager, threads.as_ptr(), 2, target);
        }
        if session.is_null() {
            session = create(manager, threads.as_ptr(), 1, target);
        }
        if session.is_null() {
            log::warn!("UML-WL ADPF session unavailable");
            return None;
        }
        log::info!("UML-WL ADPF compositor session");
        Some(Self {
            session,
            target,
            update,
            report,
            close,
        })
    }
}
impl Drop for Hint {
    fn drop(&mut self) {
        unsafe { (self.close)(self.session) }
    }
}
pub fn with_hint<T>(period: Duration, render: impl FnOnce() -> T) -> T {
    thread_local! { static HINT: std::cell::RefCell<Option<Hint>> = std::cell::RefCell::new(unsafe { Hint::open() }); }
    HINT.with(|opt| {
        let mut opt = opt.borrow_mut();
        let Some(h) = opt.as_mut() else {
            return render();
        };
        let target = (period.as_nanos() as i64 / 4).clamp(2_000_000, 8_333_333);
        if target != h.target && unsafe { (h.update)(h.session, target) } == 0 {
            h.target = target;
        }
        let start = Instant::now();
        let result = render();
        if unsafe { (h.report)(h.session, start.elapsed().as_nanos().max(1) as i64) } != 0 {
            *opt = None;
        }
        result
    })
}
