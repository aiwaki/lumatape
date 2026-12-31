import hashlib
import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile


class ReShadePackageTests(unittest.TestCase):
    def setUp(self):
        spec = importlib.util.spec_from_file_location('package_reshade', Path(__file__).with_name('package-reshade.py'))
        p = self.pack = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(p)
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        p.ROOT = Path(temp.name).resolve()
        p.FOLDER = p.ROOT / 'extras' / 'reshade'
        p.FOLDER.mkdir(parents=True)
        p.FX = p.FOLDER / 'LumaTape.fx'
        for file in (p.FX, p.FOLDER / 'README.md', p.FOLDER / 'README.en.md', p.ROOT / 'LICENSE'):
            file.write_bytes(b'original')
        self.archive = p.ROOT / 'dist' / 'LumaTape-ReShade-FX.zip'
        self.sha = self.archive.with_suffix('.zip.sha256')
        p.package(p.FX.read_bytes())
        self.first = self.archive.read_bytes(), self.sha.read_bytes()

    def test_edit_during_validation_cannot_enter_package(self):
        self.pack.FX.write_bytes(b'not tested')
        with self.assertRaisesRegex(RuntimeError, 'changed during validation'):
            self.pack.package(b'original')
        self.assertEqual(self.first, (self.archive.read_bytes(), self.sha.read_bytes()))

    def test_contention_and_reproducibility(self):
        p = self.pack
        with p.publish_lock():
            with self.assertRaises(OSError):
                p.package(b'original')
        p.package(b'original')
        self.assertEqual(self.first, (self.archive.read_bytes(), self.sha.read_bytes()))
        p.FX.write_bytes(b'new')
        p.package(b'new')
        self.assertEqual(self.sha.read_text().split()[0], hashlib.sha256(self.archive.read_bytes()).hexdigest())
        with zipfile.ZipFile(self.archive) as z:
            self.assertEqual(z.read('LumaTape.fx'), b'new')

    def test_blocked_archive_preserves_matching_checksum(self):
        self.pack.FX.write_bytes(b'next')
        replace = Path.replace

        def locked_zip(path, target):
            if target == self.archive:
                raise PermissionError('open ZIP')
            return replace(path, target)

        with patch.object(Path, 'replace', locked_zip), self.assertRaises(PermissionError):
            self.pack.package(b'next')
        self.assertEqual(self.first, (self.archive.read_bytes(), self.sha.read_bytes()))


if __name__ == '__main__':
    unittest.main()
