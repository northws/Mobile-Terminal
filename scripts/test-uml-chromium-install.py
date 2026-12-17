"""Exercise the optional image stage without downloading a browser."""
import hashlib
import io
from pathlib import Path
import runpy
import stat
import tarfile
import tempfile
import unittest


browser = runpy.run_path(str(Path(__file__).with_name('install-uml-chromium.py')))
elf = b'\x7fELF\x02\x01' + bytes(12) + b'\xb7\x00'


class BrowserInstallTest(unittest.TestCase):
    def setUp(self):
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.guest = Path(root.name)
        self.opt = self.guest / 'opt'
        self.opt.mkdir()
        self.target = self.opt / 'chromium-uml'
        self.tar = self.guest / 'browser.tar'

    def archive(self, extra=(), omit=(), arch=elf, capabilities=None):
        with tarfile.open(self.tar, mode='w') as tar:
            for name in sorted(browser['REQUIRED'] - set(omit)) + list(extra):
                entry = tarfile.TarInfo('./' + name)
                payload = arch if name in browser['PROGRAMS'] | browser['LIBRARIES'] else b'fixture'
                if name == browser['CAPABILITIES'] and capabilities is not None:
                    payload = capabilities
                entry.mode = 0o7777
                entry.size = len(payload)
                tar.addfile(entry, io.BytesIO(payload))
        return hashlib.sha256(self.tar.read_bytes()).hexdigest()

    def test_failure_and_retry(self):
        self.archive(['snapshot_blob.bin'])
        with self.assertRaisesRegex(ValueError, 'SHA-256 mismatch'):
            browser['install'](self.guest, self.tar, '0' * 64)
        for params, error in [({}, 'Incomplete'), ({'extra': ['snapshot_blob.bin'], 'omit': ['chrome']}, 'Incomplete'),
                              ({'extra': ['snapshot_blob.bin'], 'arch': b'wrong'}, 'ARM64 ELF')]:
            digest = self.archive(**params)
            with self.assertRaisesRegex(ValueError, error):
                browser['install'](self.guest, self.tar, digest)
            self.assertEqual(list(self.opt.iterdir()), [])

    def test_interrupted_copy(self):
        digest = self.archive(['v8_context_snapshot.bin'])
        from unittest.mock import patch
        with patch('shutil.copyfileobj', side_effect=InterruptedError):
            with self.assertRaises(InterruptedError):
                browser['install'](self.guest, self.tar, digest)
        self.assertEqual(list(self.opt.iterdir()), [])
        browser['install'](self.guest, self.tar, digest)
        self.assertTrue((self.target / 'chrome').exists())

    def test_modes_and_existing_install(self):
        digest = self.archive(['snapshot_blob.bin', 'locales/zh-CN.pak'])
        browser['install'](self.guest, self.tar, digest)
        for name, mode in [('chrome-sandbox', 0o4755), ('chrome', 0o755), ('locales/zh-CN.pak', 0o644)]:
            self.assertEqual(stat.S_IMODE((self.target / name).stat().st_mode), mode)
        self.assertEqual((self.target / 'archive.sha256').read_text().strip(), digest)
        with self.assertRaises(ValueError):
            browser['install'](self.guest, self.tar, digest)

    def test_viewport_capability(self):
        name = browser['CAPABILITIES']
        extra = ['snapshot_blob.bin', name]
        with self.assertRaisesRegex(ValueError, 'Unexpected Chromium capabilities'):
            browser['install'](self.guest, self.tar, self.archive(extra))
        self.assertEqual(list(self.opt.iterdir()), [])
        payload = b'wayland-egl-viewport-v1\n'
        digest = self.archive(extra, capabilities=payload)
        browser['install'](self.guest, self.tar, digest)
        self.assertEqual((self.target / name).read_bytes(), payload)
        self.assertEqual(stat.S_IMODE((self.target / name).stat().st_mode), 0o644)

    def test_ahb_capability(self):
        name = browser['CAPABILITIES']
        extra = ['snapshot_blob.bin', name]
        for wrong in [b'mediacodec-ahb-v1\n', b'wayland-egl-viewport-v1\nmediacodec-ahb-v2\n']:
            with self.assertRaisesRegex(ValueError, 'Unexpected Chromium capabilities'):
                browser['install'](self.guest, self.tar, self.archive(extra, capabilities=wrong))
        payload = b'wayland-egl-viewport-v1\nmediacodec-ahb-v1\n'
        digest = self.archive(extra, capabilities=payload)
        browser['install'](self.guest, self.tar, digest)
        self.assertEqual((self.target / name).read_bytes(), payload)

    def test_unexpected_entries(self):
        for name in ['chrome', '../outside', 'locales/../unexpected.pak']:
            digest = self.archive(['v8_context_snapshot.bin', name])
            with self.assertRaises(ValueError):
                browser['install'](self.guest, self.tar, digest)
            self.assertEqual(list(self.opt.iterdir()), [])


if __name__ == '__main__':
    unittest.main()
