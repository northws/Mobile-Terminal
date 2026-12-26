//! Receive Android-owned scanout buffers from the private UML renderer.
//! Only the local vtest process sends handles. UML itself sends integer IDs.
use crate::compositor::TawcState;
use crate::protocol::uml_scanout::server::uml_scanout_v1;
use smithay::backend::egl::fence::EGLFence;
use smithay::backend::renderer::gles::GlesTexture;
use smithay::backend::renderer::{
    gles::GlesRenderer, ExternalBuffer, ExternalBufferData, ExternalBufferImportError, Renderer,
};
use smithay::reexports::calloop::{
    channel, generic::Generic, Interest, LoopHandle, Mode, PostAction,
};
use smithay::reexports::wayland_server::{
    protocol::wl_buffer::WlBuffer, Client, DataInit, Dispatch, DisplayHandle, GlobalDispatch, New, Resource,
};
use smithay::utils::{Buffer as BufferCoord, Rectangle, Size};
use smithay::wayland::compositor::SurfaceData;
use std::io::{Read, Write};
use std::os::fd::OwnedFd;
use std::os::{
    fd::AsRawFd,
    unix::net::{UnixListener, UnixStream},
};
use std::sync::{
    atomic::{AtomicBool, AtomicUsize, Ordering},
    mpsc, Arc,
};
use std::time::{Duration, Instant};
pub use uml_scanout_v1::UmlScanoutV1;

// Only the compositor thread touches the table. Images are imported before
// acknowledging the renderer, so a failed import can still fall back to SHM.
#[derive(Default)]
pub struct Pending(
    std::collections::HashMap<[u32; 4], (Instant, Scanout)>,
    std::collections::VecDeque<(u64, Instant, GlesTexture, usize)>,
);
impl Pending {
    fn expire(&mut self) {
        self.1
            .retain(|(_, t, _, _)| t.elapsed() < Duration::from_secs(5));
        self.0
            .retain(|_, (t, _)| t.elapsed() < Duration::from_secs(15));
    }
}
// The wl_buffer and Smithay's last reference must both be gone. The GL
// context lives on the compositor thread, so defer the release fence to it.
#[path = "uml_direct.rs"]
pub mod direct;
enum Notice {
    Display(OwnedFd, Arc<Retirement>),
    Sampled(OwnedFd),
}
struct Retirement {
    notices: channel::Sender<Notice>,
    signal: Option<OwnedFd>,
    failed: AtomicBool,
    sampled: AtomicBool,
    displayed: AtomicBool,
}
impl Drop for Retirement {
    fn drop(&mut self) {
        // If a release fence could not be watched, discard this cache entry.
        if self.failed.load(Ordering::Acquire) {
            return;
        }
        if let Some(fd) = self.signal.take() {
            if self.sampled.load(Ordering::Acquire) {
                let _ = self.notices.send(Notice::Sampled(fd));
            } else if self.displayed.load(Ordering::Acquire) {
                // Each display fence holds its own Arc until signalled. An
                // abandoned frame with no consumer must not enter the pool.
                released(&fd);
            }
        }
    }
}
fn released(fd: &OwnedFd) {
    let _ = rustix::io::write(fd, &1u64.to_ne_bytes());
}
struct Scanout {
    received: Instant,
    lease: Option<Arc<Retirement>>,
    buffer: Buffer,
    acquire: Option<OwnedFd>,
    texture: std::sync::Mutex<GlesTexture>,
    size: Size<i32, BufferCoord>,
    alpha: bool,
}
pub fn prepare_sample(buffer: &WlBuffer, renderer: &GlesRenderer) -> Result<(), &'static str> {
    let Some(image) = buffer.data::<ExternalBufferData>().and_then(|data| data.get::<Scanout>()) else {
        return Ok(());
    };
    if image.lease.as_ref().is_some_and(|lease| lease.sampled.load(Ordering::Acquire)) {
        return Ok(());
    }
    if let Some(fd) = &image.acquire {
        let ctx = renderer.egl_context();
        if unsafe { ctx.make_current() }.is_err() || fd.try_clone().ok().and_then(|fence| {
            EGLFence::import(ctx.display(), fence).and_then(|sync| sync.wait(ctx.display())).ok()
        }).is_none() {
            return Err("UML acquire fence failed");
        }
    }
    if let Some(lease) = &image.lease {
        lease.sampled.store(true, Ordering::Release);
    }
    Ok(())
}

