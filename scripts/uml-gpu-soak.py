#!/usr/bin/env python3
"""Sample an already-running debug UML session. Never launch or stop an app."""
import argparse
import csv
import os
import subprocess
import sys
import time


PACKAGE = 'dev.warpterminal.mobile.beta'


def sample(adb, package, check_display=False):
    # Fetch only diagnostic counters. pidof may report an unrelated process
    # after a restart, so let Android's run-as enforce the package boundary.
    command = f'''pid=$(pidof -s {package}) || exit 1
uid=$(run-as {package} id -un) || exit 1
run-as {package} sh -c "grep -E '^(VmRSS|RssAnon|Threads):' /proc/$pid/status && ls /proc/$pid/fd | wc -l" || exit 1
echo "$pid"
ps -A -o USER,PID,RSS,NAME | grep "^$uid " | grep -E ' (libuml|libwaypipe|libvirgl)\\.so$' '''
    if check_display:
        # Collect only booleans. Do not record other apps' windows or titles.
        command += f"""
if dumpsys power | grep '^ *mWakefulness=Awake' >/dev/null; then echo 1; else echo 0; fi
if dumpsys window windows | awk -v owner=" {package}/" '
    /Window #[0-9]+ Window/ {{ own = index($0, owner) > 0 }}
    own && /fl=.*KEEP_SCREEN_ON/ {{ found = 1 }}
    END {{ exit !found }}'; then echo 1; else echo 0; fi"""
    result = subprocess.run([adb, 'shell', '-n', command], stdin=subprocess.DEVNULL,
                            check=True, capture_output=True, timeout=20, text=True)
    lines = result.stdout.splitlines()
    display = tuple(map(int, lines[-2:])) if check_display else ()
    if check_display:
        lines = lines[:-2]
    counters = {key: int(value.split()[0]) for key, value in (s.split(':', 1) for s in lines[:3])}
    fds, pid = map(int, lines[3:5])
    processes = [s.split() for s in lines[5:] if s.strip()]
    uml = [int(p[1]) for p in processes if p[3] == 'libuml.so']
    if len(uml) != 1:
        raise RuntimeError('Expected exactly one running UML guest')
    workers = [int(p[2]) for p in processes if p[3] == 'libvirgl.so']
    pipes = sum(p[3] == 'libwaypipe.so' for p in processes)
    return (pid, uml[0], counters['VmRSS'], counters['RssAnon'], counters['Threads'], fds,
            len(workers), sum(workers), pipes, *display)


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument('--package', choices=[PACKAGE, PACKAGE + '.vkqa'], default=PACKAGE + '.vkqa')
    args.add_argument('--seconds', type=int, default=10800)
    args.add_argument('--interval', type=int, default=30)
    args.add_argument('--check-display', action='store_true',
                      help='Also sample Android wakefulness and the app window KEEP_SCREEN_ON flag')
    args.add_argument('--retry-seconds', type=int, default=0,
                      help='Grace period per ADB interruption. Report gaps on stderr, never interpolate.')
    opts = args.parse_args()
    if opts.interval <= 0 or opts.seconds < 0 or opts.retry_seconds < 0:
        args.error('Expected positive interval and nonnegative durations')
    writer = csv.writer(sys.stdout, lineterminator='\n')
    writer.writerow(['elapsed_s', 'app_pid', 'uml_pid', 'app_rss_kib', 'app_anon_kib', 'threads',
                     'fds', 'virgl_processes', 'virgl_sum_rss_kib', 'waypipe_processes',
                     *(['awake', 'keep_screen_on'] if opts.check_display else [])])
    start = time.monotonic()
    identity = None
    gap = None
    while True:
        try:
            row = sample(os.environ.get('WARP_ADB', 'adb'), opts.package, opts.check_display)
        except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
            now = time.monotonic()
            if not opts.retry_seconds or identity is None:
                raise
            if gap is None:
                gap = now
                print(f'ADB sample unavailable at {now-start:.1f}s ({type(error).__name__})', file=sys.stderr)
            if now - gap >= opts.retry_seconds:
                raise
            time.sleep(min(5, opts.retry_seconds - (now - gap)))
            continue
        if identity is not None and identity != row[:2]:
            raise RuntimeError('Android or UML restarted during measurement')
        if gap is not None:
            print(f'ADB sampling resumed at {time.monotonic()-start:.1f}s', file=sys.stderr)
            gap = None
        identity = row[:2]
        elapsed = time.monotonic() - start
        writer.writerow([round(elapsed, 2), *row])
        sys.stdout.flush()
        if elapsed >= opts.seconds:
            break
        time.sleep(min(opts.interval, opts.seconds - elapsed))


if __name__ == '__main__':
    main()
