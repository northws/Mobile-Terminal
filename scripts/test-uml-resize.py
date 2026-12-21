"""Regression cases for the two clocks reported by SurfaceFlinger."""
import runpy
from pathlib import Path

analyzer = runpy.run_path(str(Path(__file__).with_name('analyze-uml-resize.py')))
measure = analyzer['measure']
check_geometry = analyzer['check_geometry']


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


maximized = """GraphicsView{abc VFE...... .F...... 0,0-3200,2052}
  Layer [42] UML-WL direct#42
    bounds={0,84,2136,3200}
      geomBufferSize=[0 0 3200 2053]
  Layer [40] abc SurfaceView[preview/MainActivity](BLAST)#40
    bounds={0,84,2136,3200}
      geomBufferSize=[0 0 3200 2052]"""
check_geometry(maximized.splitlines())
for invalid in (
    maximized.replace('3200 2052', '2430 1705'),
    maximized.replace('3200 2053', '2431 1707'),
    maximized.replace('0,84,2136,3200', '385,257,1789,2430', 1),
    maximized.replace('UML-WL direct', 'other'),
):
    try:
        check_geometry(invalid.splitlines())
    except ValueError:
        continue
    raise AssertionError('accepted stale or incomplete scanout')
