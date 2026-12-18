#!/usr/bin/env python3
"""Exercise the actual PTY with fragmented headers, resize, and bidirectional backpressure."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time

with tempfile.TemporaryDirectory() as out:
    binary = os.path.join(out, 'console')
    subprocess.run(['cc', '-std=c11', '-DUML_STDIN_GRACE_MS=700', '-Wall', '-Wextra', '-Werror',
                    str(Path(__file__).with_name('uml-console.c')), '-o', binary], check=True)
    child = '''import os, tty
tty.setraw(0)
os.write(1, b'ready')
remaining = 160 * 8192
while remaining:
    buf = os.read(0, min(8192, remaining))
    assert buf and buf == b'x' * len(buf)
    os.write(1, buf)
    remaining -= len(buf)
assert os.get_terminal_size(0) == (121, 37)
os.write(1, b'end')
'''
    with subprocess.Popen([binary, sys.executable, '-c', child], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE) as p:
        assert p.stdout.read(5) == b'ready'
        for byte in struct.pack('!IHH', 0, 121, 37):
            p.stdin.write(bytes([byte]))
            p.stdin.flush()
        output, _ = p.communicate((struct.pack('!I', 8192) + b'x' * 8192) * 160, timeout=20)
        assert p.returncode == 0 and output == b'x' * (160 * 8192) + b'end'
    # Close the slave before exit with queued input and unread output.
    detached = """import os, time, tty
tty.setraw(0)
os.write(1, b'ready')
time.sleep(.08)
os.write(1, b'z' * 8192)
os.close(0); os.close(1)
time.sleep(.8)
os._exit(37)
"""
    with subprocess.Popen([binary, sys.executable, '-c', detached], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE) as p:
        assert p.stdout.read(5) == b'ready'
        os.set_blocking(p.stdin.fileno(), False)
        payload = (struct.pack('!I', 8192) + b'x' * 8192) * 8
        while payload:
            try:
                payload = payload[os.write(p.stdin.fileno(), payload):]
            except BlockingIOError:
                break
        assert p.stdout.read(8192) == b'z' * 8192
        def cpu():
            fields = Path(f'/proc/{p.pid}/stat').read_text().split()
            return sum(map(int, fields[13:15])) / os.sysconf('SC_CLK_TCK')
        start = cpu()
        time.sleep(.5)
        seconds = cpu() - start
        print(f'PTY hangup CPU {seconds:.3f}s over 0.5s')
        assert seconds < .1 and p.wait(timeout=2) == 37
    # stdin closes after the PTY, with the child ignoring SIGHUP. Ordinary
    # unread pipe data must neither spin the relay nor mask the later hangup.
    for close_pty in (0, 1):
        sleeper = """import os, signal, sys, time
signal.signal(signal.SIGHUP, signal.SIG_IGN)
os.write(1, b'R')
if int(sys.argv[1]): os.close(0); os.close(1)
time.sleep(10)
"""
        with subprocess.Popen([binary, sys.executable, '-c', sleeper, str(close_pty)], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE) as p:
            try:
                assert p.stdout.read(1) == b'R'
                time.sleep(.2)
                if close_pty: p.stdin.write(b'pending')
                start = time.monotonic()
                p.stdin.close()
                assert p.wait(timeout=3) == 143 and time.monotonic() - start >= .6
            finally:
                if p.poll() is None: p.terminate()
    # A grandchild keeps both PTY descriptors open without producing data.
    # Waiting for POLLHUP alone would strand the relay.
    held = """import os, signal, time
signal.signal(signal.SIGHUP, signal.SIG_IGN)
if not os.fork():
    time.sleep(4)
    os._exit(0)
os.write(1, b'last')
os._exit(23)
"""
    with subprocess.Popen([binary, sys.executable, '-c', held], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as p:
        assert p.wait(timeout=2) == 23
        assert p.stdout.read() == b'last'
print('UML console PTY input, resize, backpressure and final output passed')
