#!/usr/bin/env python3
"""Regression for private display routes and idle CPU after a stream closes."""
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time


def guest_packet(port, flags, acknowledgement=0):
    # The BESS socket carries Ethernet packets. Display services use private gateway routes.
    ethernet = bytes.fromhex('020000000002 020000000001 0800')
    ip = struct.pack('!BBHHHBBH4s4s', 0x45, 0, 40, 1, 0, 64, 6, 0,
                     socket.inet_aton('10.0.2.15'), socket.inet_aton('10.0.2.2'))
    tcp = struct.pack('!HHIIBBHHH', 32000, port, 1 if flags == 2 else 2,
                      acknowledgement, 0x50, flags, 65535, 0, 0)
    return ethernet + ip + tcp


def cpu_seconds(process):
    fields = Path(f'/proc/{process.pid}/stat').read_text().split()
    return (int(fields[13]) + int(fields[14])) / os.sysconf('SC_CLK_TCK')


def exercise(process, listener, path, port):
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as guest:
        guest.settimeout(3)
        for _ in range(100):
            if process.poll() is not None:
                raise RuntimeError('umnetx exited before accepting BESS')
            try:
                guest.connect(path)
                break
            except (FileNotFoundError, ConnectionRefusedError):
                time.sleep(0.02)
        else:
            raise TimeoutError('BESS listener missing')
        disabled = 6000 if port == 4051 else 4051
        guest.sendall(guest_packet(disabled, 2))
        reset = guest.recv(2048)
        assert reset[47] & 4 and struct.unpack_from('!H', reset, 34)[0] == disabled, 'missing private route must reset'
        guest.sendall(guest_packet(port, 2))
        peer, _ = listener.accept()
        with peer:
            synack = guest.recv(2048)
            assert synack[47] & 0x12 == 0x12
            ack = (struct.unpack_from('!I', synack, 38)[0] + 1) & 0xffffffff
            guest.sendall(guest_packet(port, 16, ack))
            peer.sendall(b'hello')
            peer.shutdown(socket.SHUT_WR)
            data = bytearray()
            for _ in range(8):
                packet = guest.recv(2048)
                data.extend(packet[34 + (packet[46] >> 4) * 4:])
                if packet[47] & 1:
                    break
            else:
                raise AssertionError('missing FIN')
            assert data == b'hello'
            # Keep the guest end open. POLLIN on the host FD is now permanent.
            before = cpu_seconds(process)
            time.sleep(0.8)
            elapsed = cpu_seconds(process) - before
            assert process.poll() is None and elapsed < 0.2, f'busy after EOF: {elapsed:.2f}s CPU'
            print(f'umnetx port {port} delivered data and FIN, idle CPU {elapsed:.2f}s in 0.8s')


with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / 'umnetx'
    source = Path(tmp) / 'umnetx.cpp'
    shutil.copyfile(sys.argv[1], source)
    patch = Path(__file__).with_name('patch-umnetx.py')
    subprocess.run([sys.executable, patch, source], check=True)
    subprocess.run(['g++', '-std=c++17', '-O2', source, '-o', binary], check=True)
    for port, route in [(6000, 'UMNETX_X11_PATH'), (4050, 'UMNETX_VIRGL_PATH'), (4051, 'UMNETX_WAYLAND_PATH'), (4052, 'UMNETX_MEDIA_PATH')]:
        path = str(Path(tmp) / f'bess{port}')
        display = str(Path(tmp) / f'socket{port}')
        with socket.socket(socket.AF_UNIX) as listener:
            listener.bind(display)
            listener.settimeout(3)
            listener.listen(1)
            env = {k: v for k, v in os.environ.items() if not k.startswith('UMNETX_')}
            env.update({route: display, 'UMNETX_LOG_PATH': os.devnull})
            with subprocess.Popen([binary, '--listen', path], cwd=tmp, env=env) as helper:
                try:
                    exercise(helper, listener, path, port)
                finally:
                    helper.terminate()