impl ExternalBuffer for Scanout {
    fn dimensions(&self) -> Size<i32, BufferCoord> {
        self.size
    }
    fn has_alpha(&self) -> Option<bool> {
        Some(self.alpha)
    }
    fn y_inverted(&self) -> Option<bool> {
        Some(false)
    }
    fn as_any(&self) -> &dyn std::any::Any {
        self
    }
    fn import_gles(
        &self,
        _renderer: &mut GlesRenderer,
        _: Option<&SurfaceData>,
        _: &[Rectangle<i32, BufferCoord>],
    ) -> Option<Result<GlesTexture, ExternalBufferImportError>> {
        static IMPORTED: AtomicUsize = AtomicUsize::new(0);
        let n = IMPORTED.fetch_add(1, Ordering::Relaxed) + 1;
        if n <= 3 || n % 120 == 0 {
            log::info!(
                "UML-WL AHB import {}x{} count={}",
                self.size.w,
                self.size.h,
                n
            );
        }
        Some(Ok(self.texture.lock().unwrap().clone()))
    }
}
impl GlobalDispatch<UmlScanoutV1, ()> for TawcState {
    fn bind(
        _: &mut Self,
        _: &DisplayHandle,
        _: &Client,
        resource: New<UmlScanoutV1>,
        _: &(),
        init: &mut DataInit<'_, Self>,
    ) {
        init.init(resource, ());
    }
}
impl Dispatch<UmlScanoutV1, ()> for TawcState {
    fn request(
        state: &mut Self,
        _: &Client,
        resource: &UmlScanoutV1,
        request: uml_scanout_v1::Request,
        _: &(),
        _: &DisplayHandle,
        init: &mut DataInit<'_, Self>,
    ) {
        if let uml_scanout_v1::Request::CreateBuffer {
            id,
            key0,
            key1,
            key2,
            key3,
        } = request
        {
            state.uml_pending.expire();
            if let Some((_, image)) = state.uml_pending.0.remove(&[key0, key1, key2, key3]) {
                init.init(id, ExternalBufferData::new(image));
            } else {
                resource.post_error(0u32, "unknown or expired UML scanout");
            }
        }
    }
}

#[link(name = "GLESv2")]
extern "C" {
    fn glFinish();
    fn glFlush();
}

struct Buffer(*mut ndk_sys::AHardwareBuffer);
// AHardwareBuffer has thread-safe reference counting. Pass one owned reference
// to the GL thread. The renderer retains its own until the release reply.
unsafe impl Send for Buffer {}
// The pointer is immutable. All consumers hold their own strong reference.
unsafe impl Sync for Buffer {}
impl Clone for Buffer {
    fn clone(&self) -> Self {
        unsafe { ndk_sys::AHardwareBuffer_acquire(self.0) };
        Buffer(self.0)
    }
}
impl Drop for Buffer {
    fn drop(&mut self) {
        unsafe { ndk_sys::AHardwareBuffer_release(self.0) }
    }
}

pub struct Frame {
    pub xid: u32,
    pub size: (i32, i32),
    pub texture: GlesTexture,
    pub opaque: bool,
    pub drawn: std::rc::Rc<std::cell::Cell<bool>>,
}
struct Request {
    received: Instant,
    header: [u32; 4],
    texture_height: u32,
    token: Option<[u32; 4]>,
    buffer: Buffer,
    fence: Option<OwnedFd>,
    retired: Option<OwnedFd>,
    release: mpsc::SyncSender<u8>,
}

