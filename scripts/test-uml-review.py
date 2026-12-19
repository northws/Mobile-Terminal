#!/usr/bin/env python3
"""Run interleaved independent Android UML boots and retain each startup's measurements."""
import argparse
import csv
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys


DEFAULT_WORKLOADS = ('packed', 'spread', 'compute', 'syscall', 'mixed', 'revoke', 'cold')
WORKLOADS = DEFAULT_WORKLOADS + ('barrier',)
WIDTHS = (1, 2, 3, 4, 6, 8)


def parse_variant(spec):
    label, separator, directory = spec.partition('=')
    if not separator or not directory or not re.fullmatch(r'[A-Za-z0-9_.-]{1,64}', label):
        raise argparse.ArgumentTypeError('use LABEL=DIRECTORY')
    return label, str(Path(directory).resolve())


def parse_case(spec):
    workload, separator, width = spec.partition(':')
    if workload not in WORKLOADS or (separator and width not in map(str, WIDTHS)):
        raise argparse.ArgumentTypeError('use WORKLOAD or WORKLOAD:WIDTH')
    return workload, int(width) if width else None


def parse_tune(spec):
    label, separator, mask = spec.partition('=')
    if not separator or mask not in ('0', '1', '2', '3'):
        raise argparse.ArgumentTypeError('use LABEL=MASK with a mask from 0 to 3')
    return label, int(mask)


def ordered(items, start):
    offset = start % len(items)
    return items[offset:] + items[:offset]


def build_plan(cases, variants, starts, tunes):
    plan = []
    for start in range(starts):
        for workload, width in ordered(cases, start):
            for label, directory in ordered(variants, start):
                plan.append(dict(start=start + 1, workload=workload, width=width,
                                 variant=label, directory=directory, tune=tunes.get(label)))
    return plan


def identity(directory, guest):
    suffix = '16k' if guest == 16 else ''
    names = ('uml-console-bionic', 'parallel-initrd.gz', f'linux{suffix}-bionic', f'stub_exe{suffix}-bionic')
    checksums = {}
    for name in names:
        artifact = Path(directory) / name
        hasher = hashlib.sha256()
        try:
            with artifact.open('rb') as reader:
                for block in iter(lambda: reader.read(1024 * 1024), b''):
                    hasher.update(block)
        except OSError as error:
            raise SystemExit(str(error)) from error
        checksums[name] = hasher.hexdigest()
    return checksums


def summary_fields(log, name):
    for line in log:
        if line.startswith(name + ' '):
            yield dict(item.split('=', 1) for item in line.split()[1:])


