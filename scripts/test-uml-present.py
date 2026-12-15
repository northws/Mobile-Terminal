#!/usr/bin/env python3
"""Use a fresh local display, never the user's active X11 server."""
import os
from pathlib import Path
import subprocess
import tempfile

if not os.access("/tmp/.X11-unix", os.W_OK) and Path("/tmp/.X11-unix").exists():
    raise SystemExit("Xvfb requires a writable /tmp/.X11-unix for the private display")

with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / 'test-uml-present'
    subprocess.run(['cc', '-std=c11', '-D_GNU_SOURCE', '-Wall', '-Wextra', '-Werror',
                    Path(__file__).with_suffix('.c'), '-lxcb', '-o', binary], check=True)
    with subprocess.Popen(['Xvfb', '-displayfd', '1', '-nolisten', 'tcp', '-screen', '0', '128x128x24'],
                          stdout=subprocess.PIPE, text=True) as display:
        try:
            number = int(display.stdout.readline())
            env = dict(os.environ, DISPLAY=f':{number}', UMNETX_X11_PATH=f'/tmp/.X11-unix/X{number}')
            subprocess.run([binary], cwd=tmp, env=env, timeout=15, check=True)
        finally:
            display.terminate()
print('UML XCB presentation, 24/32-bit pixels, split rows and fallback passed')