// API 31 added a stable, system-wide AHB allocation ID. On earlier
// Android versions never key imports by a recycled pointer or descriptor.
fn allocation_id(buffer: &Buffer) -> Option<u64> {
    type GetId = unsafe extern "C" fn(*mut ndk_sys::AHardwareBuffer, *mut u64) -> i32;
    static GET: std::sync::OnceLock<Option<GetId>> = std::sync::OnceLock::new();
    let get = GET
        .get_or_init(|| unsafe {
            let lib = libloading::os::unix::Library::this();
            lib.get::<GetId>(b"AHardwareBuffer_getId\0")
                .ok()
                .map(|f| *f)
        })
        .as_ref()?;
    let mut id = 0;
    (unsafe { get(buffer.0, &mut id) } == 0).then_some(id)
}
fn receive_metadata(client: &mut UnixStream) -> std::io::Result<([u32; 7], u64, Vec<OwnedFd>)> {
    use rustix::net::{recvmsg, RecvAncillaryBuffer, RecvAncillaryMessage, RecvFlags};
    let mut bytes = [0u8; rustix::cmsg_space!(ScmRights(2))];
    let mut control = RecvAncillaryBuffer::new(&mut bytes);
    let mut data = [0u8; 36];
    let r = recvmsg(&*client, &mut [std::io::IoSliceMut::new(&mut data)],
        &mut control, RecvFlags::CMSG_CLOEXEC)?;
    let mut fds = Vec::new();
    for msg in control.drain() {
        if let RecvAncillaryMessage::ScmRights(rights) = msg { fds.extend(rights); }
    }
    if r.bytes == 0 || r.flags.bits() as i32 & libc::MSG_CTRUNC != 0 {
        return Err(std::io::ErrorKind::InvalidData.into());
    }
    client.read_exact(&mut data[r.bytes..])?;
    let words = std::array::from_fn(|i| u32::from_le_bytes(data[i*4..i*4+4].try_into().unwrap()));
    Ok((words, u64::from_le_bytes(data[28..].try_into().unwrap()), fds))
}
// Keep the scanout bounds and cache policy in sync with uml-scanout-limits.h.
const SCANOUT_WAYLAND_PIXELS: usize = 10 << 20;
const SCANOUT_LEGACY_PIXELS: usize = 8 << 20;
const SCANOUT_BASE_CACHE_PIXELS: usize = 16 << 20;
fn scanout_cache_pixels(frame: usize) -> usize {
    SCANOUT_BASE_CACHE_PIXELS.max(3 * frame.min(SCANOUT_WAYLAND_PIXELS))
}

