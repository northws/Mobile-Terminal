#!/usr/bin/env python3
"""Boot an isolated UML initramfs on Android and check fixed-work trials."""
import argparse
from collections import defaultdict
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
                for stat in "$@"; do
                    tid=${stat%/schedstat}
                    tid=${tid##*/}
                    [ "$tid" != "$group" ] || continue
                    read runtime rest < "$stat" || break 2
                    sample="$sample $tid=$runtime"
                done
                read end rest < /proc/uptime
                echo "host $group $start $end$sample"
                sleep 0.10
            done
        done
        sleep 0.05
    done
}
observe > samples 2>/dev/null &
observer=$!
'''


def report_overlap(lines, cpus):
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
    if sum(sample[0] >= 1.2 for sample in windows) < 2:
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


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dir', type=Path, default=Path(os.getenv('WARP_BUILD_DIR', root / 'build')) / 'uml')
    parser.add_argument('--cpus', type=int, default=4, choices=range(1, 9))
    parser.add_argument('--rounds', type=int, default=5)
    parser.add_argument('--steps', type=int)
    parser.add_argument('--guest-kib', type=int, choices=[4, 16])
    parser.add_argument('--spin-us', type=int, choices=[0, 3, 10, 20, 50])
    parser.add_argument('--mode', choices=['on', 'off', 'stock'], default='on')
    parser.add_argument('--pin', action='store_true')
    workload = parser.add_mutually_exclusive_group()
    workload.add_argument('--stress', action='store_true')
    workload.add_argument('--workload', choices=['compute', 'syscall', 'openmp', 'cold', 'fault'])
    parser.add_argument('--resident-mib', type=int, default=0)
    parser.add_argument('--observe', action='store_true')
    parser.add_argument('--adb-port', type=int)
    args = parser.parse_args()
    args.workload = args.workload or 'compute'
    if not 0 <= args.resident_mib <= 128 or (args.resident_mib and args.workload != 'cold'):
        parser.error('--resident-mib requires --workload cold and must be between 0 and 128')
    if not 1 <= args.rounds <= 100 or (args.steps is not None and not 1 <= args.steps <= 100000000):
        parser.error('Invalid rounds or steps')
    if args.observe and (args.mode != 'on' or args.cpus < 2 or args.stress or args.workload == 'cold'):
        parser.error('--observe requires a parallel benchmark with at least two CPUs')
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
        args.steps = {'syscall': 300, 'cold': 5000, 'fault': 1024 * 1024 // guest}.get(args.workload, 8000000)
    if args.workload == 'fault' and 32 * args.steps * guest > 128 * 1024 * 1024:
        parser.error('Limit fault trials to 128 MiB using --steps (pages per unit)')
    suffix = '16k' if guest == 16384 else ''
    print(f'host_page={page} guest_page={guest} mode={args.mode} spin_us={args.spin_us}')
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
        if args.spin_us is not None:
            option += f' seccomp_spin={args.spin_us}'
        if args.resident_mib:
            option += f' resident={args.resident_mib}'
        placement = 'pin' if args.pin else 'free'
        script = f'''cd {remote} && chmod 700 console linux stub || exit 1
export HOME=$PWD TMPDIR=$PWD
expected_tasks={args.cpus + 1}
{SAMPLER if args.observe else ''}
timeout 180 ./console "$PWD/linux" umid=bench ncpus={args.cpus} mem=512M {option} seccomp=auto \
    stub_exe="$PWD/stub" initrd="$PWD/initrd" rdinit=/init workers={args.cpus} rounds={args.rounds} \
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
        required = ['Userspace mode: SECCOMP', f'test online={expected}', 'test status=0', 'reboot: Power down',
                    'stress PASS' if args.stress else 'parallel PASS']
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
        if args.stress:
            required.append(f'stress cpus={args.cpus} page={guest}')
        elif not any(re.fullmatch(f'parallel online={args.cpus} allowed={args.cpus} steps={32 * args.steps} '
                                  f'digest=[0-9a-f]{{16}} page={guest} workload={args.workload}', line)
                     for line in lines):
            raise SystemExit('Unexpected CPU count, page size or workload. Rebuild the test initramfs.')
        missing = [item for item in required if item not in lines]
        if missing:
            raise SystemExit(f'Missing UML output: {missing}')
        if any(
                re.search(r'BUG:|WARNING:|Kernel panic|Unexpectedly lost|worker (startup|stop) failed|'
                          r'UML workers: serial fallback|^FAIL ', line)
                for line in lines):
            raise SystemExit('UML verification failed')
        if not args.stress:
            summarize(lines, args)
        if args.observe:
            report_overlap(lines, args.cpus)
    finally:
        cleanup = f'rm -rf -- {remote}'
        try:
            shell(cleanup)
        except subprocess.CalledProcessError:
            shell(cleanup)


if __name__ == '__main__':
    main()
