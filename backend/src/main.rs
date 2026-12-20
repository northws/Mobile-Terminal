mod protocol;
mod pty;
mod terminal;

use std::env;
use std::fs::File;
use std::io::{self, Read, Write};
use std::os::fd::{AsRawFd, FromRawFd};
use std::os::unix::process::ExitStatusExt;
use std::path::PathBuf;
use std::time::{Duration, Instant};

use serde::Deserialize;
use serde_json::json;
use warp_core::SessionId;
use warp_terminal::model::ansi::Processor;

use crate::pty::Pty;
use crate::terminal::Terminal;

#[derive(Deserialize)]
#[serde(tag = "type", rename_all = "snake_case")]
enum Request {
    Resize { columns: u16, rows: u16 },
    MuteBlock { id: u64 },
    Close,
}

fn main() {
    if let Err(error) = run() {
        eprintln!("Warp terminal backend: {error}");
        std::process::exit(1);
    }
}

fn run() -> io::Result<()> {
    const INITIAL_ROWS: u16 = 24;
    // The standalone backend keeps Warp's optional terminal features at their defaults.
    warp_core::features::mark_initialized();
    let mut random = [0; 8];
    File::open("/dev/urandom")?.read_exact(&mut random)?;
    let session = SessionId::from((u64::from_ne_bytes(random) >> 12) + 1);
    let home = env::var_os("HOME").map(PathBuf::from)
        .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, "HOME is missing"))?;
    let requested = env::var_os("WARP_START_DIRECTORY").map(PathBuf::from);
    let directory = requested.as_ref().filter(|path| path.is_absolute() && env::set_current_dir(path).is_ok());
    let mut terminal = Terminal::new(session, INITIAL_ROWS);
    let mut parser = Processor::new();
    let mut input = pty::duplicate(libc::STDIN_FILENO)?;
    let mut output = io::BufWriter::with_capacity(64 * 1024, io::stdout().lock());
    protocol::hello(&mut output, requested.is_some() && directory.is_none())?;
    output.flush()?;
    let mut pty = Pty::spawn(&home, directory.unwrap_or(&home), session, 80, INITIAL_ROWS)?;
    let status = relay(&mut input, &mut output, &mut pty, &mut parser, &mut terminal);
    if status.is_err() {
        pty.hangup();
        let _ = pty.child.kill();
        let _ = pty.child.wait();
    }
    protocol::event(&mut output, json!({"type":"exit", "code":status?}))?;
    output.flush()
}

// Install only after spawn so Bash and its jobs inherit their normal mask.
// try_wait before poll covers exits before the mask was installed.
fn child_notifications() -> Option<File> {
    unsafe {
        let mut set = std::mem::zeroed();
        libc::sigemptyset(&mut set);
        libc::sigaddset(&mut set, libc::SIGCHLD);
        let fd = libc::signalfd(-1, &set, libc::SFD_CLOEXEC | libc::SFD_NONBLOCK);
        if fd < 0 { return None; }
        let file = File::from_raw_fd(fd);
        if libc::pthread_sigmask(libc::SIG_BLOCK, &set, std::ptr::null_mut()) != 0 {
            return None;
        }
        Some(file)
    }
}

