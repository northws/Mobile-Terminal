#!/usr/bin/env python3
"""Exercise the packaged Debian Waypipe pair without a desktop or X server."""
from array import array
from contextlib import ExitStack
import os
import select
from pathlib import Path
import signal
import socket
import struct
import subprocess
import sys
import tarfile
import tempfile
import time


def msg(obj, opcode, *args):
    payload = b''
    for arg in args:
        if isinstance(arg, int):
            payload += struct.pack('<I', arg)
        else:
            text = arg.encode() + b'\0'
            payload += struct.pack('<I', len(text)) + text + bytes(-len(text) % 4)
    return struct.pack('<IHH', obj, opcode, 8 + len(payload)) + payload


def expect(sock, expected, want_fd=False):
    data = bytearray()
    descriptors = array('i')
    while len(data) < len(expected):
        part, aux, flags, _ = sock.recvmsg(len(expected) - len(data), socket.CMSG_SPACE(4))
        assert part and not flags & socket.MSG_CTRUNC, 'incomplete Wayland message'
        data.extend(part)
        for level, kind, fd in aux:
            assert level == socket.SOL_SOCKET and kind == socket.SCM_RIGHTS
            descriptors.frombytes(fd)
    assert data == expected and len(descriptors) == int(want_fd), (data, expected, descriptors)
    if want_fd:
        return descriptors[0]


def exercise(app, compositor):
    get_registry = msg(1, 1, 2)
    app.sendall(get_registry[:3])
    app.sendall(get_registry[3:])
    expect(compositor, get_registry)
    globals_ = msg(2, 0, 1, 'wl_shm', 1) + msg(2, 0, 2, 'wl_compositor', 4)
    compositor.sendall(globals_)
    expect(app, globals_)
    setup = (msg(2, 0, 1, 'wl_shm', 1, 3) + msg(2, 0, 2, 'wl_compositor', 4, 4) + msg(4, 0, 5))
    app.sendall(setup)
    expect(compositor, setup)
    with tempfile.TemporaryFile() as pool:
        pool.truncate(4096)
        create = msg(3, 0, 6, 4096) + msg(6, 0, 7, 0, 32, 32, 128, 1)
        app.sendmsg([create], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array('i', [pool.fileno()]))])
        fd = expect(compositor, create, want_fd=True)
        with os.fdopen(fd, 'rb', buffering=0) as shadow:
            assert not os.path.sameopenfile(shadow.fileno(), pool.fileno())
            for y, pixel in ((0, b'\x11\x22\x33\xff'), (17, b'\x44\x55\x66\xff')):
                pool.seek(y * 128)
                pool.write(pixel * 32)
                pool.flush()
                commit = msg(5, 1, 7, 0, 0) + msg(5, 9, 0, y, 32, 1) + msg(5, 6)
                app.sendall(commit)
                expect(compositor, commit)
                shadow.seek(0)
                pool.seek(0)
                assert shadow.read(4096) == pool.read(), 'damage not propagated before commit'
                release = msg(7, 0)
                compositor.sendall(release)
                expect(app, release)

    # A scanout has no FD. Exercise both independent object namespaces
    # and ensure no SHM bytes or descriptors leak into this transaction.
    announce = msg(2, 0, 3, 'uml_scanout_v1', 1)
    compositor.sendall(announce)
    expect(app, announce)
    bind = msg(2, 0, 3, 'uml_scanout_v1', 1, 10)
    create = msg(10, 0, 11, 0x12345678, 0xffffffff, 0, 42)
    attach = msg(5, 1, 11, 0, 0) + msg(5, 2, 0, 0, 32, 32) + msg(5, 6)
    app.sendall(bind + create[:5])
    app.sendall(create[5:] + attach)
    expect(compositor, bind + create + attach)
    compositor.sendall(msg(11, 0))
    expect(app, msg(11, 0))
    destroy = msg(11, 0) + msg(10, 1)
    app.sendall(destroy)
    expect(compositor, destroy)
    capabilities = msg(2, 0, 4, 'wl_data_device_manager', 3) + msg(2, 0, 5, 'wl_seat', 5)
    compositor.sendall(capabilities)
    expect(app, capabilities)
    devices = (msg(2, 0, 4, 'wl_data_device_manager', 3, 12) + msg(2, 0, 5, 'wl_seat', 5, 13) +
               msg(12, 1, 14, 13) + msg(12, 0, 15))
    app.sendall(devices)
    expect(compositor, devices)
    offer = 0xff000000
    mime = 'text/plain;charset=utf-8'
    selection = msg(14, 0, offer) + msg(offer, 0, mime) + msg(14, 5, offer)
    compositor.sendall(selection)
    expect(app, selection)
    for sender, receiver, request in [(app, compositor, msg(offer, 1, mime)), (compositor, app, msg(15, 1, mime))]:
        read_end, write_end = os.pipe()
        sender.sendmsg([request], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array('i', [write_end]))])
        os.close(write_end)
        remote = expect(receiver, request, want_fd=True)
        payload = '中文 Android Linux'.encode()
        with os.fdopen(remote, 'wb') as output:
            output.write(payload)
        with os.fdopen(read_end, 'rb', buffering=0) as source:
            assert select.select([source], [], [], 4)[0], 'clipboard pipe stalled'
            assert source.read(512) == payload, 'clipboard bytes changed'
            assert select.select([source], [], [], 4)[0] and source.read(1) == b'', 'missing clipboard EOF'


