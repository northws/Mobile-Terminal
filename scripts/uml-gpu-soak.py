#!/usr/bin/env python3
"""Sample an already-running debug UML session. Never launch or stop an app."""
import argparse
import csv
import os
import subprocess
import sys
import time


PACKAGE = 'dev.warpterminal.mobile.beta'


def sample(adb, package):
    # Fetch only diagnostic counters. pidof may report an unrelated process
    # after a restart, so let Android's run-as enforce the package boundary.
    command = f'''pid=$(pidof -s {package}) || exit 1
uid=$(run-as {package} id -un) || exit 1
run-as {package} sh -c "grep -E '^(VmRSS|RssAnon|Threads):' /proc/$pid/status && ls /proc/$pid/fd | wc -l" || exit 1
echo "$pid"
ps -A -o USER,PID,RSS,NAME | grep "^$uid " | grep -E ' (libuml|libwaypipe|libvirgl)\\.so$' '''
    result = subprocess.run([adb, 'shell', '-n', command], stdin=subprocess.DEVNULL,
                            check=True, capture_output=True, timeout=20, text=True)
    lines = result.stdout.splitlines()
    counters = {key: int(value.split()[0]) for key, value in (s.split(':', 1) for s in lines[:3])}
    fds, pid = map(int, lines[3:5])
    processes = [s.split() for s in lines[5:] if s.strip()]
    uml = [int(p[1]) for p in processes if p[3] == 'libuml.so']
    if len(uml) != 1:
        raise RuntimeError('Expected exactly one running UML guest')
    workers = [int(p[2]) for p in processes if p[3] == 'libvirgl.so']
    pipes = sum(p[3] == 'libwaypipe.so' for p in processes)
    return (pid, uml[0], counters['VmRSS'], counters['RssAnon'], counters['Threads'], fds,
            len(workers), sum(workers), pipes)


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument('--package', choices=[PACKAGE, PACKAGE + '.vkqa'], default=PACKAGE + '.vkqa')
    args.add_argument('--seconds', type=int, default=10800)
    args.add_argument('--interval', type=int, default=30)
    opts = args.parse_args()
    if opts.interval <= 0 or opts.seconds < 0:
        args.error('Expected positive interval and nonnegative duration')
    writer = csv.writer(sys.stdout, lineterminator='\n')
    writer.writerow(['elapsed_s', 'app_pid', 'uml_pid', 'app_rss_kib', 'app_anon_kib', 'threads',
                     'fds', 'virgl_processes', 'virgl_sum_rss_kib', 'waypipe_processes'])
    start = time.monotonic()
    identity = None
    while True:
        row = sample(os.environ.get('WARP_ADB', 'adb'), opts.package)
        if identity is not None and identity != row[:2]:
            raise RuntimeError('Android or UML restarted during measurement')
        identity = row[:2]
        elapsed = time.monotonic() - start
        writer.writerow([round(elapsed, 2), *row])
        sys.stdout.flush()
        if elapsed >= opts.seconds:
            break
        time.sleep(min(opts.interval, opts.seconds - elapsed))


if __name__ == '__main__':
    main()
