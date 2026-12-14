#!/usr/bin/env python3
"""Regression for umnetx idle CPU after Xwayland closes its half of a stream."""
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time


def guest_packet(flags, acknowledgement=0):
    # The BESS socket carries Ethernet packets. Only the private X11 route is used.
    ethernet = bytes.fromhex('020000000002 020000000001 0800')
    ip = struct.pack('!BBHHHBBH4s4s', 0x45, 0, 40, 1, 0, 64, 6, 0,
                     socket.inet_aton('10.0.2.15'), socket.inet_aton('10.0.2.2'))
    tcp = struct.pack('!HHIIBBHHH', 32000, 6000, 1 if flags == 2 else 2,
                      acknowledgement, 0x50, flags, 65535, 0, 0)
    return ethernet + ip + tcp


def cpu_seconds(process):
    fields = Path(f'/proc/{process.pid}/stat').read_text().split()
    return (int(fields[13]) + int(fields[14])) / os.sysconf('SC_CLK_TCK')


def exercise(process, listener, path):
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
        guest.sendall(guest_packet(2))
        peer, _ = listener.accept()
        with peer:
            synack = guest.recv(2048)
            assert synack[47] & 0x12 == 0x12
            ack = (struct.unpack_from('!I', synack, 38)[0] + 1) & 0xffffffff
            guest.sendall(guest_packet(16, ack))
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
            print(f'umnetx delivered data and FIN, idle CPU {elapsed:.2f}s in 0.8s')


with tempfile.TemporaryDirectory() as tmp, socket.socket(socket.AF_UNIX) as listener:
    path = str(Path(tmp) / 'bess')
    display = str(Path(tmp) / 'X0')
    listener.bind(display)
    listener.settimeout(3)
    listener.listen(1)
    binary = Path(tmp) / 'umnetx'
    source = Path(tmp) / 'umnetx.cpp'
    shutil.copyfile(sys.argv[1], source)
    patch = Path(__file__).with_name('patch-umnetx.py')
    subprocess.run([sys.executable, patch, source], check=True)
    subprocess.run(['g++', '-std=c++17', '-O2', source, '-o', binary], check=True)
    env = {**os.environ, 'UMNETX_X11_PATH': display, 'UMNETX_LOG_PATH': os.devnull}
    with subprocess.Popen([binary, '--listen', path], cwd=tmp, env=env) as helper:
        try:
            exercise(helper, listener, path)
        finally:
            helper.terminate()
