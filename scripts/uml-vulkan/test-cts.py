"""Verify offline CTS accounting, including split device stress tests."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class CtsResults(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)

    def log(self, name, *cases, finished=True):
        data = '#beginSession\n'
        for case, status in cases:
            data += f'#beginTestCaseResult {case}\n'
            if status:
                data += f'<Result StatusCode="{status}">test</Result>\n'
            data += '#endTestCaseResult\n'
        path = self.root / name
        path.write_text(data + ('#endSession\n' if finished else ''), encoding='utf-8')
        return path

    def check(self, expected, *paths):
        result = subprocess.run([sys.executable, Path(__file__).with_name('cts.py'), '--check-qpa', *paths],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.assertEqual(expected, result.returncode, result.stdout)
        return result.stdout

    def test_split(self):
        first = self.log('a', ('case1', 'Pass'))
        second = self.log('b', ('case2', 'NotSupported'))
        whole = self.log('c', ('case2', 'Pass'), ('case1', 'Pass'))
        output = self.check(0, first, second, '--against', whole)
        self.assertIn("'NotSupported': 1", output)
        self.assertIn('cases differ', self.check(1, first, '--against', whole))
        self.assertIn('repeats', self.check(1, whole, second))

    def test_bad_logs(self):
        self.assertIn('Incomplete', self.check(1, self.log('short', ('a', 'Pass'), finished=False)))
        self.assertIn('duplicate', self.check(1, self.log('dup', ('a', 'Pass'), ('a', None))))
        self.assertIn('Missing', self.check(1, self.log('missing', ('a', None))))
        for status in ('Fail', 'Waiver', 'QualityWarning'):
            bad = self.log('bad', ('a', 'Pass'), ('b', status))
            self.assertIn('b ' + status, self.check(1, bad))


if __name__ == '__main__':
    unittest.main()