def record_summary(folder, plan):
    rows = []
    tails = []
    for sequence, trial in enumerate(plan, 1):
        name = f'{sequence:04}-{trial["variant"]}-{trial["workload"]}-{trial["width"]}.log'
        path = folder / name
        if not path.is_file():
            continue
        lines = path.read_text(encoding='utf-8').splitlines()
        config = list(summary_fields(lines, 'steady_config'))
        summary = list(summary_fields(lines, 'steady_summary'))
        metadata = dict(sequence=sequence, start=trial['start'], variant=trial['variant'],
                        workload=trial['workload'], width=trial['width'], tune=trial['tune'], log=name)
        if (len(config) != 1 or len(summary) != 1 or summary[0].get('width') != str(trial['width']) or
                summary[0].get('workload') != trial['workload'] or 'steady PASS' not in lines):
            raise SystemExit(f'Invalid completed startup: {path}')
        residency = list(summary_fields(lines, 'steady_pages_summary'))
        if len(residency) != int(trial['workload'] in ('packed', 'spread')):
            raise SystemExit(f'Invalid residency summary: {path}')
        pages = residency[0] if residency else dict(pages_written='', pages_median='', pages_max='')
        rows.append({**metadata, **config[0], **summary[0], **pages})
        for row in summary_fields(lines, 'steady_latency_summary'):
            tails.append({**metadata, **row})
    for name, records in [('startup-summary.csv', rows), ('latency-summary.csv', tails)]:
        if records:
            with (folder / name).open('w', encoding='utf-8', newline='') as writer:
                csv_writer = csv.DictWriter(writer, fieldnames=tuple(records[0]))
                csv_writer.writeheader()
                csv_writer.writerows(records)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--variant', action='append', required=True, type=parse_variant)
    parser.add_argument('--tune', action='append', type=parse_tune, default=[], metavar='LABEL=MASK')
    parser.add_argument('--case', action='append', type=parse_case)
    parser.add_argument('--unit-kib', type=int, default=320, help='KiB per first-write unit')
    parser.add_argument('--prefault-kib', type=int, help='Limit fault-around for first-write trials')
    parser.add_argument('--cpus', type=int, default=4, choices=range(2, 9))
    parser.add_argument('--rounds', type=int, default=9, choices=range(1, 101), metavar='1..100')
    parser.add_argument('--starts', type=int, default=3, choices=range(1, 13), metavar='1..12')
    parser.add_argument('--resident-mib', type=int, default=0, choices=range(129), metavar='0..128')
    parser.add_argument('--spin-us', type=int, choices=(0, 3, 10, 20, 50))
    parser.add_argument('--guest-kib', type=int, default=4, choices=(4, 16))
    parser.add_argument('--mode', choices=('on', 'off'), default='on')
    parser.add_argument('--pin', action='store_true')
    parser.add_argument('--metrics', action='store_true')
    parser.add_argument('--adb-port', type=int)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--dry-run', action='store_true')
    args = parser.parse_args()
    labels = [label for label, _ in args.variant]
    if len(labels) != len(set(labels)):
        parser.error('Variant labels must be unique')
    tunes = dict(args.tune)
    if len(tunes) != len(args.tune) or not tunes.keys() <= set(labels):
        parser.error('Specify at most one --tune per declared variant')
    cases = [(workload, width or args.cpus) for workload, width in (args.case or [(name, None) for name in DEFAULT_WORKLOADS])]
    if len(cases) != len(set(cases)) or any(width not in WIDTHS or width > args.cpus for _, width in cases):
        parser.error('Workload/width combinations must be unique. Select widths that divide 96 up to the vCPU count.')
    if args.resident_mib and not any(workload == 'cold' for workload, _ in cases):
        parser.error('--resident-mib requires a cold case')
    if args.unit_kib < 1 or args.unit_kib % args.guest_kib or 96 * args.unit_kib > 128 * 1024:
        parser.error('Specify a positive, guest-page-aligned --unit-kib with a total of at most 128 MiB')
    if args.prefault_kib is not None and not 0 <= args.prefault_kib <= 1024:
        parser.error('--prefault-kib must be in 0..1024')
    if (args.prefault_kib is not None or args.unit_kib != 320) and not any(
            workload in ('packed', 'spread') for workload, _ in cases):
        parser.error('First-write options require a packed or spread case')
    plan = build_plan(cases, args.variant, args.starts, tunes)
    if args.dry_run:
        print(json.dumps(plan, indent=2))
        return
    if args.output is None:
        parser.error('--output is required unless --dry-run is used')
    runner = Path(__file__).resolve().with_name('test-uml-parallel.py')
    settings = dict(cpus=args.cpus, rounds=args.rounds, guest_kib=args.guest_kib, mode=args.mode,
                    pin=args.pin, metrics=args.metrics, resident_mib=args.resident_mib, spin_us=args.spin_us,
                    unit_kib=args.unit_kib, prefault_kib=args.prefault_kib,
                    adb_serial=os.getenv('ANDROID_SERIAL'), adb_port=args.adb_port, plan=plan,
                    runner_sha256=hashlib.sha256(runner.read_bytes()).hexdigest(),
                    artifacts={label: identity(directory, args.guest_kib) for label, directory in args.variant})
    args.output.mkdir(parents=True, exist_ok=True)
    manifest = args.output / 'matrix.json'
    if manifest.exists():
        if json.loads(manifest.read_text(encoding='utf-8')) != settings:
            raise SystemExit('Existing measurement directory has different inputs. Choose another --output.')
    elif any(args.output.iterdir()):
        raise SystemExit('Select an empty output directory')
    else:
        manifest.write_text(json.dumps(settings, indent=2) + '\n', encoding='utf-8')
    for sequence, trial in enumerate(plan, 1):
        label, workload, width = (trial[field] for field in ('variant', 'workload', 'width'))
        path = args.output / f'{sequence:04}-{label}-{workload}-{width}.log'
        if path.is_file():
            print(f'Reuse {path.name}', flush=True)
            continue
        print(f'Boot {sequence}/{len(plan)} {label} {workload} width={width}', flush=True)
        command = [sys.executable, str(runner), '--dir', trial['directory'], '--label', label,
                   '--mode', args.mode, '--steady', workload, '--rounds', str(args.rounds),
                   '--cpus', str(args.cpus), '--guest-kib', str(args.guest_kib), '--width', str(width)]
        for flag, value in [('--adb-port', args.adb_port), ('--spin-us', args.spin_us), ('--tune', trial['tune']),
                            ('--resident-mib', args.resident_mib if workload == 'cold' else None)]:
            if value is not None:
                command.extend((flag, str(value)))
        if args.pin:
            command.append('--pin')
        if workload in ('packed', 'spread'):
            command.extend(('--steps', str(args.unit_kib // args.guest_kib)))
            if args.prefault_kib is not None:
                command.extend(('--prefault-kib', str(args.prefault_kib)))
        if args.metrics:
            command.append('--metrics')
        pending = path.with_suffix('.partial')
        with pending.open('w', encoding='utf-8', newline='\n') as writer:
            writer.write(f'started_utc={datetime.now(timezone.utc).isoformat()}\n')
            writer.flush()
            env = dict(os.environ, PYTHONIOENCODING='utf-8')
            result = subprocess.run(command, stdout=writer, stderr=subprocess.STDOUT, env=env)
        if result.returncode:
            raise SystemExit(f'Boot failed, see {pending}. Re-run the same command to retry the first incomplete boot.')
        pending.replace(path)
        record_summary(args.output, plan)
    record_summary(args.output, plan)


if __name__ == '__main__':
    main()
