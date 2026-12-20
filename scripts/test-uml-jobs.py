import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class UmlJobsTest(unittest.TestCase):
    def setUp(self):
        workspace = tempfile.TemporaryDirectory()
        self.addCleanup(workspace.cleanup)
        self.root = Path(workspace.name)
        (self.root / "pressure").mkdir()
        source = Path(__file__).with_name("uml-jobs").read_text()
        self.script = source.replace("/proc/", "./")
        probe = self.root / "nproc"
        probe.write_text('#!/bin/sh\n[ -z "$OMP_NUM_THREADS$OMP_THREAD_LIMIT" ] || exit 1\necho "$CPUS"\n')
        probe.chmod(0o700)

    def jobs(self, *args, cpus=8, cmdline="root=/dev/ubda uml_host_cpus=6 quiet", memory=4096,
             budget="", pressure=None, status=0, newline=True):
        (self.root / "cmdline").write_text(cmdline + ("\n" if newline else ""))
        (self.root / "meminfo").write_text(f"MemAvailable: {memory * 1024} kB\n")
        psi = self.root / "pressure/cpu"
        if pressure is None:
            psi.unlink(missing_ok=True)
        else:
            psi.write_text(f"some avg10={pressure} avg60=2.50 avg300=0.37 total=8025\n")
        env = dict(os.environ, PATH=f"{self.root}:{os.environ['PATH']}", CPUS=str(cpus),
                   OMP_NUM_THREADS="2", OMP_THREAD_LIMIT="1", UML_JOB_MIB=budget)
        result = subprocess.run(["bash", "-c", self.script, "uml-jobs", *args], cwd=self.root,
                                text=True, capture_output=True, env=env)
        self.assertEqual(status, result.returncode, result.stderr)
        if status:
            self.assertEqual("", result.stdout)
            return None
        return int(result.stdout)

    def test_ceiling(self):
        self.assertEqual(8, self.jobs())
        self.assertEqual(6, self.jobs("--throughput", cmdline="uml_host_cpus=4"))
        self.assertEqual(4, self.jobs(cpus=4))
        self.assertEqual(8, self.jobs(cmdline=""))
        self.assertEqual(8, self.jobs(cmdline="nouml_host_cpus=1 uml_host_cpus=2bad"))

    def test_unterminated_cmdline(self):
        self.assertEqual(8, self.jobs(cmdline="", newline=False))
        self.assertEqual(5, self.jobs(cmdline="uml_host_cpus=3", newline=False))

    def test_interactive(self):
        self.assertEqual(5, self.jobs("--interactive"))
        self.assertEqual(5, self.jobs("--interactive", pressure="19.99"))
        self.assertEqual(4, self.jobs("--interactive", pressure="20.00"))
        self.assertEqual(1, self.jobs("--interactive", cpus=1, pressure="85.12"))
        self.assertEqual(7, self.jobs("--interactive", cmdline="uml_host_cpus=0"))

    def test_memory(self):
        self.assertEqual(1, self.jobs(memory=128))
        self.assertEqual(3, self.jobs(memory=1024))
        self.assertEqual(2, self.jobs(memory=1280, budget="512"))

    def test_invalid_inputs(self):
        for budget in ("0", "-1", "1+1", "1M", "99999999999"):
            self.jobs(budget=budget, status=2)
        self.jobs("", status=2)
        self.jobs("--bad", status=2)
        self.jobs("--interactive", "--throughput", status=2)


if __name__ == "__main__":
    unittest.main()
