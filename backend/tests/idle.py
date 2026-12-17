"""Linux relay idle measurements. Voluntary context switches are a wakeup proxy."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from session import Terminal


def snapshot(processes):
    ticks = switches = 0
    for process in processes:
        assert process.poll() is None
        base = Path('/proc') / str(process.pid)
        ticks += sum(map(int, (base / 'stat').read_text().split()[13:15]))
        status = (base / 'status').read_text().splitlines()
        switches += int(next(s.split()[1] for s in status if s.startswith('voluntary_ctxt_switches:')))
    return ticks, switches


def measure(label, processes):
    time.sleep(.25)
    start = snapshot(processes)
    time.sleep(3)
    end = snapshot(processes)
    print(label, len(processes), 'cpu_ms', (end[0]-start[0])*1000/os.sysconf('SC_CLK_TCK'),
          'voluntary_switches', end[1]-start[1], flush=True)


with tempfile.TemporaryDirectory() as home:
    console = str(Path(home) / 'console')
    subprocess.run(['cc', str(Path(__file__).parents[2] / 'scripts/uml-console.c'), '-o', console], check=True)
    for n in (1, 4, 8):
        tabs = [Terminal(sys.argv[1], home) for _ in range(n)]
        try:
            for tab in tabs:
                tab.until('prompt')
            measure('Bash', [tab.process for tab in tabs])
        finally:
            for tab in tabs:
                tab.close()
        consoles = [subprocess.Popen([console, '/bin/cat'], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE) for _ in range(n)]
        try:
            measure('UML console', consoles)
        finally:
            for p in consoles:
                p.terminate()
                p.wait(timeout=7)