static ACTIVE: AtomicUsize = AtomicUsize::new(0);
fn receive(mut client: UnixStream, send: channel::Sender<Request>) -> std::io::Result<()> {
    let mut peer: libc::ucred = unsafe { std::mem::zeroed() };
    let mut len = std::mem::size_of_val(&peer) as libc::socklen_t;
    let fd = client.as_raw_fd();
    if unsafe {
        libc::getsockopt(
            fd,
            libc::SOL_SOCKET,
            libc::SO_PEERCRED,
            (&mut peer as *mut libc::ucred).cast(),
            &mut len,
        )
    } != 0
        || peer.uid != unsafe { libc::getuid() }
    {
        return Ok(());
    }
    client.set_read_timeout(Some(Duration::from_secs(30)))?;
    client.set_write_timeout(Some(Duration::from_secs(2)))?;
    let mut registry = std::collections::VecDeque::<(u64, Buffer, usize)>::new();
    let mut hits = 0u64;
    let (release, done) = mpsc::sync_channel(1);
    loop {
        let (metadata, id, fds) = receive_metadata(&mut client)?;
        let received = Instant::now();
        let mut words: [u32; 4] = metadata[..4].try_into().unwrap();
        let registration = if words[3] > 32 { words[3] & 0x30 } else { 0 };
        words[3] &= !registration;
        let [xid, w, h, depth] = words;
        if registration != 0 && (registration == 0x30 || depth <= 32 || depth & 4 == 0) {
            return Ok(());
        }
        let pixel_limit = if depth > 32 { SCANOUT_WAYLAND_PIXELS } else { SCANOUT_LEGACY_PIXELS };
        if xid == 0
            || w == 0
            || h == 0
            || w > 4096
            || h > 4096
            || (w * h) as usize > pixel_limit
            || !matches!(depth, 24 | 32 | 0x574c0000..=0x574c0001 | 0x574c0004..=0x574c0007 | 0x574c000c | 0x574c000e)
        {
            return Ok(());
        }
        let token = (depth > 32).then_some([xid, metadata[4], metadata[5], metadata[6]]);
        if registration == 0 && id != 0 { return Ok(()); }
        let index = registry.iter().position(|e| e.0 == id);
        if registration != 0 && (id == 0 || index.is_some() != (registration == 32)) {
            return Ok(());
        }
        let count = if depth > 32 && depth & 4 != 0 { 1 + usize::from(depth & 2 != 0) } else { 0 };
        if fds.len() != count { return Ok(()); }
        let mut fds = fds.into_iter();
        let (retired, fence) = (fds.next(), fds.next());
        let buffer = if let Some(i) = index {
            registry[i].1.clone()
        } else {
            let mut raw = std::ptr::null_mut();
            if unsafe { ndk_sys::AHardwareBuffer_recvHandleFromUnixSocket(fd, &mut raw) } != 0
                || raw.is_null()
            {
                return Ok(());
            }
            let buffer = Buffer(raw);
            if id != 0 && allocation_id(&buffer) != Some(id) {
                return Ok(());
            }
            buffer
        };
        let raw = buffer.0;
        let mut desc = unsafe { std::mem::zeroed() };
        unsafe { ndk_sys::AHardwareBuffer_describe(raw, &mut desc) };
        // Only a synchronized, opaque Turnip scanout can carry padded rows.
        // Smithay samples the wl_buffer's visible source in the full texture.
        let texture_height = if matches!(depth, 0x574c000c | 0x574c000e) {
            (h + 15) & !15
        } else {
            h
        };
        if (desc.width, desc.height, desc.layers, desc.format) != (w, texture_height, 1, 1) {
            return Ok(());
        }
        if send
            .send(Request {
                received,
                header: words,
                texture_height,
                token,
                buffer: buffer.clone(),
                retired,
                fence,
                release: release.clone(),
            })
            .is_err()
        {
            return Ok(());
        }
        let Ok(status) = done.recv_timeout(Duration::from_secs(3)) else {
            return Ok(());
        };
        if status == 1 && id != 0 {
            if let Some(i) = index {
                registry.remove(i);
                hits += 1;
                if hits == 1 || hits % 240 == 0 {
                    log::info!("UML-WL registry hits={hits}");
                }
            }
            let pixels = w as usize * texture_height as usize;
            registry.push_front((id, buffer, pixels));
            while registry.len() > 8 || registry.iter().map(|e| e.2).sum::<usize>() > scanout_cache_pixels(pixels) {
                registry.pop_back();
            }
        }
        client.write_all(&[status])?;
    }
}

