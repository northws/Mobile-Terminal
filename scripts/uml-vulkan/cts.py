"""Compare selected VK-GL-CTS cases directly on Lavapipe and via the guest ICD.

Invoked by scripts/test-uml-vulkan inside its isolated build directory. Requires
an external deqp-vk and the matching runtime data next to it. Never bundle CTS
with an APK. Keep unsupported/failed/waived results distinct from passes.
"""
from collections import Counter
from pathlib import Path
import argparse
import os
import re
import subprocess
import time


SUITES = {
    'quick': ('api.version_check.*', 'api.info.get_physical_device_properties2.*',
              'api.info.image_format_properties2.2d.optimal.r8g8b8a8_unorm'),
    'api': ('api.version_check.*', 'api.info.*', 'api.device_init.*'),
    'commands': ('api.smoke.*', 'api.fill_and_update_buffer.*', 'api.format_feature_flags2.*',
                 'synchronization.basic.*', 'api.null_handle.*', 'api.maintenance3_check.*',
                 'api.maintenance5.*', 'api.command_buffers.*', 'api.object_management.single.*',
                 'api.object_management.private_data.*'),
    'compute': ('compute.pipeline.basic.*', 'compute.pipeline.builtin_var.*',
                'compute.pipeline.indirect_dispatch.*'),
    'resolve': ('renderpass2.depth_stencil_resolve.misc.*',
                'renderpass2.depth_stencil_resolve.image_2d_32_32.samples_4.*'),
    'driver': ('api.driver_properties.*',),
}


def case_filter(suite):
    return ','.join('dEQP-VK.' + s for s in SUITES[suite])


def checked_results(qpa):
    results = {}
    active = None
    started = False
    finished = False
    with qpa.open(encoding='utf-8', errors='replace') as f:
        for line in f:
            if line.startswith('#beginSession'):
                if started:
                    raise RuntimeError('Duplicate CTS session')
                started = True
            if line.startswith('#beginTestCaseResult '):
                if active is not None or not started or finished:
                    raise RuntimeError('Unexpected CTS case boundary')
                active = line.split()[1]
            if line.startswith('#endTestCaseResult'):
                if active not in results:
                    raise RuntimeError('Missing CTS result')
                active = None
            if line.startswith('#endSession'):
                if active is not None or not started or finished:
                    raise RuntimeError('Unexpected CTS session boundary')
                finished = True
            status = re.match(r'\s*<Result StatusCode="([^"]+)"', line)
            if status:
                if not active or active in results:
                    raise RuntimeError('Missing or duplicate case ID')
                results[active] = status[1]
    if active or not finished or not results:
        raise RuntimeError('Incomplete VK-GL-CTS results')
    return results


def compare(binary, lavapipe, suite):
    root = Path.cwd()
    test_socket = Path(os.environ['UML_TEST_SOCKET'])
    env = os.environ.copy()
    for variable in ('DISPLAY', 'WAYLAND_DISPLAY', 'VK_ICD_FILENAMES', 'UML_TEST_EXTERNAL', 'LD_PRELOAD'):
        env.pop(variable, None)
    env['VK_DRIVER_FILES'] = str(lavapipe)
    cases = case_filter(suite)
    timeout = 3600 if suite == 'api' else 240
    results = {}
    failed = False
    for mode in ('direct', 'uml'):
        child_env = env.copy()
        worker = None
        qpa, log = root / (mode + '.qpa'), root / (mode + '.log')
        try:
            if mode == 'uml':
                worker = subprocess.Popen([root / 'server'], env=env)
                for _ in range(200):
                    if test_socket.is_socket():
                        break
                    if worker.poll() is not None:
                        raise RuntimeError('Renderer exited before binding its socket')
                    time.sleep(.01)
                else:
                    raise RuntimeError('Renderer startup timed out')
                # deqp-vk probes and unloads the ICD several times. Keep one
                # client library resident for the single-connection test rig.
                child_env.update(VK_DRIVER_FILES=str(root / 'uml14.json'), UML_VK_API='1.4',
                                 LD_PRELOAD=str(root / 'libvulkan_uml.so'))
            with log.open('wb') as out:
                test = subprocess.run([binary, '--deqp-case=' + cases, '--deqp-log-filename=' + str(qpa)],
                                      cwd=binary.parent, env=child_env, timeout=timeout,
                                      stdout=out, stderr=subprocess.STDOUT)
            if test.returncode:
                print('\n'.join(log.read_text(errors='replace').splitlines()[-12:]))
                failed = True
            if worker is not None and worker.wait(timeout=8) != 0:
                raise RuntimeError('UML Vulkan test renderer failed')
            result = results[mode] = checked_results(qpa)
            print(f'CTS {suite} {mode} cases={len(result)} {dict(Counter(result.values()))}')
            issues = [(k, v) for k, v in result.items() if v not in ('Pass', 'NotSupported')]
            for name, status in issues[:16]:
                print(f'{mode} {name} {status}')
            failed |= bool(issues) or 'Pass' not in result.values()
        finally:
            if worker is not None and worker.poll() is None:
                worker.kill()
                worker.wait()
    if results['direct'].keys() != results['uml'].keys():
        raise RuntimeError('CTS cases differ between runs')
    skipped = [name for name, status in results['direct'].items()
               if status == 'Pass' and results['uml'][name] == 'NotSupported']
    if skipped:
        print(f'CTS {suite} supported by Lavapipe only: {len(skipped)}')
        print('\n'.join(skipped[:16]))
    if failed:
        raise SystemExit(1)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--print-cases', action='store_true', help='Print the --deqp-case value for a device run')
    parser.add_argument('binary', type=Path, nargs='?')
    parser.add_argument('lavapipe', type=Path, nargs='?')
    parser.add_argument('suite', choices=SUITES)
    args = parser.parse_args()
    if args.print_cases:
        print(case_filter(args.suite))
    elif args.binary and args.lavapipe:
        compare(args.binary.resolve(strict=True), args.lavapipe.resolve(strict=True), args.suite)
    else:
        parser.error('binary and lavapipe are required for direct comparison')
