import os
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "core/relinker/relinker/tests"))
from test_exfat import CLUSTER, HEAP, image, record

from extract_game import extract_game


class ExtractionTests(unittest.TestCase):
    def test_volume(self):
        base = tempfile.gettempdir()
        if os.name == "nt":
            base = "\\\\?\\" + base
        with tempfile.TemporaryDirectory(dir=base) as folder:
            source = Path(folder) / "volume.img"
            output = Path(folder) / "game"
            source.write_bytes(image())
            extract_game(source, output)
            asset = output / "Media" / "long name ألعاب 🌍.dat"
            self.assertEqual(asset.read_bytes(), b"A" * CLUSTER + b"BBBB" + bytes(4))
            self.assertEqual((output / "icon0.png").read_bytes(), b"\x89PNG\r\n\x1a\nicon")
            self.assertEqual((output / "sce_sys" / ("v" * 255)).read_bytes(), b"")

    def test_zip(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "dump"
            output = Path(folder) / "game"
            data = b"asset" * 300000
            with zipfile.ZipFile(source, "w", zipfile.ZIP_DEFLATED) as archive:
                archive.writestr("app0/data/file", data)
                archive.writestr("app0/", b"")
                archive.writestr("empty/", b"")
            extract_game(source, output)
            self.assertEqual((output / "app0/data/file").read_bytes(), data)
            self.assertTrue((output / "empty").is_dir())

    def test_rejected_inputs(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "dump"
            output = Path(folder) / "game"
            link = zipfile.ZipInfo("symlink")
            link.external_attr = 0o120777 << 16
            for path in ("../escape", "/absolute", "C:/bad", "a\\b", "NUL.txt", "a:b",
                         "Dir/FILE", "DIR/other", "Dir/file/child", link):
                with self.subTest(path=path):
                    with zipfile.ZipFile(source, "w") as archive:
                        archive.writestr("Dir/file", b"data")
                        archive.writestr("a/b" if path == "a\\b" else path, b"../escape")
                    if path == "a\\b":
                        source.write_bytes(source.read_bytes().replace(b"a/b", b"a\\b"))
                    with self.assertRaises(ValueError):
                        extract_game(source, output)
                    self.assertFalse(output.exists())
                    self.assertFalse((source.parent / "escape").exists())
            damaged = image()
            cycle = record("loop", 4, CLUSTER, directory=True)
            pos = HEAP + 5 * CLUSTER
            damaged[pos:pos+CLUSTER] = cycle.ljust(CLUSTER, b"\0")
            source.write_bytes(damaged)
            with self.assertRaisesRegex(ValueError, "repeated"):
                extract_game(source, output)
            self.assertFalse(output.exists())

    def test_existing_output(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "dump"
            source.write_bytes(image())
            with self.assertRaises(FileExistsError):
                extract_game(source, source.parent)
            self.assertEqual(source.read_bytes(), image())


if __name__ == "__main__":
    unittest.main()
