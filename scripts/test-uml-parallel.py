#!/usr/bin/env python3
"""Boot an isolated UML initramfs on Android and check fixed-work trials."""
import argparse
from collections import defaultdict
from math import ceil
import os
from pathlib import Path
import re
from statistics import median
import subprocess


SAMPLER = r'''
observe() {
    while [ ! -f done ]; do
        for group in $(ps -A -o PID,CMD | awk '$2 == "uml-userspace" {print $1}'); do
            [ "$(readlink /proc/$group/exe)" = "$PWD/stub" ] || continue
            set -- /proc/$group/task/*/schedstat
            [ "$#" -eq "$expected_tasks" ] || continue
            while [ -e "/proc/$group/task/$group" ] && [ ! -f done ]; do
                read start rest < /proc/uptime
                sample=""
                scheduling=""
                for stat in "$@"; do
                    tid=${stat%/schedstat}
                    tid=${tid##*/}
                    read runtime queued slices rest < "$stat" || break 2
                    scheduling="$scheduling $tid=$runtime,$queued,$slices"
                    if [ "$tid" != "$group" ]; then
                        sample="$sample $tid=$runtime"
                    fi
                done
                read end rest < /proc/uptime
                echo "host $group $start $end$sample"
                echo "schedstat $group $start $end$scheduling"
                sleep 0.10
            done
        done
        sleep 0.05
    done
}
observe > samples 2>/dev/null &
observer=$!
'''


def report_scheduling(lines, group, tids):
    expected = {group, *tids}
    previous = None
    windows = 0
    totals = {'controller': [0, 0, 0], 'workers': [0, 0, 0]}
    for line in lines:
        if not line.startswith(f'schedstat {group} '):
            continue
        _, _, start, end, *values = line.split()
        current = {}
        for value in values:
            tid, _, counters = value.partition('=')
            fields = counters.split(',')
            if len(fields) != 3 or not all(field.isdecimal() for field in fields):
                break
            current[tid] = tuple(map(int, fields))
        if len(values) != len(expected) or current.keys() != expected:
            previous = None
            continue
        if previous:
            first, before = previous
            deltas = {tid: [new - old for new, old in zip(current[tid], before[tid])] for tid in expected}
            elapsed = round((float(end) - first + 0.01) * 1000)
            if elapsed >= 90 and all(min(row) >= 0 for row in deltas.values()):
                windows += 1
                for tid, row in deltas.items():
                    counters = totals['controller' if tid == group else 'workers']
                    for index, delta in enumerate(row):
                        counters[index] += delta
        previous = float(start), current
    if not windows:
        raise SystemExit('No complete scheduling counters. Check Android /proc schedstat support.')
    for role, (runtime, queued, slices) in totals.items():
        print(f'host_schedule role={role} windows={windows} cpu_ns={runtime} queue_ns={queued} slices={slices}')


def report_overlap(lines, cpus, require_overlap=True):
    previous = {}
    windows = []
    for line in lines:
        if not line.startswith('host '):
            continue
        _, group, start, end, *values = line.split()
        ticks = {tid: int(runtime) for tid, runtime in (value.split('=') for value in values)}
        if group in previous and len(ticks) == cpus:
            first, before = previous[group]
            if ticks.keys() == before.keys():
                elapsed = round((float(end) - first + 0.01) * 1000)
                deltas = [ticks[tid] - before[tid] for tid in ticks]
                if elapsed >= 90 and min(deltas) >= 0:
                    ratio = sum(deltas) / (elapsed * 1_000_000)
                    windows.append((ratio, group, elapsed, deltas, list(ticks)))
        previous[group] = float(start), ticks
    if not windows:
        raise SystemExit('No complete Android worker sample. Check /proc access or increase --steps.')
    ratio, group, elapsed, deltas, tids = max(windows)
    overlapping = sum(sample[0] > 1 for sample in windows)
    print(f'peak_tgid={group} window_upper_ms={elapsed} tids={tids} worker_cpu_ns={deltas} '
          f'overlap_lower={ratio:.2f} parallel_windows={overlapping}/{len(windows)}')
    selected = [sample for sample in windows if sample[1] == group and sample[4] == tids]
    runtime = sum(sum(sample[3]) for sample in selected)
    duration = sum(sample[2] for sample in selected)
    print(f'sampled_tgid={group} windows={len(selected)} worker_cpu_ns={runtime} '
          f'window_sum_upper_ms={duration} overlap_lower={runtime / (duration * 1_000_000):.2f}')
    report_scheduling(lines, group, tids)
    if require_overlap and sum(sample[0] >= 1.2 for sample in selected) < 2:
        raise SystemExit('Need two Android samples with worker CPU time at least 1.2 times wall time.')


