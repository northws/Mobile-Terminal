#!/usr/bin/env python3
"""Measure one animated SurfaceView from consecutive SurfaceFlinger --latency dumps."""
import argparse
from pathlib import Path


def measure(lines):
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
    if len(history) < 2 or not all(history):
        raise ValueError('need a populated baseline and subsequent snapshots of the same animated layer')
    # SurfaceFlinger can shorten its history at refresh rate changes. Without
    # overlap, missing entries look exactly like a long presentation stall.
    for index, (before, after) in enumerate(zip(history, history[1:]), 1):
        if not before.intersection(after):
            raise ValueError(f'gap before snapshot {index + 1}, increase sampling frequency')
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
    parser.add_argument('dumps', nargs='+', type=Path)
    args = parser.parse_args()
    for dump in args.dumps:
        try:
            print(dump.name, measure(dump.read_text().splitlines()))
        except ValueError as error:
            parser.error(f'{dump.name} {error}')