fn relay(
    input: &mut File,
    output: &mut impl Write,
    pty: &mut Pty,
    parser: &mut Processor,
    terminal: &mut Terminal,
) -> io::Result<i32> {
    let mut deadline: Option<Instant> = None;
    let mut notifications = child_notifications();
    let mut pending = Vec::new();
    let mut written = 0;
    let master = pty.master.as_raw_fd();
    unsafe {
        let flags = libc::fcntl(master, libc::F_GETFL);
        if flags < 0 || libc::fcntl(master, libc::F_SETFL, flags | libc::O_NONBLOCK) < 0 {
            return Err(io::Error::last_os_error());
        }
    }
    let mut bytes = [0; 32768];
    let mut check_exit = true;
    let mut fds = [
        libc::pollfd { fd: input.as_raw_fd(), events: libc::POLLIN, revents: 0 },
        libc::pollfd { fd: pty.master.as_raw_fd(), events: libc::POLLIN, revents: 0 },
        libc::pollfd { fd: notifications.as_ref().map_or(-1, AsRawFd::as_raw_fd), events: libc::POLLIN, revents: 0 },
    ];
    let mut exited = false;
    loop {
        if !exited && check_exit && pty.child.try_wait()?.is_some() {
            exited = true;
            // Drain queued output, but don't wait for descendants holding the slave.
            deadline = Some(Instant::now() + Duration::from_millis(200));
        }
        let timeout = [
            parser.sync_output_remaining_timeout(),
            deadline.map(|end| end.saturating_duration_since(Instant::now())),
            notifications.is_none().then_some(Duration::from_millis(250)),
            exited.then_some(Duration::ZERO),
        ].into_iter().flatten().min().map_or(-1, |d|
            d.as_nanos().div_ceil(1_000_000).min(i32::MAX as u128) as i32);
        fds[0].fd = if deadline.is_none() && pending.is_empty() { input.as_raw_fd() } else { -1 };
        fds[1].events = libc::POLLIN | if pending.is_empty() || exited { 0 } else { libc::POLLOUT };
        if unsafe { libc::poll(fds.as_mut_ptr(), 3, timeout) } < 0 {
            let error = io::Error::last_os_error();
            if error.kind() == io::ErrorKind::Interrupted { continue; }
            return Err(error);
        }
        check_exit = notifications.is_none() || fds[2].revents != 0;
        if fds[2].revents != 0 && let Some(source) = &mut notifications {
            let _ = source.read(&mut [0; 128]);
        }
        if exited && fds[1].revents == 0 { break; }
        if fds[1].revents & (libc::POLLIN | libc::POLLHUP | libc::POLLERR) != 0 {
            // Bound drain time and preserve raw/event ordering for screen transitions.
            let mut used = 0;
            let mut eof = false;
            for _ in 0..8 {
                match pty.master.read(&mut bytes[used..]) {
                    Ok(0) => { eof = true; break; }
                    Ok(count) => used += count,
                    Err(error) if error.raw_os_error() == Some(libc::EIO) => { eof = true; break; }
                    Err(error) if matches!(error.kind(), io::ErrorKind::WouldBlock | io::ErrorKind::Interrupted) => break,
                    Err(error) => return Err(error),
                }
                if used == bytes.len() { break; }
            }
            if used != 0 {
                protocol::write(output, protocol::TERMINAL, &bytes[..used])?;
                parser.parse_bytes(terminal, &bytes[..used], &mut io::sink());
            }
            if eof { break; }
        }
        if parser.sync_output_remaining_timeout().is_some_and(|timeout| timeout.is_zero()) {
            parser.finish_sync_output(terminal, &mut io::sink());
        }
        terminal.send_events(output)?;
        output.flush()?;
        if fds[0].revents != 0 {
            let close = match protocol::read(input)? {
                Some((protocol::TERMINAL, bytes)) => {
                    pending = bytes;
                    written = 0;
                    false
                }
                Some((protocol::JSON, bytes)) => match serde_json::from_slice(&bytes)? {
                    Request::Resize { columns, rows } => {
                        let rows = rows.clamp(4, 250);
                        pty.resize(columns.clamp(4, 500), rows)?;
                        terminal.resize(rows);
                        false
                    }
                    Request::MuteBlock { id } => { terminal.mute_block(id); false }
                    Request::Close => true,
                },
                Some(_) => return Err(io::Error::new(io::ErrorKind::InvalidData, "unknown frame kind")),
                None => true,
            };
            // A closed input stream or explicit Close ends the shell.
            if close {
                fds[0].fd = -1;
                pty.hangup();
                deadline = Some(Instant::now() + Duration::from_millis(800));
            }
        }
        if !exited && !pending.is_empty() {
            match pty.master.write(&pending[written..]) {
                Ok(count) => written += count,
                Err(error) if matches!(error.kind(), io::ErrorKind::WouldBlock | io::ErrorKind::Interrupted) => {}
                Err(error) if error.raw_os_error() == Some(libc::EIO) => break,
                Err(error) => return Err(error),
            }
            if written == pending.len() { pending.clear(); }
        }
        if deadline.is_some_and(|end| Instant::now() >= end) {
            let _ = pty.child.kill();
            break;
        }
    }
    parser.finish_sync_output(terminal, &mut io::sink());
    terminal.send_events(output)?;
    output.flush()?;
    if !exited { pty.hangup(); }
    let status = pty.child.wait()?;
    Ok(status.code().unwrap_or_else(|| 128 + status.signal().unwrap_or(0)))
}