def summarize(lines, args):
    samples = defaultdict(dict)
    for line in lines:
        if not line.startswith('sample '):
            continue
        fields = dict(pair.split('=') for pair in line.split()[1:])
        key = fields['type'], int(fields['workers'])
        trial = int(fields['round'])
        if trial in samples[key] or int(fields['pin']) != args.pin:
            raise SystemExit(f'Unexpected trial: {line}')
        samples[key][trial] = int(fields['wall_us']), int(fields['e2e_us'])
    kinds = {'openmp': ('openmp',), 'cold': ('pthread',), 'fault': ('pthread',)}.get(args.workload, ('pthread', 'fork'))
    for kind in kinds:
        for width in sorted({size for size in (1, 2, 4, args.cpus) if size <= args.cpus}):
            group = samples[kind, width]
            if group.keys() != set(range(args.rounds + 1)):
                raise SystemExit(f'Missing trials for {kind} x{width}')
            wall, total = zip(*(result for trial, result in group.items() if trial))
            if min(wall) <= 0 or any(full < timed for timed, full in zip(wall, total)):
                raise SystemExit(f'Invalid timings for {kind} x{width}. Increase --steps.')
            if width == 1:
                serial = median(wall)
            print(f'{kind} x{width} median_us={median(wall):g} range_us={min(wall)}..{max(wall)} '
                  f'e2e_us={median(total):g} speedup={serial / median(wall):.2f}')


def fields_for(lines, marker):
    for line in lines:
        if line.startswith(marker + ' '):
            yield dict(part.split('=', 1) for part in line[len(marker) + 1:].split())


def percentiles(values):
    values = sorted(values)
    return ' '.join(f'p{percentile}_us={values[ceil(len(values) * percentile / 100) - 1] / 1000:g}'
                    for percentile in (50, 95, 99, 100))


