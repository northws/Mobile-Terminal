#!/usr/bin/env python3
"""Exercise the Chromium auto-affinity branch with restricted parent masks."""
import os
from pathlib import Path
import shutil
import subprocess
import unittest


launcher = Path(__file__).with_name('uml-gpu').read_text()
start = launcher.index('if [[ $platform == wayland && ${UML_CHROMIUM_AFFINITY:')
branch = launcher[start:launcher.index('if [[ $platform == wayland ]]; then flags+=', start)]


@unittest.skipUnless(shutil.which('taskset') and Path('/usr/bin/taskset').exists(), 'requires taskset')
class ChromiumAffinityTest(unittest.TestCase):
    def test_allowed_lists(self):
        fixtures = '''
awk() { if [[ $mask == error ]]; then return 1; fi; echo "$mask"; }
chosen=
taskset() { [[ $1 == -pc && $3 == $$ ]] && chosen=$2; }
env() { [[ $* == '-u OMP_NUM_THREADS nproc' ]] || return 1; echo "$cores"; }
'''
        for mask in ('0', '0-1', '0-2', '0-3', '0-4', '0-7', '0-15', '1-7', '0-2,5-7', '', 'error'):
            for platform, policy, cores in [('wayland', 'auto', 8), ('wayland', 'auto', 4),
                                             ('wayland', 'off', 8), ('x11', 'auto', 8)]:
                with self.subTest(mask=mask, platform=platform, policy=policy, cores=cores):
                    result = subprocess.check_output(['bash', '-euc', fixtures + branch + 'echo "$chosen"'], text=True,
                        env=dict(os.environ, mask=mask, platform=platform, cores=str(cores),
                                 UML_CHROMIUM_AFFINITY=policy, OMP_NUM_THREADS='8'))
                    narrow = mask in ('0-4', '0-7', '0-15') and (platform, policy, cores) == ('wayland', 'auto', 8)
                    self.assertEqual('1-3' if narrow else '', result.strip())

    def test_real_affinity_and_openmp_environment(self):
        if not set(range(8)).issubset(os.sched_getaffinity(0)):
            self.skipTest('requires CPUs 0-7')
        report = '''
awk '/^Cpus_allowed_list:/ {print $2}' /proc/self/status
echo "$OMP_NUM_THREADS"
'''
        for mask in ('0-1', '0-2', '0-3', '0-4', '0-7', '0-2,5-7', '1-7'):
            for threads in ('1', '8'):
                env = dict(os.environ, OMP_NUM_THREADS=threads, UML_CHROMIUM_AFFINITY='auto', platform='wayland')
                env.pop('OMP_THREAD_LIMIT', None)
                result = subprocess.check_output(['taskset', '-c', mask, 'bash', '-euc', branch + report],
                                                 text=True, env=env)
                count = int(subprocess.check_output(['taskset', '-c', mask, 'env', '-u', 'OMP_NUM_THREADS', 'nproc'],
                                                    text=True, env=env))
                expected = '1-3' if count > 4 and mask in ('0-4', '0-7') else mask
                self.assertEqual([expected, threads], result.splitlines())


if __name__ == '__main__':
    unittest.main()
