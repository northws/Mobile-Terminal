#!/usr/bin/env python3
"""Analyze a single Chromium UML_VIDEO_TRACE=1 run, using guest TimeTicks only."""
import argparse
from collections import Counter, defaultdict
import json
from math import ceil
from pathlib import Path


def distribution(values):
    values = sorted(values)
    return {f"p{q}_us": values[ceil(len(values)*q/100)-1] for q in (50, 95, 99)} if values else {}


def analyze(lines):
    frames = defaultdict(list)
    submit = defaultdict(list)
    present = defaultdict(list)
    identities = Counter()
    tokens = Counter()
    for line in lines:
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "UML-Frame":
            pid, stream, seq, pts, mailbox, post, start, end = map(int, parts[1:])
            frames[pid, stream].append((seq, pts, mailbox, post, start, end))
            identities[pts, mailbox] += 1
        elif parts[0] == "UML-Viz":
            pid, token, pts, mailbox, when = map(int, parts[1:])
            submit[pts, mailbox].append((pid, token, when))
            tokens[pid, token] += 1
        elif parts[0] == "UML-Present":
            pid, token, received, draw, feedback, flags = map(int, parts[1:])
            present[pid, token].append((received, draw, feedback, flags))
    for (pid, stream), batch in frames.items():
        batch.sort()
        origin = batch[0][1]
        for phase in ("startup", "steady"):
            stats = Counter()
            samples = defaultdict(list)
            gap = longest = 0
            previous = None
            for seq, pts, mailbox, post, start, end in batch:
                if (pts - origin < 10_000_000) != (phase == "startup"):
                    continue
                stats["imports"] += 1
                if not 0 < post <= start <= end:
                    stats["bad_clock"] += 1
                    continue
                samples["queue"].append(start-post)
                samples["import"].append(end-start)
                if end-post > 16667:
                    stats["over_budget"] += 1
                key = pts, mailbox
                if not submit[key]:
                    gap = gap+1 if previous == seq-1 else 1
                    longest = max(longest, gap)
                    previous = seq
                    stats["no_submit"] += 1
                    samples["no_submit_queue"].append(start-post)
                    continue
                if identities[key] != 1 or len(submit[key]) != 1:
                    stats["ambiguous_image"] += 1
                    continue
                renderer, token, when = submit[key][0]
                if when < end:
                    stats["bad_clock"] += 1
                    continue
                samples["to_submit"].append(when-end)
                stats["submitted"] += 1
                feedbacks = present[renderer, token]
                if tokens[renderer, token] != 1 or len(feedbacks) != 1:
                    stats["unresolved_feedback"] += 1
                    continue
                received, draw, feedback, flags = feedbacks[0]
                if not when <= received <= draw <= feedback:
                    stats["missing_or_unordered_timing"] += 1
                    continue
                stats["feedback"] += 1
                samples["viz_to_draw"].append(draw-received)
                samples["submit_to_feedback"].append(feedback-when)
                samples["post_to_feedback"].append(feedback-post)
            if stats:
                yield dict(pid=pid, stream=stream, phase=phase, longest_no_submit=longest,
                           **stats, **{k: distribution(v) for k, v in samples.items()})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    with parser.parse_args().log.open(encoding="utf-8", errors="replace") as source:
        print(json.dumps(list(analyze(source)), indent=2))
