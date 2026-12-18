"""Compare selected VK-GL-CTS cases directly on Lavapipe and via the guest ICD.

Invoked by scripts/test-uml-vulkan inside its isolated build directory. Requires
an external deqp-vk and the matching runtime data next to it. Never bundle CTS
with an APK. Check saved device results with --check-qpa and optional --against.
Keep unsupported/failed/waived results distinct from passes.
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
    'stages': ('binding_model.stages.*',),
    'descriptor': ('binding_model.inline_uniform_blocks.*', 'binding_model.descriptor_update.*',
                   'binding_model.descriptor_copy.*', 'binding_model.dynamic_offset.*',
                   'binding_model.descriptor_combination.*', 'binding_model.stages.*'),
    'secondary': ('dynamic_rendering.partial_secondary_cmd_buff.no_draws.*',
                  'dynamic_rendering.partial_secondary_cmd_buff.unused_attachments.*',
                  'dynamic_rendering.partial_secondary_cmd_buff.depth_stencil_resolve.samples_4.d32_sfloat.*'),
    'sync': ('synchronization2.basic.*', 'synchronization2.smoke.*', 'synchronization2.none_stage.*',
             'synchronization.smoke.*', 'synchronization.timeline_semaphore.wait.*',
             'synchronization.internally_synchronized_objects.*', 'synchronization2.timeline_semaphore.wait.*',
             'synchronization2.layout_transition.*'),
    'order': ('synchronization*.timeline_semaphore.*.write_copy_buffer_read_*.buffer_16384',
              'synchronization*.signal_order.binary_semaphore.write_copy_buffer_read_*.buffer_16384',
              'synchronization*.signal_order.timeline_semaphore.write_copy_buffer_read_*.buffer_16384'),
    'desktop': ('tessellation.winding.*',
                'pipeline.monolithic.sampler.view_type.2d.format.r8g8b8a8_unorm.address_modes.*mirror_clamp*',
                'draw.renderpass.indirect_draw.sequential.indirect_draw_count.*',
                'draw.renderpass.indirect_draw.sequential.indirect_draw_param_count.*',
                'draw.renderpass.indirect_draw.indexed.indirect_draw_count.*',
                'draw.renderpass.indirect_draw.indexed.indirect_draw_param_count.*'),
    'imageless': ('imageless_framebuffer.*',),
    'driver': ('api.driver_properties.*',),
    'clear': ('api.image_clearing.core.clear_color_image.2d.*.*.r8g8b8a8_unorm*',
              'api.image_clearing.core.clear_color_image.2d.*.*.r32_sfloat*'),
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
                fields = line.split()
                if len(fields) != 2 or fields[1] in results:
                    raise RuntimeError('Missing or duplicate case ID')
                active = fields[1]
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


def check_logs(paths):
    """Combine disjoint device runs without counting any retries twice."""
    combined = {}
    for path in paths:
        results = checked_results(path)
        overlap = combined.keys() & results.keys()
        if overlap:
            raise RuntimeError(f'{path} repeats {len(overlap)} cases including {min(overlap)}')
        combined.update(results)
        print(f'{path} cases={len(results)} {dict(Counter(results.values()))}')
    print(f'Total cases={len(combined)} {dict(Counter(combined.values()))}')
    problems = [(k, v) for k, v in combined.items() if v not in ('Pass', 'NotSupported')]
    for name, status in problems[:16]:
        print(f'{name} {status}')
    return combined.keys(), bool(problems) or 'Pass' not in combined.values()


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
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--print-cases', choices=SUITES, help='Print the --deqp-case value for a device run')
    mode.add_argument('--check-qpa', type=Path, nargs='+', help='Check a set of disjoint device logs')
    parser.add_argument('--against', type=Path, nargs='+', help='Check another set with identical test names')
    parser.add_argument('binary', type=Path, nargs='?')
    parser.add_argument('lavapipe', type=Path, nargs='?')
    parser.add_argument('suite', choices=SUITES, nargs='?')
    args = parser.parse_args()
    if (args.print_cases or args.check_qpa) and (args.binary or args.lavapipe or args.suite):
        parser.error('unexpected arguments for offline operation')
    if args.check_qpa:
        names, failed = check_logs(args.check_qpa)
        if args.against:
            other, issues = check_logs(args.against)
            if names != other:
                raise RuntimeError(f'CTS cases differ between runs including {min(names ^ other)}')
            failed |= issues
        raise SystemExit(int(failed))
    if args.against:
        parser.error('--against requires --check-qpa')
    if args.print_cases:
        print(case_filter(args.print_cases))
    elif args.binary and args.lavapipe and args.suite:
        compare(args.binary.resolve(strict=True), args.lavapipe.resolve(strict=True), args.suite)
    else:
        parser.error('binary, lavapipe and suite are required for direct comparison')
