#!/usr/bin/env python3
"""Measure SurfaceFlinger latency or check one settled direct-scanout window."""
import argparse
import re
from pathlib import Path


def check_geometry(lines, expected_buffer=None):
    view = None
    layers = {}
    layer = None
    for line in lines:
        match = re.search(r'GraphicsView\{.*? (\d+),(\d+)-(\d+),(\d+)', line)
        if match:
            left, top, right, bottom = map(int, match.groups())
            view = right - left, bottom - top
        if line.lstrip().startswith('Layer ['):
            layer = None
            if 'UML-WL direct#' in line:
                layer = 'direct'
            elif 'SurfaceView[' in line and '(BLAST)' in line:
                layer = 'parent'
            bounds = None
        if layer:
            match = re.search(r'bounds=\{([^}]+)\}', line)
            if match:
                bounds = tuple(map(float, match[1].split(',')))
            match = re.search(r'geomBufferSize=\[0 0 (\d+) (\d+)\]', line)
            if match:
                if layer in layers or not bounds or len(bounds) != 4:
                    raise ValueError('need bounds and one buffer per layer')
                layers[layer] = tuple(map(int, match.groups())), bounds
    if not view or min(view) <= 0 or layers.keys() != {'parent', 'direct'}:
        raise ValueError('need one GraphicsView, SurfaceView BLAST and UML-WL direct')
    parent, clip = layers['parent']
    direct, visible = layers['direct']
    if parent != view:
        raise ValueError(f'parent buffer {parent} does not match GraphicsView {view}')
    if expected_buffer is not None and direct != tuple(expected_buffer):
        raise ValueError(f'guest buffer {direct} does not match expected {tuple(expected_buffer)}')
    if expected_buffer is None and any(abs(actual - expected) > 2 for actual, expected in zip(direct, view)):
        raise ValueError(f'guest buffer {direct} does not match GraphicsView {view}')
    if any(abs(edge - limit) > 2 for edge, limit in zip(visible, clip)):
        raise ValueError(f'direct bounds {visible} do not fill the parent {clip}')
    return f'parent {parent}, direct {direct}, bounds aligned'


def read_history(lines, *, scrolling=False):
    history = []
    ready = {}
    for line in lines:
        fields = line.split()
        if not fields:
            continue
        if len(fields) == 1 and fields[0].isdigit():
            history.append(set())
        elif len(fields) == 3 and history:
            present = int(fields[1])
            if 0 < present < 2**63 - 1:
                history[-1].add(present)
                completed = int(fields[2])
                if 0 < completed <= present:
                    ready[present] = max(ready.get(present, 0), completed)
        elif len(fields) == 2 and len(history) == 1:
            # Optional /proc/uptime marker. Its clock includes deep sleep.
            continue
        else:
            raise ValueError('unexpected latency dump format')
    if scrolling:
        first = next((index for index, snapshot in enumerate(history) if snapshot), len(history))
        history = history[first:]
    if len(history) < 2 or not all(history):
        raise ValueError('need a populated baseline and subsequent snapshots of the same animated layer')
    # SurfaceFlinger can shorten its history at refresh rate changes. Without
    # overlap, missing entries look exactly like a long presentation stall.
    for index, (before, after) in enumerate(zip(history, history[1:]), 1):
        if not before.intersection(after):
            raise ValueError(f'gap before snapshot {index + 1}, increase sampling frequency')
    return history, ready


def measure_scroll(lines):
    history, _ = read_history(lines, scrolling=True)
    frames = sorted(set.union(*history))
    duration = frames[-1] - frames[0]
    if duration < 1_200_000_000:
        raise ValueError('insufficient scroll coverage, sample at least 1.2 seconds')
    intervals = sorted(second - first for first, second in zip(frames, frames[1:]))
    p95 = intervals[(95 * len(intervals) - 1) // 100]
    slow = sum(interval > 45_000_000 for interval in intervals)
    return (f'{len(frames)} frames in {duration/1e9:.3f} s, {len(intervals)*1e9/duration:.2f} FPS, '
            f'P95 {p95/1e6:.1f} ms, peak {intervals[-1]/1e6:.1f} ms, >45 ms {slow}')


def measure(lines):
    history, ready = read_history(lines)
    start = max(history[0])
    frames = sorted(t for t in set.union(*history) if start <= t <= start + 1_300_000_000)
    if frames[-1] - start < 1_200_000_000:
        raise ValueError('insufficient coverage, sample for at least 1.3 seconds')
    prev, current = max(zip(frames, frames[1:]), key=lambda pair: pair[1] - pair[0])
    peak, offset = (current - prev) / 1e6, (current - start) / 1e6
    result = f'{len(frames)-1} intervals, peak {peak:.1f} ms at +{offset:.1f} ms'
    if current in ready and prev in ready:
        result += (f', ready-to-present {(current-ready[current])/1e6:.1f} ms'
                   f' (previous {(prev-ready[prev])/1e6:.1f} ms)')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--geometry', action='store_true', help='check a single full-window Wayland AHB at native scale')
    mode.add_argument('--raster', nargs=2, type=int, metavar=('WIDTH', 'HEIGHT'),
                      help='check the expected guest buffer and full coverage of the Android surface')
    mode.add_argument('--scroll', action='store_true', help='measure a scroll after clearing the layer history')
    parser.add_argument('dumps', nargs='+', type=Path)
    args = parser.parse_args()
    for dump in args.dumps:
        try:
            lines = dump.read_text().splitlines()
            if args.geometry or args.raster:
                result = check_geometry(lines, args.raster)
            else:
                result = measure_scroll(lines) if args.scroll else measure(lines)
            print(dump.name, result)
        except ValueError as error:
            parser.error(f'{dump.name} {error}')
