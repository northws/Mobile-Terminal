#!/usr/bin/env python3
"""Upload the current benchmark and run foreground Wayland QA on the isolated APK."""

import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import secrets
import shlex
import subprocess


PREVIEW = 'dev.warpterminal.mobile.beta.preview'
PERF = 'dev.warpterminal.mobile.beta.perfqa'
TEST = 'dev.warpterminal.mobile.UmlChromiumAffinityTest#chromiumAffinityInForegroundWayland'


def shell(adb, arguments):
    return adb + ['shell', '-T', shlex.join(arguments)]


def main():
    root = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--script', type=Path, default=root / 'benchmark-uml-chromium.cjs')
    parser.add_argument('--video', type=Path, help='Also play a short local MP4 (up to 32 MiB) during each trial')
    parser.add_argument('--cpus', type=int, choices=range(2, 9), default=6)
    parser.add_argument('--pairs', type=int, choices=range(1, 9), default=3)
    parser.add_argument('--workers', type=int, choices=range(1, 9), default=4)
    parser.add_argument('--memory-mib', type=int, default=3072)
    parser.add_argument('--min-height', type=int, default=240)
    parser.add_argument('--mode', choices=('affinity', 'uml-affinity', 'uml-default-video'), default='affinity')
    parser.add_argument('--first', choices=('auto', 'off'), default='auto')
    parser.add_argument('--parallel', choices=('on', 'off'), default='on')
    parser.add_argument('--adb-port', type=int)
    parser.add_argument('--perf', action='store_true', help='Use the isolated warpPerfTest APK')
    parser.add_argument('--output', type=Path)
    parser.add_argument('--dry-run', action='store_true')
    args = parser.parse_args()
    package = PERF if args.perf else PREVIEW
    runner = package + '.test/androidx.test.runner.AndroidJUnitRunner'
    playback = args.mode == 'uml-default-video'
    if not playback and args.cpus < 5:
        parser.error('Browser affinity comparisons need at least 5 CPUs')
    if playback and not args.video:
        parser.error('uml-default-video requires a local --video fixture')
    if not 2048 <= args.memory_mib <= 8192 or not 150 <= args.min_height <= 2048:
        parser.error('Use 2048–8192 MiB and a minimum viewport height of 150–2048')
    if args.adb_port is not None and not 1 <= args.adb_port <= 65535:
        parser.error('Invalid ADB port')
    if not args.script.is_file() or not 1 <= args.script.stat().st_size <= 1048576:
        parser.error('Provide a readable benchmark under 1 MiB')
    if args.video and (not args.video.is_file() or not 1 <= args.video.stat().st_size <= 32 * 1024 * 1024):
        parser.error('Provide a readable video fixture up to 32 MiB')

    adb = [os.environ.get('WARP_ADB', 'adb')]
    if args.adb_port is not None:
        adb += ['-P', str(args.adb_port)]
    serial = os.environ.get('ANDROID_SERIAL')
    if serial:
        adb += ['-s', serial]
    basename = 'uml-wayland-bench-' + secrets.token_hex(8) + '.cjs'
    remote = 'cache/' + basename
    fixtures = {remote: args.script}
    if args.video:
        fixtures[remote + '.mp4'] = args.video
    uploads = [shell(adb, ['run-as', package, 'sh', '-c',
                           f'umask 077; mkdir -p cache && base64 -d > {name} && sha256sum {name}'])
               for name in fixtures]
    cleanup = shell(adb, ['run-as', package, 'rm', '-f', *fixtures])
    values = {
        'class': TEST, 'umlChromiumAffinity': 'true', 'umlCpus': args.cpus, 'waylandPairs': args.pairs,
        'waylandBackgroundWorkers': args.workers, 'umlMemoryMiB': args.memory_mib,
        'waylandMinHeight': args.min_height, 'waylandBenchmarkMode': args.mode,
        'waylandVideo': str(bool(args.video)).lower(),
        'waylandFirstPolicy': args.first, 'waylandScript': basename, 'umlParallel': str(args.parallel == 'on').lower(),
    }
    flags = [item for name, value in values.items() for item in ('-e', name, str(value))]
    instrument = shell(adb, ['am', 'instrument', '-w', '-r', *flags, runner])
    if args.dry_run:
        print(json.dumps({'uploads': uploads, 'instrument': instrument, 'cleanup': cleanup}, indent=2))
        return

    reports = []
    verified = success = False
    checksums = {}
    try:
        for upload, path in zip(uploads, fixtures.values()):
            data = path.read_bytes()
            digest = hashlib.sha256(data).hexdigest()
            result = subprocess.run(upload, input=base64.b64encode(data), stdout=subprocess.PIPE, check=True)
            if not result.stdout.startswith(digest.encode('ascii') + b' '):
                raise SystemExit('Fixture checksum mismatch before guest startup')
            checksums[path] = digest
        with subprocess.Popen(instrument, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, encoding='utf-8', errors='replace') as process:
            for line in process.stdout:
                line = line.strip()
                print(line, flush=True)
                if line == 'INSTRUMENTATION_STATUS: waylandStage=verified':
                    verified = True
                elif line == 'OK (1 test)':
                    success = True
                elif line.startswith('INSTRUMENTATION_STATUS: affinity='):
                    reports.append(json.loads(line.partition('=')[2]))
            result = process.wait()
        expected = {(pair, policy) for pair in range(1, args.pairs + 1) for policy in ('auto', 'off')}
        if result or not success or not verified or len(reports) != len(expected) or {
                (report['pair'], report['policy']) for report in reports} != expected:
            raise SystemExit('Foreground Wayland QA did not report all verified trials')
        if any(report['mode'] != args.mode or report['inputs'] != (0 if playback else 120) or report['hostFrameDelta'] <= 0 or
               report['background']['workers'] != (0 if playback else args.workers) or report['runnerCpus'] != f'0-{args.cpus - 1}' or
               report['browserCpus'] != ('1-3' if report['policy'] == 'auto' and args.cpus > 4 else report['runnerCpus']) or
               report['compositing'] != 'enabled' or not report['raster'].startswith('enabled') or
               not report['product'] or report['viewport']['height'] < args.min_height or
               report['product'] != reports[0]['product'] or report['viewport'] != reports[0]['viewport']
               for report in reports):
            raise SystemExit('Inconsistent browser, viewport, affinity or presentation data')
        if args.video:
            for report in reports:
                video = report.get('video')
                if (not video or video.get('sha256') != checksums[args.video] or
                        not video.get('decoder') or 'platform' not in video or
                        not 0 <= video['playbackDropped'] < video['playbackFrames'] or
                        any(video[key] != reports[0]['video'][key]
                            for key in ('decoder', 'platform', 'width', 'height', 'duration'))):
                    raise SystemExit('Missing video frames or inconsistent decoder and stream')
                if playback and (video['sharedImages'] < video['playbackFrames'] or video['coloredPixels'] <= 0):
                    raise SystemExit('Incomplete SharedImage playback or color check')
                if args.mode in ('uml-affinity', 'uml-default-video') and (video['decoder'] != 'MediaCodecVideoDecoder' or
                                                    str(video['platform']).lower() != 'true'):
                    raise SystemExit('The UML Chromium video trial did not use Android MediaCodec')
        if args.output:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(json.dumps(reports, indent=2) + '\n', encoding='utf-8')
            print(f'Saved {len(reports)} verified trials to {args.output}')
    finally:
        subprocess.run(cleanup, check=False)


if __name__ == '__main__':
    main()
