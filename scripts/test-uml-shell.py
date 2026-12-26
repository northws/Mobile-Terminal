#!/usr/bin/env python3
import fcntl
import os
import select
from pathlib import Path
import runpy
import signal
import socket
import struct
import termios
import threading
import tty


shell = runpy.run_path(str(Path(__file__).with_name('uml-shell')))
master, slave = os.openpty()
tty.setraw(slave)
errors = []


def run(channel):
    try:
        shell['relay'](channel, master)
    except ValueError as error:
        errors.append(str(error))


sender, peer = socket.socketpair()
with sender, peer:
    sender.settimeout(3)
    worker = threading.Thread(target=run, args=(peer,), daemon=True)
    worker.start()
    resize = struct.pack('!IHH', 0, 137, 49)
    payload = '跨页粘贴'.encode() + b'\x03\x00'
    frame = struct.pack('!I', len(payload)) + payload
    for byte in resize + frame:
        sender.sendall(bytes([byte]))
    sender.sendall(frame + frame)
    received = bytearray()
    while len(received) < len(payload) * 3:
        assert select.select([slave], [], [], 3)[0]
        received.extend(os.read(slave, 512))
    assert received == payload * 3
    rows, columns, _, _ = struct.unpack('HHHH', fcntl.ioctl(slave, termios.TIOCGWINSZ, bytes(8)))
    assert (rows, columns) == (49, 137)
    os.write(slave, payload)
    assert sender.recv(len(payload), socket.MSG_WAITALL) == payload
    sender.sendall(struct.pack('!I', 8193))
    worker.join(3)
    assert not worker.is_alive() and errors == ['invalid input length']
os.close(master)
os.close(slave)
ready, notify = os.pipe()
child = os.fork()
if child == 0:
    signal.signal(signal.SIGHUP, signal.SIG_IGN)
    signal.alarm(5)
    os.write(notify, b'1')
    signal.pause()
    os._exit(1)
os.close(notify)
assert os.read(ready, 1) == b'1'
os.close(ready)
shell['reap'](child)
try:
    os.waitpid(child, os.WNOHANG)
except ChildProcessError:
    pass
else:
    raise AssertionError('shell was not reaped')
print('UML shell fragmentation, multiplexed input, resize, invalid length and hangup passed')
