import io
import os
import sys
import tempfile
import unittest
import zipfile
from unittest.mock import patch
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

    def test_automatic_output(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "Game Backup.zip"
            with zipfile.ZipFile(source, "w") as archive:
                archive.writestr("app0/eboot.bin", b"boot")
                archive.writestr("app0/data/music.zip", b"game asset")
            original = source.read_bytes()
            first = extract_game(source)
            second = extract_game(source)
            self.assertEqual(first, source.with_name("Game Backup-extracted"))
            self.assertNotEqual(first, second)
            for output in (first, second):
                self.assertEqual((output / "app0/data/music.zip").read_bytes(), b"game asset")
            self.assertEqual(source.read_bytes(), original)

    def test_nested_game(self):
        base = tempfile.gettempdir()
        if os.name == "nt":
            base = "\\\\?\\" + base
        with tempfile.TemporaryDirectory(dir=base) as folder:
            source = Path(folder) / "backup.zip"
            inner = io.BytesIO()
            with zipfile.ZipFile(inner, "w", zipfile.ZIP_DEFLATED) as archive:
                archive.writestr("title.exfat", image())
            with zipfile.ZipFile(source, "w") as archive:
                archive.writestr("folder/disc.zip", inner.getvalue())
                archive.writestr("folder/readme", b"keep")
                archive.writestr("folder/disc-extracted", b"collision")
            output = extract_game(source)
            boots = list(output.rglob("eboot.bin"))
            self.assertEqual(len(boots), 1)
            self.assertEqual(boots[0].read_bytes()[:4], b"\x7fELF")
            self.assertEqual((output / "folder/readme").read_bytes(), b"keep")
            self.assertEqual((output / "folder/disc-extracted").read_bytes(), b"collision")

    def test_multiple_images(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "backup.zip"
            inner = io.BytesIO()
            with zipfile.ZipFile(inner, "w") as archive:
                archive.writestr("eboot.bin", b"boot")
            with zipfile.ZipFile(source, "w") as archive:
                archive.writestr("first.img", inner.getvalue())
                archive.writestr("second", inner.getvalue())
                archive.writestr("other.img", b"plain data")
            messages = []
            output = extract_game(source, report=messages.append)
            self.assertEqual(len(list(output.rglob("eboot.bin"))), 2)
            self.assertEqual(sum(line.startswith("Game folder:") for line in messages), 2)
            self.assertEqual((output / "other.img").read_bytes(), b"plain data")
            single = extract_game(source, nested=False)
            self.assertFalse(list(single.rglob("eboot.bin")))

    def test_nested_failure(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "backup.zip"
            inner = io.BytesIO()
            with zipfile.ZipFile(inner, "w") as archive:
                archive.writestr("../escape", b"bad")
            with zipfile.ZipFile(source, "w") as archive:
                archive.writestr("disc.zip", inner.getvalue())
            with self.assertRaises(ValueError):
                extract_game(source)
            self.assertEqual(list(source.parent.iterdir()), [source])

    def test_space(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "backup.zip"
            with zipfile.ZipFile(source, "w") as archive:
                archive.writestr("file", b"data")
            with patch("extract_game.shutil.disk_usage") as usage:
                usage.return_value.free = 3
                with self.assertRaisesRegex(OSError, "space"):
                    extract_game(source)
            self.assertEqual(list(source.parent.iterdir()), [source])

    def test_split(self):
        with tempfile.TemporaryDirectory() as folder:
            buffer = io.BytesIO()
            with zipfile.ZipFile(buffer, "w") as archive:
                archive.writestr("app0/eboot.bin", b"boot")
            data = buffer.getvalue()
            parts = [Path(folder) / f"title.zip.{i+1:03d}" for i in range(3)]
            for index, path in enumerate(parts):
                path.write_bytes(data[50*index:50*(index+1)] if index < 2 else data[100:])
            result = extract_game(parts[-1])
            self.assertEqual((result / "app0/eboot.bin").read_bytes(), b"boot")
            self.assertEqual(b"".join(path.read_bytes() for path in parts), data)
            outer = Path(folder) / "outer.zip"
            with zipfile.ZipFile(outer, "w") as archive:
                for path in reversed(parts):
                    archive.write(path, path.name)
            result = extract_game(outer)
            self.assertEqual(len(list(result.rglob("eboot.bin"))), 1)

    def test_missing_part(self):
        with tempfile.TemporaryDirectory() as folder:
            first = Path(folder) / "title.001"
            first.write_bytes(b"first")
            first.with_suffix(".003").write_bytes(b"third")
            with self.assertRaisesRegex(ValueError, "002"):
                extract_game(first)
            self.assertEqual(len(list(first.parent.iterdir())), 2)

    def test_tar(self):
        import tarfile
        with tempfile.TemporaryDirectory() as folder:
            for mode in ("w", "w:gz", "w:bz2", "w:xz"):
                source = Path(folder) / "backup.bin"
                with tarfile.open(source, mode) as archive:
                    entry = tarfile.TarInfo("./app0/eboot.bin")
                    entry.size = 4
                    archive.addfile(entry, io.BytesIO(b"boot"))
                self.assertEqual((extract_game(source) / "app0/eboot.bin").read_bytes(), b"boot")

    def test_bad_tar(self):
        import tarfile
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "backup.tar"
            for name, kind in (("../escape", tarfile.REGTYPE), ("link", tarfile.SYMTYPE),
                               ("link", tarfile.LNKTYPE), ("pipe", tarfile.FIFOTYPE)):
                with tarfile.open(source, "w") as archive:
                    entry = tarfile.TarInfo(name)
                    entry.type = kind
                    archive.addfile(entry)
                with self.assertRaises(ValueError):
                    extract_game(source)
                self.assertEqual(list(source.parent.iterdir()), [source])

    def test_signatures(self):
        from extract_game import detect_format
        for sig, kind in ((b"7z\xbc\xaf\x27\x1c", "7z"), (b"Rar!\x1a\x07\x01\0", "rar5"),
                          (b"Rar!\x1a\x07\0", "rar"), (bytes(3) + b"NTFS    ", "ntfs"),
                          (bytes(82) + b"FAT32   ", "fat"), (bytes(32769) + b"CD001", "iso"),
                          (bytes(32769) + b"BEA01", "udf"), (b"\x28\xb5\x2f\xfd", "zstd")):
            self.assertEqual(detect_format(sig), kind)

    def test_unsafe_listing(self):
        from extract_game import external_entries
        for field in ("Symbolic Link = x", "Hard Link = x", "Encrypted = +", "Alternate Stream = +",
                      "Path = other", "Split After = +", "invalid"):
            with self.assertRaises(ValueError):
                list(external_entries(f"Path = file\nSize = 1\n{field}\n\n"))

    def test_external(self):
        import subprocess
        from extract_game import find_7zip
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "app0").mkdir()
            (root / "app0/eboot.bin").write_bytes(b"boot")
            (root / "app0/other").write_bytes(b"other")
            source = root / "game.bin"
            subprocess.run([find_7zip(), "a", "-t7z", str(source), "app0"], cwd=root,
                           stdout=subprocess.DEVNULL, check=True)
            output = extract_game(source)
            self.assertEqual((output / "app0/eboot.bin").read_bytes(), b"boot")
            self.assertEqual((output / "app0/other").read_bytes(), b"other")

    def test_zstd(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "game.zip.zst"
            inner = io.BytesIO()
            with zipfile.ZipFile(inner, "w") as archive:
                archive.writestr("eboot.bin", b"boot")
            data = inner.getvalue()
            source.write_bytes(b"\x28\xb5\x2f\xfd\x20" + bytes([len(data)]) +
                               (len(data) * 8 + 1).to_bytes(3, "little") + data)
            result = extract_game(source)
            self.assertEqual(next(result.rglob("eboot.bin")).read_bytes(), b"boot")

    def test_package(self):
        import struct
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "dump.bin"
            param = b'{"titleId":"TEST00001","contentVersion":"01.00"}'
            data = bytearray(0x600)
            data[:4] = b"\x7fCNT"
            struct.pack_into(">I4xI", data, 0x10, 1, 0x5a0)
            struct.pack_into(">I12xII", data, 0x5a0, 0x2000, len(data), len(param))
            for kind, flags, label in ((32, 0x20000, "Base game"), (32, 0x100000, "Update"),
                                       (33, 0, "DLC"), (34, 0, "DLC")):
                struct.pack_into(">II", data, 0x74, kind, flags)
                source.write_bytes(data + param)
                messages = []
                result = extract_game(source, report=messages.append)
                self.assertEqual((result / "sce_sys/param.json").read_bytes(), param)
                self.assertIn(label, "\n".join(messages))
                self.assertIn("metadata only", "\n".join(messages))
            wrapper = bytearray(0x100)
            wrapper[:4] = b"\x7fFIH"
            struct.pack_into("<Q", wrapper, 0x58, len(wrapper))
            source.write_bytes(wrapper + data + param)
            self.assertEqual((extract_game(source) / "sce_sys/param.json").read_bytes(), param)
            source.write_bytes(data + param[:-1])
            with self.assertRaisesRegex(ValueError, "outside"):
                extract_game(source)

    def test_game_info(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "dump.zip"
            with zipfile.ZipFile(source, "w") as archive:
                archive.writestr("app0/eboot.bin", b"\x7fELF")
                archive.writestr("app0/sce_sys/param.json", b'{"titleId":"TEST00001","contentVersion":"01.00"}')
                archive.writestr("app0/sce_module/a.prx", b"\x7fELF")
            messages = []
            extract_game(source, report=messages.append)
            for expected in ("TEST00001", "01.00", "ELF", "sce_module"):
                self.assertIn(expected, "\n".join(messages))

    def test_embedded_volume(self):
        import struct
        base = tempfile.gettempdir()
        if os.name == "nt":
            base = "\\\\?\\" + base
        with tempfile.TemporaryDirectory(dir=base) as folder:
            source = Path(folder) / "image.pkg"
            wrapper = bytearray(0x1000)
            wrapper[:4] = b"\x7fFIH"
            wrapper[0x100:0x104] = b"\x7fCNT"
            payload = image()
            struct.pack_into("<QQ", wrapper, 0x10, len(wrapper), len(payload))
            struct.pack_into("<Q", wrapper, 0x58, 0x100)
            source.write_bytes(wrapper + payload)
            output = extract_game(source)
            self.assertEqual((output / "volume-extracted/eboot.bin").read_bytes()[:4], b"\x7fELF")
            source.write_bytes(wrapper + payload[:-1])
            with self.assertRaisesRegex(ValueError, "outside"):
                extract_game(source)

    def test_tar_integrity(self):
        import tarfile
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "game.tar.gz"
            with tarfile.open(source, "w:gz") as archive:
                entry = tarfile.TarInfo("eboot.bin")
                entry.size = 4
                archive.addfile(entry, io.BytesIO(b"boot"))
            source.write_bytes(source.read_bytes()[:-4])
            with self.assertRaises((ValueError, OSError, EOFError, tarfile.TarError)):
                extract_game(source)
            self.assertEqual(list(source.parent.iterdir()), [source])

    def test_bad_crc(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "game.zip"
            with zipfile.ZipFile(source, "w") as archive:
                archive.writestr("eboot.bin", b"uniquePayload")
            source.write_bytes(source.read_bytes().replace(b"uniquePayload", b"brokenPayload"))
            with self.assertRaises(zipfile.BadZipFile):
                extract_game(source)
            self.assertEqual(list(source.parent.iterdir()), [source])

    def test_multiformat(self):
        import tarfile
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "dump.zip"
            data = io.BytesIO()
            with tarfile.open(fileobj=data, mode="w:gz") as archive:
                entry = tarfile.TarInfo("app0/eboot.bin")
                entry.size = 4
                archive.addfile(entry, io.BytesIO(b"boot"))
            with zipfile.ZipFile(source, "w") as archive:
                archive.writestr("title.bin", data.getvalue())
            output = extract_game(source)
            self.assertEqual((output / "title-extracted/app0/eboot.bin").read_bytes(), b"boot")

    def test_volume_image(self):
        import struct
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "game.img"
            boot = bytearray(512)
            boot[:11] = b"\xeb\x58\x90MSDOS5.0"
            struct.pack_into("<HBHBHHBHHH", boot, 11, 512, 1, 32, 2, 0, 0, 248, 0, 63, 255)
            struct.pack_into("<IIIHHIHH", boot, 28, 0, 66600, 512, 0, 0, 2, 1, 6)
            boot[64:67] = b"\x80\0\x29"
            boot[71:90] = b"NO NAME    FAT32   "
            boot[510:] = b"\x55\xaa"
            with source.open("wb") as stream:
                stream.write(boot)
                for sector in (32, 544):
                    stream.seek(sector * 512)
                    stream.write(struct.pack("<IIII", 0x0ffffff8, 0xffffffff, 0x0fffffff, 0x0fffffff))
                stream.seek(1056 * 512)
                stream.write(struct.pack("<11sB14xHI", b"EBOOT   BIN", 32, 3, 4))
                stream.seek(1057 * 512)
                stream.write(b"boot")
                stream.truncate(66600 * 512)
            output = extract_game(source)
            self.assertEqual((output / "EBOOT.BIN").read_bytes(), b"boot")

    def test_missing_volume(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "backup.zip"
            with zipfile.ZipFile(source, "w") as archive:
                archive.writestr("backup.002", b"second")
            with self.assertRaisesRegex(ValueError, "001"):
                extract_game(source)
            self.assertEqual(list(source.parent.iterdir()), [source])

    def test_multipart_rar(self):
        from extract_game import first_part
        with tempfile.TemporaryDirectory() as folder:
            first = Path(folder) / "Title.part01.rar"
            second = Path(folder) / "Title.part02.rar"
            second.write_bytes(b"part")
            with self.assertRaisesRegex(ValueError, "Missing first"):
                first_part(second)
            first.write_bytes(b"part")
            self.assertEqual(first_part(second), first)

    def test_7zip_corruption(self):
        import subprocess
        from extract_game import find_7zip
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            payload = root / "eboot.bin"
            payload.write_bytes(b"test data")
            source = root / "game.7z"
            subprocess.run([find_7zip(), "a", "-mx=0", str(source), payload.name], cwd=root,
                           stdout=subprocess.DEVNULL, check=True)
            source.write_bytes(source.read_bytes().replace(b"test data", b"wrongdata"))
            with self.assertRaises(ValueError):
                extract_game(source)
            self.assertFalse((root / "game-extracted").exists())

    def test_existing_output(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "dump"
            source.write_bytes(image())
            with self.assertRaises(FileExistsError):
                extract_game(source, source.parent)
            self.assertEqual(source.read_bytes(), image())


if __name__ == "__main__":
    unittest.main()
