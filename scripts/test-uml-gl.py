#!/usr/bin/python3 -I
"""Device checks with external Mesa CI / Piglit binaries. See docs/uml-cts.md."""
import argparse
from collections import Counter
import os
from pathlib import Path
import re
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent / 'uml-vulkan'))
from cts import checked_results

GL = ('KHR-GL30.buffer_objects.*', 'KHR-GL30.clip_distance.*', 'KHR-GL30.framebuffer_blit.*',
      'KHR-GL30.transform_feedback.*', 'KHR-GL31.CommonBugs.*', 'KHR-GL33.info.*')
GLES = tuple('dEQP-GLES2.functional.' + group + '.*' for group in (
    'buffer', 'color_clear', 'depth_stencil_clear', 'draw', 'flush_finish', 'attribute_location'))
PIGLIT = ('gl-1.0-blend-func', 'gl-1.0-readpixsanity', 'gl-1.0-scissor-clear',
          'gl-1.0-textured-triangle', 'gl-1.1-draw-arrays-start', 'gl-1.1-drawarrays-vertex-count',
          'gl-1.2-texture-base-level', 'gl-1.4-multidrawarrays-errors', 'gl-1.5-get-array-attribs',
          'gl-1.5-vertex-buffer-offsets', 'gl-2.0-active-sampler-conflict', 'gl-2.0-link-empty-prog',
          'gl-2.0-uniform-neg-location', 'gl-2.0-vertex-attr-0', 'gl-2.0-vertexattribpointer',
          'gl-2.0-vertexattribpointer-size-3')


def run(name, cmd, env, seconds):
    path = args.output / (name + '.log')
    with path.open('wb') as log:
        try:
            rc = subprocess.run(['timeout', '-k', '5', str(seconds), *cmd], cwd=args.bin,
                                env=env, stdout=log, stderr=subprocess.STDOUT).returncode
        except OSError as error:
            print(name, error)
            return False
    if rc:
        print(name, 'timeout' if rc == 124 else f'exit {rc}', path)
    return rc == 0


def cts(name, cmd, cases, expected, env):
    qpa = args.output / (name + '.qpa')
    # Always use a fresh directory. A stale QPA must never turn a crash into a pass.
    ok = run(name, [*cmd, '--deqp-surface-type=pbuffer', '--deqp-surface-width=128',
                    '--deqp-surface-height=128', '--deqp-gl-config-name=rgba8888d24s8ms0',
                    '--deqp-case=' + ','.join(cases), '--deqp-log-filename=' + str(qpa)], env, 600)
    try:
        results = checked_results(qpa)
    except (OSError, RuntimeError) as error:
        print(name, error)
        return False
    print(name, dict(Counter(results.values())), flush=True)
    for case, status in results.items():
        if status not in ('Pass', 'NotSupported'):
            print(case, status)
            ok &= status == 'CompatibilityWarning'
    return ok and len(results) == expected and 'Pass' in results.values()


def piglit(driver, test, cmd, quick=False):
    name = driver + '-' + test
    params = ['300', 'vbo', 'GL_TRIANGLES'] if test == 'gl-1.1-drawarrays-vertex-count' else []
    if quick:
        name += '-quick'
        params = ['--quick']
    timeout = args.blend_timeout if test == 'gl-1.0-blend-func' else 45
    ok = run(name, ['uml-wayland', *cmd, './' + test, *params, '-auto'],
             dict(os.environ, PIGLIT_PLATFORM='wayland'), timeout)
    log = (args.output / (name + '.log')).read_text(errors='replace')
    # Some old Piglit binaries print a pass even after a pixel mismatch.
    ok &= bool(re.search(r'PIGLIT:\s*\{\s*"result":\s*"pass"', log))
    ok &= not re.search(r'Fail while testing|Observed:|PIGLIT:.*"fail"', log)
    print(name, 'Pass' if ok else 'Fail', flush=True)
    return ok


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bin', type=Path, help='Directory with ARM64 tests and matching runtime data')
    parser.add_argument('output', type=Path, help='New log directory')
    parser.add_argument('--suite', choices=('all', 'gles', 'gl', 'piglit', 'gl4', 'blend-quick'), default='all')
    parser.add_argument('--blend-timeout', type=int, default=180, help='Timeout per blend-func process in seconds')
    parser.add_argument('--ordered-turnip', action='store_true',
                        help='Run Turnip with GALLIUM_THREAD=0 and ZINK_DEBUG=noreorder for diagnosis')
    args = parser.parse_args()
    if args.blend_timeout < 1:
        parser.error('blend timeout must be positive')
    args.output = args.output.resolve()
    args.output.mkdir()
    passed = True
    env = dict(os.environ, EGL_PLATFORM='surfaceless')
    if args.suite in ('all', 'gles'):
        virgl = dict(env, GALLIUM_DRIVER='virpipe', LIBGL_DRIVERS_PATH='/usr/local/lib/uml-gpu',
                     LIBGL_ALWAYS_SOFTWARE='1', UML_VTEST_TCP='1')
        passed &= cts('gles', ['./deqp-gles2'], GLES, 242, virgl)
    for driver in ('vulkan', 'turnip'):
        cmd = ['uml-gpu', '--zink', driver]
        if args.ordered_turnip and driver == 'turnip':
            cmd = ['env', 'GALLIUM_THREAD=0', 'ZINK_DEBUG=noreorder', *cmd]
            print('Turnip with GALLIUM_THREAD=0 ZINK_DEBUG=noreorder', flush=True)
        if args.suite == 'gl4':
            for version in ('4.3', '4.6'):
                name = driver + '-gl' + version
                opt = [version] if version == '4.6' else []
                ok = run(name, [*cmd, './test-uml-gl4', *opt], dict(env, UML_REQUIRE_ADRENO='1'), 60)
                print(name, 'Pass' if ok else 'Fail', flush=True)
                passed &= ok
        if args.suite in ('all', 'gl'):
            passed &= cts(driver, [*cmd, './glcts'], GL, 43, env)
        if args.suite == 'blend-quick':
            passed &= piglit(driver, 'gl-1.0-blend-func', cmd, quick=True)
        if args.suite in ('all', 'piglit'):
            for test in PIGLIT:
                passed &= piglit(driver, test, cmd)
    sys.exit(0 if passed else 1)
