import io
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from test_guest_module_directories import main_fixture, module_with_symbol

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools"))
import exfat


CLUSTER = 65536
HEAP = 4096 * 512


def record(name, first, size, directory=False, contiguous=True, valid=None, extra=b""):
    raw = name.encode("utf-16-le")
    names = b"".join(b"\xc1\0" + raw[i:i+30].ljust(30, b"\0") for i in range(0, len(raw), 30)) + extra
    stream = struct.pack("<BBxB4xQ4xIQ", 0xc0, 3 if contiguous else 1, len(raw)//2,
                         size if valid is None else valid, first, size)
    primary = struct.pack("<BB2xB27x", 0x85, 1 + len(names)//32, 16 if directory else 32)
    data = bytearray(primary + stream + names)
    checksum = 0
    for i, value in enumerate(data):
        if i not in (2, 3):
            checksum = ((checksum >> 1) + (checksum % 2) * 32768 + value) % 65536
    struct.pack_into("<H", data, 2, checksum)
    return data


def image():
    data = bytearray(HEAP + CLUSTER * 16)
    data[:11] = b"\xeb\x76\x90EXFAT   "
    data[510:512] = b"\x55\xaa"
    struct.pack_into("<QQIIIII", data, 64, 63, len(data)//512, 2048, 1920, 4096, 16, 4)
    data[108:111] = bytes([9, 7, 1])
    for cluster, link in [(4, 0xffffffff), (8, 11), (11, 0xffffffff)]:
        struct.pack_into("<I", data, 2048*512 + cluster*4, link)

    def put(cluster, content):
        pos = HEAP + (cluster - 2) * CLUSTER
        data[pos:pos+len(content)] = content

    boot = main_fixture()
    prx = module_with_symbol(True, symbolic=True)
    put(4, record("eboot.bin", 5, len(boot)) + record("sce_module", 6, CLUSTER, True) +
        record("Media", 7, CLUSTER, True) + record("sce_sys", 12, CLUSTER, True) +
        record("icon0.png", 14, 12, extra=b"\xe0" + bytes(31)) + record("decrypted", 15, CLUSTER, True))
    put(5, boot)
    put(6, record("provider.prx", 9, len(prx)) + record("planted.guest.prx", 9, len(prx)))
    put(7, record("long name ألعاب 🌍.dat", 8, CLUSTER+8, contiguous=False, valid=CLUSTER+4))
    put(8, b"A" * CLUSTER)
    put(9, prx)
    put(11, b"BBBBhide")
    put(12, record("param.json", 13, 13) + record("v" * 255, 13, 0, extra=b"\xe0" + bytes(31)))
    put(13, b'{"title":"X"}')
    put(14, b"\x89PNG\r\n\x1a\nicon")
    put(15, record("alternate.elf", 16, len(boot)))
    put(16, boot)
    return data


def reject(action):
    try:
        action()
    except ValueError:
        return
    raise AssertionError("invalid image accepted")


def large_volume():
    class SparseImage(io.BytesIO):
        def seek(self, offset, whence=0):
            if whence == os.SEEK_END:
                return 16096690176
            return super().seek(offset, whence)

        def read(self, size):
            if self.tell() == HEAP + 13 * CLUSTER + 2**32:
                return b"tail"[:size]
            return super().read(size)

    data = image()
    struct.pack_into("<Q", data, 72, 16096690176 // 512)
    struct.pack_into("<I", data, 92, 0x3bf50)
    root = HEAP + 2 * CLUSTER
    entry = record("large.dat", 15, 2**32 + 4)
    data[root:root+len(entry)] = entry
    volume = exfat.Volume(SparseImage(data))
    assert volume.read(volume.lookup("large.dat"), 2**32, 64) == b"tail"


def main():
    large_volume()
    data = image()
    root = HEAP + 2 * CLUSTER
    reject(lambda: exfat.Volume(io.BytesIO(data[:-1])))
    for name in ("..", "C:boot", "a/b", "CON.txt", "a\\b"):
        reject(lambda: exfat.safe_name(name))
    broken = data.copy()
    broken[root+2] ^= 1
    reject(lambda: exfat.inspect_image(exfat.Volume(io.BytesIO(broken))))
    broken = data.copy()
    critical = record("eboot.bin", 5, 4, extra=b"\xc2" + bytes(31))
    broken[root:root+len(critical)] = critical
    reject(lambda: exfat.inspect_image(exfat.Volume(io.BytesIO(broken))))
    broken = data.copy()
    struct.pack_into("<I", broken, 2048*512+11*4, 8)
    damaged = exfat.Volume(io.BytesIO(broken))
    asset = "/Media/long name ألعاب 🌍.dat"
    reject(lambda: damaged.read(damaged.lookup(asset), 0, 1))
    with tempfile.TemporaryDirectory() as folder:
        source = Path(folder) / "source.exfat"
        source.write_bytes(data)
        icon = Path(folder) / "saved.png"
        inspect = [sys.executable, exfat.__file__, "inspect", source, "--icon", icon]
        report = json.loads(subprocess.check_output(inspect))
        assert report["entry_magic"] == "7f454c46" and icon.read_bytes().endswith(b"icon")
        assert report["decrypted"] == ["alternate.elf"]
        assert subprocess.run(inspect, capture_output=True).returncode != 0
        volume = exfat.Volume(io.BytesIO(data))
        assert exfat.inspect_image(volume)["param"] == {"title": "X"}
        assert volume.lookup("sce_sys/" + "v" * 255).size == 0
        invalid = data.copy()
        invalid[HEAP + 3 * CLUSTER:HEAP + 3 * CLUSTER + 4] = bytes(4)
        reject(lambda: exfat.convert(exfat.Volume(io.BytesIO(invalid)), Path(folder) / "bad", sys.argv[1], False))
        for windows in (False, True):
            output = Path(folder) / str(windows)
            command = [sys.executable, exfat.__file__, "convert", source, output, "--relinker", sys.argv[1]]
            if windows:
                command.extend(["--windows", "--entry", "decrypted/alternate.elf"])
            subprocess.run(command, check=True, timeout=60)
            assert (output / ("app.exe" if windows else "app.elf")).is_file()
            assert not list(output.rglob("*.dat"))
            assert not list(output.rglob("eboot.bin"))
            assert source.read_bytes() == data
            app = exfat.AppRoot(volume, output / "converted")
            assert app.read("/EBOOT.BIN", 4, 0, 0) == b"\x7fELF"
            assert app.read("/icon0.png", 16, 0, 0) == b"\x89PNG\r\n\x1a\nicon"
            assert app.read(asset, 20, CLUSTER-2, 0) == b"AABBBB" + bytes(4)
            assert app.read(asset, 2, CLUSTER+8, 0) == b""
            names = app.readdir("/sce_module", 0)
            assert "provider.prx" in names and "planted.guest.prx" not in names
            try:
                app.read("/sce_module/planted.guest.prx", 4, 0, 0)
            except OSError:
                pass
            else:
                raise AssertionError("image module served")
            module = next(name for name in names if name.endswith(".guest.prx"))
            assert app.read("/sce_module/" + module, 4, 0, 0) == (output / "converted/sce_module" / module).read_bytes()[:4]
            try:
                app.open(asset, os.O_RDWR)
            except OSError:
                pass
            else:
                raise AssertionError("writable mount")
            assert subprocess.run(command, capture_output=True).returncode != 0


if __name__ == "__main__":
    main()