def summarize_steady(lines, args, guest):
    expected = dict(workload=args.steady, online=args.cpus, allowed=args.cpus, width=args.width,
                    rounds=args.rounds, steps=args.steps, units=96, page=guest, pin=int(args.pin),
                    resident_bytes=args.resident_mib * 1024 * 1024)
    unit_bytes = args.steps * guest
    dirty_bytes = unit_bytes * 96 if args.steady in ('packed', 'spread') else 0
    expected['fault_bytes'] = dirty_bytes
    expected['span_bytes'] = 95 * 8 * 1024 * 1024 + unit_bytes if args.steady == 'spread' else dirty_bytes
    headers = list(fields_for(lines, 'steady_config'))
    if (len(headers) != 1 or any(headers[0].get(key) != str(value) for key, value in expected.items()) or
            not re.fullmatch(r'[0-9a-f]{16}', headers[0].get('digest', ''))):
        raise SystemExit('Unexpected steady configuration. Rebuild the test initramfs.')
    samples = {}
    for row in fields_for(lines, 'steady_sample'):
        trial, width, wall, total = (int(row[field]) for field in ('round', 'width', 'wall_ns', 'e2e_ns'))
        if trial in samples or width != args.width or not 0 < wall <= total:
            raise SystemExit(f'Invalid steady sample: {row}')
        samples[trial] = wall, total
    if set(samples) != set(range(args.rounds + 1)):
        raise SystemExit('Missing steady samples')
    pages = {}
    for row in fields_for(lines, 'steady_pages'):
        trial, written, present = (int(row[field]) for field in ('round', 'written', 'present'))
        if (not dirty_bytes or trial in pages or written != dirty_bytes // guest or
                not written <= present <= expected['span_bytes'] // guest or
                (args.prefault_kib == 0 and present != written)):
            raise SystemExit(f'Invalid first-write residency: {row}')
        pages[trial] = present
    if dirty_bytes:
        if pages.keys() != samples.keys():
            raise SystemExit('Missing first-write residency. Rebuild the test initramfs.')
        del pages[0]
        print(f'steady_pages_summary pages_written={dirty_bytes // guest} '
              f'pages_median={median(pages.values()):g} pages_max={max(pages.values())}')
    wall, total = zip(*(samples[trial] for trial in range(1, args.rounds + 1)))
    print(f'steady_summary workload={args.steady} width={args.width} samples={len(wall)} '
          f'wall_median_us={median(wall) / 1000:g} wall_range_us={min(wall) / 1000:g}..{max(wall) / 1000:g} '
          f'e2e_median_us={median(total) / 1000:g}')
    event_values = {'revoke': [], 'restore': []}
    seen = set()
    for row in fields_for(lines, 'steady_latency'):
        trial, event, protect, ack = (int(row[field]) for field in ('round', 'event', 'protect_ns', 'ack_ns'))
        expected_action = 'restore' if event % 2 else 'revoke'
        if (args.steady != 'revoke' or (trial, event) in seen or not (1 <= trial <= args.rounds) or
                not (0 <= event < args.steps) or row['action'] != expected_action or protect <= 0 or ack < 0):
            raise SystemExit(f'Invalid revocation sample: {row}')
        seen.add((trial, event))
        event_values[expected_action].append((protect, ack, protect + ack))
    if args.steady == 'revoke':
        if len(seen) != args.rounds * args.steps:
            raise SystemExit('Missing revocation samples')
        for action, samples in event_values.items():
            for metric, values in zip(('mprotect', 'ack', 'combined'), zip(*samples)):
                print(f'steady_latency_summary action={action} metric={metric} n={len(values)} {percentiles(values)}')


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dir', type=Path, default=Path(os.getenv('WARP_BUILD_DIR', root / 'build')) / 'uml')
    parser.add_argument('--cpus', type=int, default=4, choices=range(1, 9))
    parser.add_argument('--rounds', type=int)
    parser.add_argument('--steps', type=int)
    parser.add_argument('--guest-kib', type=int, choices=[4, 16])
    parser.add_argument('--spin-us', type=int, choices=[0, 3, 10, 20, 50])
    parser.add_argument('--tune', type=int, choices=range(4), help='UML optimization mask for review comparisons')
    parser.add_argument('--mode', choices=['on', 'off', 'stock'], default='on')
    parser.add_argument('--ram-backing', choices=['auto', 'file', 'memfd'],
                        help='Select RAM backing and require the requested backend unless auto')
    parser.add_argument('--pin', action='store_true')
    workload = parser.add_mutually_exclusive_group()
    workload.add_argument('--stress', action='store_true')
    workload.add_argument('--futex', action='store_true')
    workload.add_argument('--map-pressure', action='store_true', help='Exercise at least 70,000 separate host mappings')
    workload.add_argument('--free-pages', action='store_true', help='Reclaim discarded ranges and verify live data')
    parser.add_argument('--no-adaptive-write', action='store_true')
    parser.add_argument('--no-reclaim', action='store_true')
    workload.add_argument('--workload', choices=['compute', 'syscall', 'openmp', 'cold', 'fault'])
    workload.add_argument('--steady', choices=['compute', 'syscall', 'mixed', 'packed', 'spread', 'revoke', 'cold', 'barrier'])
    parser.add_argument('--prefault-kib', type=int, help='Limit anonymous fault-around in KiB (0 disables)')
    parser.add_argument('--width', type=int, choices=[1, 2, 3, 4, 6, 8])
    parser.add_argument('--resident-mib', type=int, default=0)
    parser.add_argument('--observe', action='store_true')
    parser.add_argument('--metrics', action='store_true', help='Enable UML aggregate mapping measurements')
    parser.add_argument('--label', help='Identifier for a baseline or kernel variant')
    parser.add_argument('--adb-port', type=int)
    args = parser.parse_args()
    if args.free_pages and (args.no_reclaim or args.mode == 'stock'):
        parser.error('--free-pages requires page reporting')
    if args.mode == 'stock' and (args.no_adaptive_write or args.no_reclaim or args.ram_backing):
        parser.error('Memory policy overrides require a patched kernel')
    args.workload = args.workload or 'compute'
    active_workload = args.steady or args.workload
    if args.prefault_kib is not None and (active_workload not in ('packed', 'spread', 'fault') or
                                          not 0 <= args.prefault_kib <= 1024):
        parser.error('--prefault-kib requires a first-write workload and a value in 0..1024')
    if args.rounds is None:
        args.rounds = 9 if args.steady else 5
    if not 0 <= args.resident_mib <= 128 or (args.resident_mib and active_workload != 'cold'):
        parser.error('--resident-mib requires a cold workload and must be between 0 and 128')
    if not 1 <= args.rounds <= 100 or (args.steps is not None and not 1 <= args.steps <= 100000000):
        parser.error('Invalid rounds or steps')
    if args.width is not None and not args.steady:
        parser.error('--width is only available with --steady')
    args.width = args.width if args.width is not None else args.cpus
    if args.steady and (args.width > args.cpus or 96 % args.width):
        parser.error('Select a --width at most --cpus that divides 96 evenly')
    if args.observe and (args.mode != 'on' or args.width < 2 or args.stress or args.futex or
                         args.map_pressure or args.free_pages or active_workload == 'cold'):
        parser.error('--observe requires a parallel benchmark with at least two CPUs')
    if args.label and not re.fullmatch(r'[A-Za-z0-9_.-]{1,64}', args.label):
        parser.error('Invalid variant label')
    if (args.metrics or args.tune is not None) and args.mode == 'stock':
        parser.error('--metrics and --tune require a patched kernel')
    if args.steady == 'revoke' and args.steps is not None and not 2 <= args.steps <= 10000:
        parser.error('Revocation trials require 2 to 10,000 events per round')
    if args.steady == 'barrier' and args.steps is not None and args.steps > 4096:
        parser.error('Barrier trials allow at most 4,096 phases per round')
    adb = [os.getenv('WARP_ADB', 'adb')]
    if args.adb_port:
        adb += ['-P', str(args.adb_port)]
    if os.getenv('ANDROID_SERIAL'):
        adb += ['-s', os.environ['ANDROID_SERIAL']]

    def shell(command):
        return subprocess.check_output(adb + ['shell', '-n', command], text=True).strip()

    page = shell('getconf PAGE_SIZE')
    if page not in ('4096', '16384') or shell('getprop ro.product.cpu.abi') != 'arm64-v8a':
        raise SystemExit('Select an ARM64 Android device with 4 or 16 KiB pages')
    guest = args.guest_kib * 1024 if args.guest_kib else int(page)
    if guest < int(page):
        parser.error('UML page size must be at least the host page size')
    if args.steps is None:
        if args.steady:
            steps = {'syscall': 1000, 'mixed': 1000, 'cold': 1600, 'revoke': 128, 'barrier': 256,
                     'packed': 320 * 1024 // guest, 'spread': 320 * 1024 // guest}
            args.steps = steps.get(args.steady, 2666666)
        else:
            args.steps = {'syscall': 300, 'cold': 5000, 'fault': 1024 * 1024 // guest}.get(args.workload, 8000000)
    if args.workload == 'fault' and 32 * args.steps * guest > 128 * 1024 * 1024:
        parser.error('Limit fault trials to 128 MiB using --steps (pages per unit)')
    if args.steady in ('packed', 'spread') and 96 * args.steps * guest > 128 * 1024 * 1024:
        parser.error('Limit steady fault trials to 128 MiB using --steps (pages per unit)')
    suffix = '16k' if guest == 16384 else ''
    print(f'host_page={page} guest_page={guest} mode={args.mode} spin_us={args.spin_us}')
    if args.steady or args.label or args.metrics or args.tune is not None:
        print(f'variant={args.label or "local"} cpus={args.cpus} width={args.width} '
              f'steady={args.steady or "legacy"} metrics={int(args.metrics)} tune={args.tune}')
    files = {'linux': f'linux{suffix}-bionic', 'stub': f'stub_exe{suffix}-bionic',
             'console': 'uml-console-bionic', 'initrd': 'parallel-initrd.gz'}
    remote = shell('mktemp -d /data/local/tmp/mt-parallel.XXXXXXXX')
    if not re.fullmatch(r'/data/local/tmp/mt-parallel\.[a-zA-Z0-9]{8}', remote):
        raise SystemExit('Could not create an isolated device directory')
    try:
        for destination, source in files.items():
            path = str((args.dir / source).resolve(strict=True))
            if os.name == 'posix' and adb[0].endswith('.exe'):
                path = subprocess.check_output(['wslpath', '-w', path], text=True).strip()
            subprocess.run(adb + ['push', path, f'{remote}/{destination}'], check=True, stdout=subprocess.DEVNULL)
        option = '' if args.mode == 'stock' else f'parallel_stub={int(args.mode == "on")}'
        if args.ram_backing:
            option += f' uml_ram={args.ram_backing}'
        if args.tune is not None:
            option += f' uml_parallel_tune={args.tune}'
        if args.spin_us is not None:
            option += f' seccomp_spin={args.spin_us}'
        if args.prefault_kib is not None:
            option += f' prefault={args.prefault_kib * 1024}'
        if args.resident_mib:
            option += f' resident={args.resident_mib}'
        if args.steady:
            option += f' steady={args.steady}'
        if args.futex:
            option += ' futex=1'
        if args.map_pressure:
            option += ' map_pressure=1'
        if args.free_pages:
            option += ' free_pages=1'
        if args.no_reclaim:
            option += ' uml_reclaim=0'
        if args.no_adaptive_write:
            option += ' uml_adaptive_write=0'
        if args.metrics:
            option += ' uml_parallel_metrics=1=1 metrics_snapshot=1'
        placement = 'pin' if args.pin else 'free'
        script = f'''cd {remote} && chmod 700 console linux stub || exit 1
export HOME=$PWD TMPDIR=$PWD
expected_tasks={args.cpus + 1}
{SAMPLER if args.observe else ''}
timeout 180 ./console "$PWD/linux" umid=bench ncpus={args.cpus} mem=512M {option} seccomp=auto \
    stub_exe="$PWD/stub" initrd="$PWD/initrd" rdinit=/init workers={args.width} rounds={args.rounds} \
    steps={args.steps} placement={placement} stress={int(args.stress)} workload={args.workload} \
    panic=-1 con=null con0=fd:0,fd:1 2>kernel.log
status=$?
cat kernel.log
if [ -n "$observer" ]; then touch done; wait "$observer"; cat samples; fi
exit "$status"'''
        with subprocess.Popen(adb + ['shell', '-T', script], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              text=True, errors='replace') as process:
            lines = [line.strip() for line in process.stdout if line.strip()]
        print('\n'.join(lines))
        if process.returncode:
            raise SystemExit(f'ADB or UML console exited with status {process.returncode}')
        expected = '0' if args.cpus == 1 else f'0-{args.cpus - 1}'
        result = 'stress PASS' if args.stress else 'futex PASS' if args.futex else 'steady PASS' if args.steady else 'parallel PASS'
        if args.map_pressure:
            result = 'map pressure PASS'
        if args.free_pages:
            result = 'reclaim PASS'
        required = ['Userspace mode: SECCOMP', f'test online={expected}', 'test status=0', 'reboot: Power down', result]
        if args.ram_backing:
            actual = [line for line in lines if line.startswith('UML RAM backing: ')]
            allowed = ('file', 'memfd') if args.ram_backing == 'auto' else (args.ram_backing,)
            if len(actual) != 1 or actual[0] not in {f'UML RAM backing: {mode}' for mode in allowed}:
                raise SystemExit(f'Unexpected RAM backing for {args.ram_backing}: {actual}')
        pool = 'UML parallel stub: worker pool active'
        if args.mode != 'stock':
            required.append(f'UML CPUs online: {args.cpus}')
        elif any(line.startswith('UML CPUs online:') for line in lines):
            raise SystemExit('Use --mode off for the patched kernel or select an unpatched --dir.')
        if args.mode == 'on' and args.cpus > 1:
            required.append(f'UML parallel stub: enabled ({args.cpus} possible CPUs)')
            required.extend([pool, 'UML workers: active'])
        elif pool in lines or 'UML workers: active' in lines:
            raise SystemExit('Unexpected parallel stub activation')
        elif args.mode == 'on':
            required.append('UML parallel stub: unavailable (1 possible CPUs)')
        if args.workload == 'cold':
            required.append(f'cold resident_bytes={args.resident_mib * 1024 * 1024}')
        if args.no_reclaim and 'Free page reporting enabled' in lines:
            raise SystemExit('Unexpected page reporting activation')
        if args.stress:
            required.append(f'stress cpus={args.cpus} page={guest}')
        elif args.free_pages:
            reports = list(fields_for(lines, 'reclaim_sample'))
            if ([row.get('trial') for row in reports] != ['1', '2'] or
                    any(int(row['page']) != guest or int(row['delta']) < 16 << 20 for row in reports)):
                raise SystemExit('Invalid free page reporting counters')
        elif args.map_pressure:
            required.extend(f'map_pressure pass={number} pages=70000 page={guest}' for number in (1, 2))
            layouts = list(fields_for(lines, 'map_distribution'))
            if len(layouts) != 3 or any(int(row['pages']) != (32 << 20) // guest or
                                       not 0 < int(row['runs']) <= int(row['pages']) for row in layouts):
                raise SystemExit('Invalid physical run measurements')
            print('host_map_recycles=' + str(lines.count('UML host mappings recycled after ENOMEM')))
        elif args.futex:
            required += [f'futex cpus={min(args.cpus, 4)} page={guest}',
                         'futex atomic private/shared/alias counts PASS', 'futex wake comparison PI robust COW PASS']
            remaps = list(fields_for(lines, 'futex remap'))
            if (len(remaps) != 1 or remaps[0].get('passes') != '64' or remaps[0].get('unmapped_checks') != '64'
                    or int(remaps[0].get('attempts', 0)) < 128):
                raise SystemExit('Missing concurrent futex remap checks. Rebuild the test initramfs.')
        elif not args.steady and not any(
                re.fullmatch(f'parallel online={args.cpus} allowed={args.cpus} steps={32 * args.steps} '
                             f'digest=[0-9a-f]{{16}} page={guest} workload={args.workload}', line)
                for line in lines):
            raise SystemExit('Unexpected CPU count, page size or workload. Rebuild the test initramfs.')
        missing = [item for item in required if item not in lines]
        if missing:
            raise SystemExit(f'Missing UML output: {missing}')
        if any(
                re.search(r'BUG:|WARNING:|Kernel panic|Unexpectedly lost|worker (startup|stop) failed|'
                          r'oom-kill:|UML free page reporting stopped|'
                          r'UML workers: serial fallback|UML ran out of memory|lost UML worker|stub syscall type .* failed|^FAIL ', line)
                for line in lines):
            raise SystemExit('UML verification failed')
        if args.steady:
            summarize_steady(lines, args, guest)
        elif not (args.stress or args.futex or args.map_pressure or args.free_pages):
            summarize(lines, args)
        if args.metrics and not any(line.startswith('UML parallel stats: ') for line in lines):
            raise SystemExit('Missing UML parallel metrics. Build the instrumented kernel or omit --metrics.')
        if args.observe:
            report_overlap(lines, args.cpus, require_overlap=args.steady in (None, 'compute'))
    finally:
        cleanup = f'rm -rf -- {remote}'
        try:
            shell(cleanup)
        except subprocess.CalledProcessError:
            shell(cleanup)


if __name__ == '__main__':
    main()
