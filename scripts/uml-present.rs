//! Receive Android-owned scanout buffers from the private UML renderer.
//! Only the local vtest process sends handles. UML itself sends integer IDs.
use crate::compositor::TawcState;
use smithay::backend::renderer::gles::GlesTexture;
use smithay::reexports::calloop::{
    channel, generic::Generic, Interest, LoopHandle, Mode, PostAction,
};
use std::io::{Read, Write};
use std::os::{
    fd::AsRawFd,
    unix::net::{UnixListener, UnixStream},
};
use std::sync::{
    atomic::{AtomicUsize, Ordering},
    mpsc,
};
use std::time::Duration;

#[link(name = "GLESv2")]
extern "C" {
    fn glFinish();
}

struct Buffer(*mut ndk_sys::AHardwareBuffer);
// AHardwareBuffer has thread-safe reference counting. Pass one owned reference
// to the GL thread. The renderer retains its own until the release reply.
unsafe impl Send for Buffer {}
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
    header: [u32; 4],
    buffer: Buffer,
    release: mpsc::SyncSender<u8>,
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
    loop {
        let mut words = [0u32; 4];
        for word in &mut words {
            let mut bytes = [0; 4];
            client.read_exact(&mut bytes)?;
            *word = u32::from_le_bytes(bytes);
        }
        let [xid, w, h, depth] = words;
        if xid == 0
            || w == 0
            || h == 0
            || w > 4096
            || h > 4096
            || w * h > 8388608
            || !matches!(depth, 24 | 32)
        {
            return Ok(());
        }
        let mut raw = std::ptr::null_mut();
        if unsafe { ndk_sys::AHardwareBuffer_recvHandleFromUnixSocket(fd, &mut raw) } != 0
            || raw.is_null()
        {
            return Ok(());
        }
        let buffer = Buffer(raw);
        let mut desc = unsafe { std::mem::zeroed() };
        unsafe { ndk_sys::AHardwareBuffer_describe(raw, &mut desc) };
        if (desc.width, desc.height, desc.layers, desc.format) != (w, h, 1, 1) {
            return Ok(());
        }
        let (release, done) = mpsc::sync_channel(1);
        if send
            .send(Request {
                header: words,
                buffer,
                release,
            })
            .is_err()
        {
            return Ok(());
        }
        let Ok(status) = done.recv_timeout(Duration::from_secs(3)) else {
            return Ok(());
        };
        client.write_all(&[status])?;
    }
}

fn present(state: &mut TawcState, req: &Request) -> bool {
    let [xid, w, h, depth] = req.header;
    let Some(xwin) = state.x11_surfaces.iter().find(|win| win.window_id() == xid) else {
        return false;
    };
    let Some(host) = state.x11_surface_host(xwin) else {
        return false;
    };
    if state.desktop_visible_host_id().as_ref() != Some(&host) {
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
    let rendered = crate::event_loop::render_visible_host(state);
    // Do not sample the buffer again after replying. The producer is free to
    // draw the next frame as soon as it receives the byte on the socket.
    unsafe { glFinish() };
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
    let (send, recv) = channel::channel::<Request>();
    handle.insert_source(recv, |ev, _, state| {
        if let channel::Event::Msg(req) = ev {
            let _ = req.release.send(u8::from(present(state, &req)));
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
