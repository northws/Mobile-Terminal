"""Regression cases for the two clocks reported by SurfaceFlinger."""
import runpy
from pathlib import Path

measure = runpy.run_path(str(Path(__file__).with_name('analyze-uml-resize.py')))['measure']


def frame(present, wait):
    return f'0 {present * 1000000} {(present - wait) * 1000000}'


baseline = ['16666666', frame(100, 13), '14.00 16.00']
rest = ['8333333', frame(100, 13), frame(175, 34), '0 9223372036854775807 0']
rest += [frame(t, 7) for t in range(200, 1410, 25)]
assert measure(baseline + rest) == ('50 intervals, peak 75.0 ms at +75.0 ms, '
                                    'ready-to-present 34.0 ms (previous 13.0 ms)')
for invalid in (baseline, baseline + rest[:4], baseline + rest[:1] + rest[2:]):
    try:
        measure(invalid)
    except ValueError:
        continue
    raise AssertionError('accepted incomplete history')
