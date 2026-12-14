#!/usr/bin/env python3
"""Exercise the actual PTY with fragmented headers, resize, and bidirectional backpressure."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as out:
    binary = os.path.join(out, 'console')
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                    str(Path(__file__).with_name('uml-console.c')), '-o', binary], check=True)
    child = '''import os, tty
tty.setraw(0)
os.write(1, b'ready')
remaining = 32 * 8192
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
        output, _ = p.communicate((struct.pack('!I', 8192) + b'x' * 8192) * 32, timeout=20)
        assert p.returncode == 0 and output == b'x' * 262144 + b'end'
print('UML console PTY input, resize, backpressure and final output passed')
