"""Inspect, convert and serve a raw exFAT game volume without copying its assets."""

import argparse
import errno
import json
import os
import stat
import struct
import subprocess
import sys
import tempfile
from array import array
from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def safe_name(name):
    require(name and not name.endswith((" ", ".")) and
            not any(ord(c) < 32 or c in '"*/:<>?\\|' for c in name), "invalid exFAT filename")
    base = name.split(".")[0].rstrip().upper()
    require(base not in {"AUX", "CON", "NUL", "PRN", "CONIN$", "CONOUT$"} and
            not (base.startswith(("COM", "LPT")) and base[3:].isdigit()), "reserved filename")
    return name


@dataclass(frozen=True)
class Entry:
    name: str
    first: int
    size: int
    valid: int
    contiguous: bool
    directory: bool


class Volume:
    def __init__(self, stream):
        self.stream = stream
        self.length = stream.seek(0, os.SEEK_END)
        boot = self.read_at(0, 512)
        require(boot[3:11] == b"EXFAT   " and boot[510:] == b"\x55\xaa", "expected a raw exFAT volume")
        sectors, fat, fat_size, heap, self.count, root = struct.unpack_from("<QIIIII", boot, 72)
        shift, cluster_shift, fats = boot[108:111]
        require(9 <= shift <= 12 and cluster_shift + shift <= 25 and fats in (1, 2), "invalid exFAT geometry")
        active = boot[106] & 1
        require(active < fats and sectors << shift <= self.length and 0 < self.count <= 0xfffffff5 and
                fat >= 24 and fat + fats * fat_size <= heap and (fat_size << shift) >= (self.count + 2) * 4 and
                heap + (self.count << cluster_shift) <= sectors, "invalid or truncated exFAT volume")
        self.fat = (fat + active * fat_size) << shift
        self.heap = heap << shift
        self.cluster = 1 << (shift + cluster_shift)
        self.root = Entry("", root, 0, 0, False, True)
        self.offset(root)
        self.fat_page = lru_cache(maxsize=64)(self._fat_page)
        self.children = lru_cache(maxsize=64)(self._children)
        self.chain = lru_cache(maxsize=8)(self._chain)

    def read_at(self, offset, size):
        require(0 <= offset <= self.length and 0 <= size <= self.length - offset, "read outside image")
        self.stream.seek(offset)
        data = self.stream.read(size)
        require(len(data) == size, "short image read")
        return data

    def offset(self, cluster):
        require(2 <= cluster < self.count + 2, "invalid exFAT cluster")
        return self.heap + (cluster - 2) * self.cluster

    def _fat_page(self, page):
        return self.read_at(self.fat + page * 512, 512)

    def clusters(self, first):
        seen = set()
        cluster = first
        while cluster != 0xffffffff:
            self.offset(cluster)
            require(cluster not in seen, "cyclic exFAT chain")
            seen.add(cluster)
            yield cluster
            cluster, = struct.unpack_from("<I", self.fat_page(cluster // 128), cluster % 128 * 4)

    def _chain(self, entry):
        chain = array("I")
        for cluster in self.clusters(entry.first):
            require(len(chain) * self.cluster < entry.size, "long exFAT chain")
            chain.append(cluster)
        require(len(chain) * self.cluster >= entry.size, "short exFAT chain")
        return chain

    def read(self, entry, offset, size):
        require(not entry.directory and offset >= 0 and size >= 0, "invalid file read")
        end = min(entry.size, offset + size)
        if offset >= end:
            return b""
        data = bytearray(end - offset)
        stop = min(end, entry.valid)
        if stop > offset and entry.contiguous:
            data[:stop-offset] = self.read_at(self.offset(entry.first) + offset, stop - offset)
        elif stop > offset:
            chain = self.chain(entry)
            pos = offset
            while pos < stop:
                index, inside = divmod(pos, self.cluster)
                amount = min(stop - pos, self.cluster - inside)
                data[pos-offset:pos-offset+amount] = self.read_at(self.offset(chain[index]) + inside, amount)
                pos += amount
        return bytes(data)

    def records(self, entry):
        require(entry.directory, "expected directory")
        if entry == self.root:
            clusters = self.clusters(entry.first)
        elif entry.contiguous:
            clusters = range(entry.first, entry.first + entry.size // self.cluster)
        else:
            clusters = self.chain(entry)
        for index, cluster in enumerate(clusters):
            require(index * self.cluster < 256 << 20, "oversized exFAT directory")
            data = self.read_at(self.offset(cluster), self.cluster)
            for pos in range(0, len(data), 32):
                if not data[pos]:
                    return
                yield data[pos:pos+32]

    def _children(self, parent):
        result = {}
        records = self.records(parent)
        for primary in records:
            if primary[0] != 0x85:
                continue
            count = primary[1]
            require(2 <= count <= 255, "unsupported exFAT entry set")
            parts = [next(records, b"") for _ in range(count)]
            require(all(parts) and parts[0][0] == 0xc0, "missing stream extension")
            checksum = 0
            for i, byte in enumerate(primary + b"".join(parts)):
                if i not in (2, 3):
                    checksum = (((checksum & 1) << 15) + (checksum >> 1) + byte) & 65535
            require(checksum == int.from_bytes(primary[2:4], "little"), "invalid exFAT entry checksum")
            stream = parts[0]
            length = stream[3]
            names = 1 + (length + 14) // 15
            require(length and count >= names and all(p[0] == 0xc1 for p in parts[1:names]) and
                    all(p[0] & 0xe0 == 0xe0 for p in parts[names:]), "invalid exFAT name entries")
            name = safe_name(b"".join(p[2:] for p in parts[1:names])[:2*length].decode("utf-16-le"))
            valid, first, size = struct.unpack_from("<Q4xIQ", stream, 8)
            directory = bool(primary[4] & 16)
            contiguous = bool(stream[1] & 2)
            require(valid <= size <= self.count * self.cluster, "invalid exFAT length")
            if directory:
                require(valid == size and 0 < size <= 256 << 20 and size % self.cluster == 0, "bad directory size")
            if size:
                self.offset(first)
                if contiguous:
                    self.offset(first + (size - 1) // self.cluster)
            key = name.casefold()
            require(key not in result, "ambiguous exFAT filename")
            result[key] = Entry(name, first, size, valid, contiguous, directory)
        return result

    def lookup(self, path):
        entry = self.root
        for component in path.strip("/").split("/") if path.strip("/") else ():
            if not entry.directory:
                raise NotADirectoryError(path)
            entry = self.children(entry).get(component.casefold())
            if entry is None:
                raise FileNotFoundError(path)
        return entry


def inspect_image(volume, entry="eboot.bin"):
    files = volume.children(volume.root)
    report = {"entries": [entry.name for entry in files.values()], "cluster_bytes": volume.cluster}
    if entry != "eboot.bin" or entry in files:
        report["entry"] = entry
        report["entry_magic"] = volume.read(volume.lookup(entry), 0, 4).hex()
    if "decrypted" in files and files["decrypted"].directory:
        report["decrypted"] = [item.name for item in volume.children(files["decrypted"]).values()]
    try:
        param = volume.lookup("sce_sys/param.json")
    except FileNotFoundError:
        pass
    else:
        require(param.size <= 4 << 20, "oversized param.json")
        report["param"] = json.loads(volume.read(param, 0, param.size))
    return report


def stage(volume, entry, path):
    with path.open("xb") as output:
        for offset in range(0, entry.size, 1 << 20):
            output.write(volume.read(entry, offset, 1 << 20))


def convert(volume, output, relinker, windows, executable="eboot.bin"):
    boot = volume.lookup(executable)
    require(volume.read(boot, 0, 4) == b"\x7fELF", f"{executable!r} must be a decrypted ELF")
    modules = [name for name in ("sce_module", "sce_modules", "prx") if name in volume.children(volume.root)]
    require(modules, "missing module directory")
    output.mkdir()
    with tempfile.TemporaryDirectory(dir=output) as temp:
        source = Path(temp) / "eboot.bin"
        stage(volume, boot, source)
        for name in modules:
            folder = source.parent / name
            folder.mkdir()
            for entry in volume.children(volume.lookup(name)).values():
                if entry.directory or entry.name.endswith(".guest.prx"):
                    continue
                magic = volume.read(entry, 0, 4)
                if magic == b"\x7fELF":
                    stage(volume, entry, folder / entry.name)
                elif magic in (b"\x4f\x15\x3d\x1d", b"\x54\x14\xf5\xee"):
                    print(f"Skipping SELF container {entry.name!r}", file=sys.stderr)
        target = output / ("app.exe" if windows else "app.elf")
        subprocess.run([relinker, *(["--windows"] if windows else []), str(source), str(target)], check=True)
    generated = output / "app0"
    if generated.exists():
        generated.rename(output / "converted")
    else:
        (output / "converted").mkdir()
    print(f"Converted to {target}. Mount the same image at {output / 'app0'} before launching.")


class AppRoot:
    def __init__(self, volume, converted):
        self.volume = volume
        self.overlay = {}
        self.names = {}
        self.index(converted, "")

    def index(self, path, key):
        info = path.lstat()
        require(not getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT and
                (stat.S_ISDIR(info.st_mode) or stat.S_ISREG(info.st_mode)), "unsupported overlay entry")
        require(key not in self.overlay, "ambiguous overlay name")
        self.overlay[key] = path
        if stat.S_ISDIR(info.st_mode):
            self.names[key] = {}
            for child in path.iterdir():
                name = safe_name(child.name)
                self.names[key][name.casefold()] = name
                self.index(child, key + "/" + name.casefold())

    def resolve(self, path):
        key = path.rstrip("/").casefold()
        if key in self.overlay:
            return self.overlay[key]
        if key.endswith(".guest.prx"):
            raise OSError(errno.ENOENT, path)
        try:
            return self.volume.lookup(path)
        except FileNotFoundError:
            raise OSError(errno.ENOENT, path) from None
        except NotADirectoryError:
            raise OSError(errno.ENOTDIR, path) from None

    def getattr(self, path, fh=None):
        node = self.resolve(path)
        if isinstance(node, Path):
            directory, size = node.is_dir(), node.stat().st_size
        else:
            directory, size = node.directory, node.size
        return {"st_mode": stat.S_IFDIR | 0o555 if directory else stat.S_IFREG | 0o444,
                "st_nlink": 2 if directory else 1, "st_size": 0 if directory else size,
                "st_uid": os.getuid() if hasattr(os, "getuid") else 0,
                "st_gid": os.getgid() if hasattr(os, "getgid") else 0}

    def readdir(self, path, fh):
        if not stat.S_ISDIR(self.getattr(path)["st_mode"]):
            raise OSError(errno.ENOTDIR, path)
        names = {}
        try:
            node = self.volume.lookup(path)
        except FileNotFoundError:
            pass
        else:
            if node.directory:
                names.update((key, entry.name) for key, entry in self.volume.children(node).items()
                             if not key.endswith(".guest.prx"))
        names.update(self.names.get(path.rstrip("/").casefold(), {}))
        return [".", "..", *names.values()]

    def open(self, path, flags):
        if flags & (os.O_WRONLY | os.O_RDWR | os.O_TRUNC | os.O_CREAT):
            raise OSError(errno.EROFS, path)
        if stat.S_ISDIR(self.getattr(path)["st_mode"]):
            raise OSError(errno.EISDIR, path)
        return 0

    def read(self, path, size, offset, fh):
        node = self.resolve(path)
        if isinstance(node, Path):
            with node.open("rb") as stream:
                stream.seek(offset)
                return stream.read(size)
        return self.volume.read(node, offset, size)


def mount_exfat(volume, output):
    try:
        from mfusepy import FUSE, Operations
    except (ImportError, OSError) as error:
        raise ValueError("mount requires mfusepy and FUSE or WinFsp") from error

    class MountedRoot(AppRoot, Operations):
        use_ns = True

    root = MountedRoot(volume, output / "converted")
    mountpoint = output / "app0"
    if os.name != "nt":
        mountpoint.mkdir(exist_ok=True)
        require(not mountpoint.is_symlink() and not any(mountpoint.iterdir()), "app0 must be an empty directory")
    else:
        require(not os.path.lexists(mountpoint), "WinFsp requires an unused app0 mount point")
    FUSE(root, str(mountpoint.absolute()), foreground=True, ro=True, nothreads=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    for name in ("inspect", "convert", "mount"):
        command = commands.add_parser(name)
        command.add_argument("image", type=Path)
        if name != "mount":
            command.add_argument("--entry", default="eboot.bin", help="ELF path inside the image, relative to its root")
        if name == "inspect":
            command.add_argument("--icon", type=Path, help="save icon0.png to a new file")
        else:
            command.add_argument("output", type=Path)
        if name == "convert":
            command.add_argument("--relinker", required=True, type=Path)
            command.add_argument("--windows", action="store_true")
    args = parser.parse_args()
    try:
        with args.image.open("rb") as stream:
            volume = Volume(stream)
            if args.command == "inspect":
                report = inspect_image(volume, args.entry)
                if args.icon:
                    icon = volume.lookup("icon0.png")
                    require(volume.read(icon, 0, 8) == b"\x89PNG\r\n\x1a\n", "invalid icon0.png")
                    stage(volume, icon, args.icon)
                print(json.dumps(report, indent=2))
            elif args.command == "convert":
                convert(volume, args.output, str(args.relinker.resolve(strict=True)), args.windows, args.entry)
            else:
                mount_exfat(volume, args.output)
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"exfat: {error}\n")


if __name__ == "__main__":
    main()