fn present(state: &mut TawcState, req: &mut Request, retire: &channel::Sender<Notice>) -> bool {
    let [xid, w, h, depth] = req.header;
    if let Some(key) = req.token {
        state.uml_pending.expire();
        if state.uml_pending.0.len() >= 8 || state.uml_pending.0.contains_key(&key) {
            return false;
        }
        let Some(render) = state.render.get() else {
            return false;
        };
        let size = (w as i32, h as i32);
        let acquire = req.fence.take();
        let pool = &mut state.uml_pending.1;
        let id = req
            .retired
            .as_ref()
            .and_then(|_| allocation_id(&req.buffer));
        let hit = id
            .and_then(|id| pool.iter().position(|e| e.0 == id))
            .and_then(|i| pool.remove(i));
        static HITS: AtomicUsize = AtomicUsize::new(0);
        let texture = if let Some((_, _, tex, _)) = hit {
            let n = HITS.fetch_add(1, Ordering::Relaxed) + 1;
            if n == 1 || n % 240 == 0 {
                log::info!("UML-WL texture reuse count={}", n);
            }
            tex
        } else {
            // Drain deferred deletions on misses and the expiry timer only.
            if render.renderer.cleanup_texture_cache().is_err() { return false; }
            let renderer = &render.renderer;
            let display = renderer.egl_context().display().get_display_handle();
            let Ok(tex) = render.importer.import_ahb(
                renderer,
                **display,
                req.buffer.0,
                size.0,
                req.texture_height as i32,
            ) else { return false; };
            tex
        };
        if let Some(id) = id {
            let pixels = w as usize * req.texture_height as usize;
            let bytes = pixels * 4;
            while pool.len() >= 8 || pool.iter().map(|e| e.3).sum::<usize>() + bytes > scanout_cache_pixels(pixels) * 4 {
                pool.pop_front();
            }
            pool.push_back((id, Instant::now(), texture.clone(), bytes));
        }
        // The external GL texture owns a reference to the EGLImage storage.
        state.uml_pending.0.insert(
            key,
            (
                Instant::now(),
                Scanout {
                    received: req.received,
                    buffer: req.buffer.clone(),
                    acquire,
                    lease: req
                        .retired
                        .take()
                        .map(|fd| Arc::new(Retirement {
                            notices: retire.clone(),
                            signal: Some(fd),
                            failed: false.into(),
                            sampled: false.into(),
                            displayed: false.into(),
                        })),
                    texture: std::sync::Mutex::new(texture),
                    size: size.into(),
                    alpha: depth & 1 != 0,
                },
            ),
        );
        return true;
    }
    let Some(xwin) = state.x11_surfaces.iter().find(|win| win.window_id() == xid) else {
        return false;
    };
    let Some(host) = state.x11_surface_host(xwin) else {
        return false;
    };
    if !state
        .hosts
        .get(&host)
        .is_some_and(|h| h.egl_surface.is_some())
    {
        return false;
    }
    let Some(render) = state.render.get() else {
        return false;
    };
    let renderer = &render.renderer;
    if unsafe { renderer.egl_context().make_current() }.is_err() {
        return false;
    }
    let display = renderer.egl_context().display().get_display_handle();
    let size = (w as i32, h as i32);
    let Ok(texture) = render
        .importer
        .import_ahb(renderer, **display, req.buffer.0, size.0, size.1)
    else {
        return false;
    };
    let drawn = std::rc::Rc::new(std::cell::Cell::new(false));
    render.uml_frame = Some(Frame {
        xid,
        size,
        texture,
        opaque: depth == 24,
        drawn: drawn.clone(),
    });
    let rendered = crate::event_loop::render_host(state, host);
    // Do not sample the buffer again after replying. The producer is free to
    // draw the next frame as soon as it receives the byte on the socket.
    if let Some(render) = state.render.get() {
        render.uml_frame = None;
    }
    rendered && drawn.get()
}