def stop(proc):
    try:
        os.killpg(proc.pid, signal.SIGTERM)
    except ProcessLookupError:
        pass
    proc.wait(timeout=5)


with tempfile.TemporaryDirectory() as tmp, ExitStack() as stack:
    root = Path(tmp)
    binary = root / 'waypipe'
    with tarfile.open(sys.argv[1]) as archive:
        binary.write_bytes(archive.extractfile('./uml-waypipe').read())
    binary.chmod(0o700)
    env = dict(os.environ, XDG_RUNTIME_DIR=tmp, WAYLAND_DISPLAY='test-compositor')
    env.pop('WAYLAND_SOCKET', None)
    listener = stack.enter_context(socket.socket(socket.AF_UNIX))
    listener.bind(str(root / 'test-compositor'))
    listener.listen(1)
    listener.settimeout(10)
    cmd = ['qemu-aarch64-static', '-L', '/usr/aarch64-linux-gnu', binary, '--no-gpu', '--threads', '1',
           '--compress', 'none', '--socket', root / 'transport']
    for name, args in [('transport', ['client']), ('test-app', ['--display', 'test-app', 'server', '--', 'sleep', '30'])]:
        process = subprocess.Popen(cmd + args, env=env, start_new_session=True)
        stack.callback(stop, process)
        for _ in range(200):
            if (root / name).is_socket():
                break
            assert process.poll() is None, 'Waypipe exited before listen'
            time.sleep(0.025)
        else:
            raise TimeoutError(name)
    # Multi-client mode probes the compositor once before accepting streams.
    with listener.accept()[0] as probe:
        probe.settimeout(5)
        assert not probe.recv(1)
    for _ in range(2):
        with socket.socket(socket.AF_UNIX) as app:
            app.settimeout(10)
            # bind(2) creates the directory entry before listen(2) is ready.
            for _ in range(100):
                try:
                    app.connect(str(root / 'test-app'))
                    break
                except ConnectionRefusedError:
                    assert process.poll() is None, 'Waypipe server exited'
                    time.sleep(0.025)
            else:
                raise TimeoutError('Waypipe display never accepted connections')
            app.sendall(msg(1, 0, 9))
            with listener.accept()[0] as compositor:
                compositor.settimeout(10)
                expect(compositor, msg(1, 0, 9))
                exercise(app, compositor)
    print('Wayland: two clients, fragmented registry, independent wl_shm FD, damage, scanout, release and clipboard passed')