pub fn listen(handle: &LoopHandle<'static, TawcState>) -> Result<(), Box<dyn std::error::Error>> {
    let path = format!(
        "{}/cache/uml-display.sock",
        crate::app_paths::get().data_dir
    );
    let _ = std::fs::remove_file(&path);
    let listener = UnixListener::bind(path)?;
    listener.set_nonblocking(true)?;
    use smithay::reexports::calloop::timer::{TimeoutAction, Timer};
    let interval = Duration::from_secs(5);
    handle.insert_source(Timer::from_duration(interval), move |_, _, state| {
        let had_textures = !state.uml_pending.1.is_empty() || !state.uml_pending.0.is_empty();
        state.uml_pending.expire();
        if had_textures {
            if let Some(render) = state.render.get() {
                let _ = render.renderer.cleanup_texture_cache();
            }
        }
        TimeoutAction::ToDuration(interval)
    })?;
    let (send, recv) = channel::channel::<Request>();
    let (retire, notices) = channel::channel::<Notice>();
    // A source owned by this loop must not keep the entire compositor alive.
    let events = handle.downgrade();
    handle.insert_source(notices, move |ev, _, state| {
        let fd = match ev {
            channel::Event::Msg(Notice::Sampled(fd)) => fd,
            channel::Event::Msg(Notice::Display(sync, lease)) => {
                // Keep the producer lease until the display fence signals.
                // Neither the Binder callback nor the renderer may block here.
                if let Some(events) = events.upgrade() {
                    let held = lease.clone();
                    if events
                        .insert_source(
                            Generic::new(sync, Interest::READ, Mode::Level),
                            move |_, _, _| {
                                let _held = &held;
                                Ok(PostAction::Remove)
                            },
                        )
                        .is_ok()
                    {
                        return;
                    }
                }
                lease.failed.store(true, Ordering::Release);
                return;
            }
            _ => return,
        };
        let Some(render) = state.render.get() else {
            return;
        };
        let ctx = render.renderer.egl_context();
        if unsafe { ctx.make_current() }.is_err() {
            return;
        }
        let fence = EGLFence::create(ctx.display()).and_then(|f| {
            unsafe { glFlush() };
            f.export()
        });
        if let Ok(sync) = fence {
            // Do not wait on the UI thread. Wake the producer only when all
            // prior sampling commands in this context have completed.
            let Some(events) = events.upgrade() else {
                return;
            };
            let _ = events.insert_source(
                Generic::new(sync, Interest::READ, Mode::Level),
                move |_, _, _| {
                    released(&fd);
                    Ok(PostAction::Remove)
                },
            );
        } else {
            unsafe { glFinish() };
            released(&fd);
        }
    })?;
    let completions = handle.downgrade();
    handle.insert_source(recv, move |ev, _, state| {
        if let channel::Event::Msg(mut req) = ev {
            let status = present(state, &mut req, &retire);
            // X11 reuses the texture immediately on ACK. Keep the reply
            // pending until GPU completion without blocking other windows.
            if req.token.is_none() {
                if let (Some(render), Some(events)) = (state.render.get(), completions.upgrade()) {
                    let ctx = render.renderer.egl_context();
                    if let Ok(sync) = EGLFence::create(ctx.display()).and_then(|f| {
                        unsafe { glFlush() };
                        f.export()
                    }) {
                        let reply = req.release.clone();
                        if events.insert_source(Generic::new(sync, Interest::READ, Mode::Level),
                            move |_, _, _| {
                                let _ = reply.send(u8::from(status));
                                Ok(PostAction::Remove)
                            }).is_ok() { return; }
                    }
                    unsafe { glFinish() };
                }
            }
            let _ = req.release.send(u8::from(status));
        }
    })?;
    handle.insert_source(
        Generic::new(listener, Interest::READ, Mode::Level),
        move |_, listener, _| {
            if let Ok((client, _)) = listener.accept() {
                if ACTIVE.load(Ordering::Relaxed) < 8 {
                    let tx = send.clone();
                    ACTIVE.fetch_add(1, Ordering::Relaxed);
                    if std::thread::Builder::new()
                        .name("uml-display".into())
                        .spawn(move || {
                            let _ = receive(client, tx);
                            ACTIVE.fetch_sub(1, Ordering::Relaxed);
                        })
                        .is_err()
                    {
                        ACTIVE.fetch_sub(1, Ordering::Relaxed);
                    }
                }
            }
            Ok(PostAction::Continue)
        },
    )?;
    Ok(())
}
