import argparse
import bz2
import errno
import gzip
import json
import lzma
import os
import re
import shutil
import stat
import struct
import subprocess
import tarfile
import tempfile
import zipfile
import zlib
from contextlib import contextmanager
from pathlib import Path

from exfat import Volume, require, safe_name, stage


def check_space(output, size):
    free = shutil.disk_usage(output).free
    if size > free:
        raise OSError(errno.ENOSPC, f"Insufficient disk space. Need {size} bytes, have {free}", str(output))


def split_parts(source):
    if not re.fullmatch(r"\.[0-9]{3,}", source.suffix):
        return [source]
    stem = source.stem
    width = len(source.suffix) - 1
    numbered = {}
    for path in source.parent.iterdir():
        if path.stem != stem or not re.fullmatch(r"\.[0-9]{3,}", path.suffix):
            continue
        index = int(path.suffix[1:])
        if path.suffix != f".{index:0{width}d}":
            continue
        require(index > 0 and path.is_file() and not path.is_symlink(), f"Invalid part {path.name}")
        numbered[index] = path
    require(numbered, f"No parts for {source.name}")
    for expected, actual in enumerate(sorted(numbered), 1):
        require(expected == actual, f"Missing part {stem}.{expected:0{width}d}")
    return [numbered[i] for i in sorted(numbered)]


@contextmanager
def joined_source(source, output):
    parts = split_parts(source)
    if len(parts) == 1:
        yield source
        return
    size = sum(path.stat().st_size for path in parts)
    check_space(output, size)
    with tempfile.TemporaryDirectory(dir=output.parent) as folder:
        joined = Path(folder) / safe_name(source.stem)
        with joined.open("xb") as dst:
            for part in parts:
                with part.open("rb") as src:
                    shutil.copyfileobj(src, dst, 1 << 20)
            require(dst.tell() == size, "Split input changed while reading")
        yield joined


def detect_format(header):
    if header.startswith((b"\x7fCNT", b"\x7fFIH")):
        return "pkg"
    if header[3:11] == b"EXFAT   ":
        return "exfat"
    if header.startswith((b"PK\x03\x04", b"PK\x05\x06")):
        return "zip"
    if header[257:262] == b"ustar":
        return "tar"
    for magic, kind in ((b"\x1f\x8b\x08", "gzip"), (b"BZh", "bzip2"), (b"\xfd7zXZ\0", "xz"),
                        (b"7z\xbc\xaf\x27\x1c", "7z"), (b"Rar!\x1a\x07\x01\0", "rar5"),
                        (b"Rar!\x1a\x07\0", "rar"), (b"\x28\xb5\x2f\xfd", "zstd")):
        if header.startswith(magic):
            return kind
    if header[3:11] == b"NTFS    ":
        return "ntfs"
    if header[82:90] == b"FAT32   " or header[54:62] in (b"FAT12   ", b"FAT16   "):
        return "fat"
    if header[32769:32774] == b"BEA01":
        return "udf"
    if header[32769:32774] == b"CD001":
        return "iso"
    return None


def first_part(source):
    if re.fullmatch(r"\.[0-9]{3,}", source.suffix):
        first = source.with_suffix("." + "1".zfill(len(source.suffix) - 1))
        require(long_path(first).is_file(), f"Missing part {first.name}")
        return first
    match = re.fullmatch(r"(.+\.part)([0-9]+)(\.rar)", source.name, re.I)
    if not match:
        return source
    prefix, number, suffix = match.groups()
    first = source.with_name(prefix + "1".zfill(len(number)) + suffix)
    if not long_path(first).is_file():
        first = source.with_name(prefix + "1" + suffix)
    require(long_path(first).is_file(), f"Missing first RAR volume for {source.name}")
    return first


def find_7zip():
    if os.name == "nt":
        for key in ("ProgramW6432", "ProgramFiles", "ProgramFiles(x86)"):
            if os.environ.get(key):
                path = Path(os.environ[key]) / "7-Zip/7z.exe"
                if path.is_file():
                    return str(path)
    else:
        path = shutil.which("7zz") or shutil.which("7z")
        if path:
            return path
    raise RuntimeError("Install 7-Zip to read this archive or disk image")


@contextmanager
def run_7zip(source, kind, *args):
    command = [find_7zip(), *args, "-t" + kind, "-sccUTF-8", "-spd", "--", str(source)]
    with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE) as process:
        try:
            yield process.stdout
        finally:
            process.stdout.close()
        if process.wait():
            raise ValueError(f"7-Zip could not read {source.name}. Check all parts and archive integrity.")


def external_entries(listing):
    for block in listing.replace("\r\n", "\n").strip("\n").split("\n\n"):
        if not block:
            continue
        fields = {}
        for line in block.split("\n"):
            key, sep, value = line.partition(" = ")
            require(sep and key not in fields, "Invalid 7-Zip listing")
            fields[key] = value
        name = fields.get("Path")
        require(name and not name.startswith("@"), "Invalid 7-Zip member name")
        for field in ("Encrypted", "Alternate Stream", "Split Before", "Split After", "Symbolic Link",
                      "Hard Link", "Copy Link", "Reparse Point"):
            require(fields.get(field, "") in ("", "-"), f"Unsupported {field} in {name!r}")
        attrs = fields.get("Attributes", "")
        require(not any(mode.startswith("l") for mode in attrs.split()), f"Link in {name!r}")
        directory = fields.get("Folder") == "+" or attrs.startswith("D")
        size = fields.get("Size", "")
        require(directory or size.isdecimal(), f"Missing size for {name!r}")
        yield name, directory, 0 if directory else int(size), fields.get("CRC", "")


def extract_external(source, kind, output, roots, candidates):
    if kind == "zstd":
        path = output / safe_name(source.stem)
        with run_7zip(source, kind, "x", "-so") as src:
            copy_member(src, path, None, roots, candidates)
        return
    with run_7zip(source, kind, "l", "-ba", "-slt") as stream:
        listing = stream.read().decode("utf-8")
    entries = {}, set()
    files = []
    for name, directory, size, crc in external_entries(listing):
        path = member(output, name.replace("\\", "/"), directory, entries)
        if not directory:
            files.append((name, path, size, crc))
    check_space(output, sum(size for _, _, size, _ in files))
    if files and all(crc or not size for _, _, size, crc in files):
        with run_7zip(source, kind, "x", "-so") as src:
            for _, path, size, crc in files:
                copy_member(src, path, size, roots, candidates, crc)
            require(not src.read(1), "Unexpected data after last archive member")
        return
    for name, path, size, crc in files:
        with run_7zip(source, kind, "x", "-so", "-i!" + name) as src:
            copy_member(src, path, size, roots, candidates, crc)
            require(not src.read(1), f"Unexpected data after {name!r}")


def member(output, name, directory, entries):
    parts = [safe_name(part) for part in name.removesuffix("/").split("/")]
    path = output
    directories, members = entries
    parent = 0
    for index, part in enumerate(parts):
        path = path / part
        key = (parent, part.casefold())
        last = index == len(parts) - 1
        if last:
            require(key not in members, f"duplicate entry {name!r}")
            members.add(key)
        if last and not directory:
            require(key not in directories, f"file conflicts with directory {name!r}")
        elif key in directories:
            spelling, parent = directories[key]
            require(spelling == part, f"ambiguous directory {name!r}")
        else:
            require(last or key not in members, f"directory conflicts with file {name!r}")
            path.mkdir()
            parent = len(directories) + 1
            directories[key] = (part, parent)
    return path


def copy_member(src, path, size, roots, candidates, crc=""):
    with path.open("xb") as dst:
        header = src.read(32774 if size is None else min(size, 32774))
        chunk = header
        checksum = 0
        while chunk:
            require(size is None or dst.tell() + len(chunk) <= size, f"Excess data in {path.name!r}")
            dst.write(chunk)
            if crc:
                checksum = zlib.crc32(chunk, checksum)
            chunk = src.read(1 << 20 if size is None else min(size - dst.tell(), 1 << 20))
        require(size is None or dst.tell() == size, f"Wrong size for {path.name!r}")
        require(not crc or checksum == int(crc, 16), f"CRC mismatch in {path.name!r}")
    if path.name.casefold() == "eboot.bin":
        roots.add(path.parent)
    elif re.fullmatch(r"\.[0-9]{3,}", path.suffix):
        candidates.append(path)
    elif detect_format(header) or path.suffix.lower() in (".zip", ".exfat", ".iso", ".img", ".7z", ".rar", ".zst", ".pkg"):
        candidates.append(path)


def extract_zip(archive, output, roots, candidates):
    check_space(output, sum(item.file_size for item in archive.infolist()))
    entries = {}, set()
    for item in archive.infolist():
        name = item.orig_filename
        require(name == item.filename and "\\" not in name, f"unsafe ZIP path {name!r}")
        require(not item.flag_bits & 1, f"encrypted ZIP entry {name!r}")
        directory = item.is_dir()
        kind = stat.S_IFMT(item.external_attr >> 16)
        require(kind in (0, stat.S_IFDIR if directory else stat.S_IFREG), f"unsupported ZIP entry {name!r}")
        path = member(output, name, directory, entries)
        if not directory:
            with archive.open(item) as src:
                copy_member(src, path, item.file_size, roots, candidates)


def extract_stream(source, kind, output, roots, candidates):
    opener = {"gzip": gzip.open, "bzip2": bz2.open, "xz": lzma.open}[kind]
    with opener(source, "rb") as data:
        if detect_format(data.peek(512)) == "tar" or source.name.lower().endswith(
                (".tar.gz", ".tar.bz2", ".tar.xz", ".tgz", ".tbz2", ".txz")):
            extract_tar(data, output, roots, candidates)
            while data.read(1 << 20):
                pass
        else:
            copy_member(data, output / safe_name(source.stem), None, roots, candidates)


def extract_tar(stream, output, roots, candidates):
    entries = {}, set()
    with tarfile.open(fileobj=stream, mode="r|") as archive:
        for item in archive:
            require(item.isdir() or item.isfile(), f"Unsupported TAR entry {item.name!r}")
            name = item.name.removeprefix("./")
            if item.isdir() and name in ("", ".") and item.name in (".", "./"):
                continue
            path = member(output, name, item.isdir(), entries)
            if item.isfile():
                require(item.size >= 0, f"Invalid size for {name!r}")
                check_space(output, item.size)
                with archive.extractfile(item) as src:
                    copy_member(src, path, item.size, roots, candidates)


def extract_volume(volume, output, roots, candidates):
    pending = [(volume.root, output)]
    seen = {volume.root.first}
    while pending:
        parent, folder = pending.pop()
        entries = volume.children(parent).values()
        check_space(folder, sum(entry.size for entry in entries if not entry.directory))
        for entry in entries:
            path = folder / entry.name
            if entry.directory:
                require(entry.first not in seen, "repeated exFAT directory cluster")
                seen.add(entry.first)
                path.mkdir()
                pending.append((entry, path))
            else:
                stage(volume, entry, path)
                if entry.name.casefold() == "eboot.bin":
                    roots.add(folder)
                elif re.fullmatch(r"\.[0-9]{3,}", path.suffix) or path.suffix.lower() in (
                        ".zip", ".exfat", ".img", ".bin", ".tar", ".tgz", ".iso", ".7z", ".rar", ".zst",
                        ".pkg", ".gz", ".bz2", ".xz", ".tbz2", ".txz"):
                    candidates.append(path)


def long_path(path):
    if os.name != "nt":
        return path
    absolute = os.path.abspath(path)
    if not absolute.startswith("\\\\?\\"):
        absolute = "UNC\\" + absolute[2:] if absolute.startswith("\\\\") else absolute
        absolute = "\\\\?\\" + absolute
    return Path(absolute)


def create_output(source):
    index = 1
    while True:
        suffix = "" if index == 1 else f"-{index}"
        output = source.with_name(f"{source.stem}-extracted{suffix}")
        try:
            long_path(output).mkdir(mode=0o700)
            return output
        except FileExistsError:
            index += 1


def read_parameters(path):
    if path.stat().st_size > 4 << 20:
        return None
    try:
        data = json.loads(path.read_bytes().decode("utf-8-sig").rstrip("\0"))
    except (ValueError, RecursionError):
        return None
    return data if isinstance(data, dict) else None


def describe_game(root, report):
    files = {path.name.casefold(): path for path in root.iterdir()}
    with files["eboot.bin"].open("rb") as stream:
        elf = stream.read(4) == b"\x7fELF"
    report("Entry: ELF signature" if elf else "Entry: not a plain ELF. Conversion unavailable.")
    modules = [key for key in ("sce_module", "sce_modules", "prx") if key in files and files[key].is_dir()]
    report("Module folders: " + (", ".join(modules) or "none found"))
    folder = files.get("sce_sys")
    if folder and folder.is_dir():
        for path in folder.iterdir():
            if path.name.casefold() == "param.json" and path.is_file():
                data = read_parameters(path)
                if data is None:
                    report("Could not read param.json")
                else:
                    for key in ("titleId", "contentId", "contentVersion"):
                        if isinstance(data.get(key), str):
                            report(f"{key}: {data[key]!r}")


def extract_package(stream, output, candidates, report):
    length = stream.seek(0, os.SEEK_END)
    stream.seek(0)
    outer = stream.read(0x100)
    base = 0
    if outer[:4] == b"\x7fFIH":
        require(len(outer) == 0x100, "Truncated FIH header")
        base, = struct.unpack_from("<Q", outer, 0x58)
        image, size = struct.unpack_from("<QQ", outer, 0x10)
        if size:
            require(0 < image <= length and size <= length - image, "Image outside package")
            stream.seek(image)
            if size >= 512 and stream.read(11)[3:] == b"EXFAT   ":
                check_space(output, size)
                stream.seek(image)
                copy_member(stream, output / "volume.exfat", size, set(), candidates)
    require(base <= length - 0x5a0, "CNT header outside package")
    stream.seek(base)
    header = stream.read(0x5a0)
    require(header[:4] == b"\x7fCNT", "Missing CNT header")
    count, table = struct.unpack_from(">I4xI", header, 0x10)
    kind, flags = struct.unpack_from(">II", header, 0x74)
    if kind in (0x21, 0x22):
        label = "DLC"
    elif kind == 0x20 and flags & 0x40100000:
        label = "Update"
    elif kind == 0x20 and flags & 0x20000:
        label = "Base game"
    else:
        label = "Unclassified package"
    require(not count or (table >= len(header) and count <= (length - base - table) // 32),
            "Entry table outside package")
    names = {0x2000: ("param.json", b"{"), 0x1200: ("icon0.png", b"\x89PNG\r\n\x1a\n")}
    metadata = output / "sce_sys"
    stream.seek(base + table)
    for _ in range(count):
        record = stream.read(32)
        require(len(record) == 32, "Truncated package entry")
        entry, offset, size = struct.unpack_from(">I12xII", record)
        if entry not in names or not size:
            continue
        require(offset >= table + count * 32 and size <= length - base - offset, "Metadata outside package")
        name, signature = names[entry]
        position = stream.tell()
        stream.seek(base + offset)
        prefix = stream.read(min(512, size)).removeprefix(b"\xef\xbb\xbf").lstrip()
        if prefix.startswith(signature):
            check_space(output, size)
            metadata.mkdir(exist_ok=True)
            stream.seek(base + offset)
            path = metadata / name
            copy_member(stream, path, size, set(), [])
            if entry == 0x2000:
                require(read_parameters(path) is not None, "Invalid package param.json")
        stream.seek(position)
    require(metadata.exists() or candidates, "No readable metadata or raw exFAT image in PKG")
    if report:
        mode = "raw exFAT image" if candidates else "metadata only"
        report(f"{label} PKG: {mode}")


def unpack_layer(source, output, roots, report):
    candidates = []
    with joined_source(source, output) as joined, joined.open("rb") as stream:
        kind = detect_format(stream.read(32774))
        stream.seek(0)
        if kind == "pkg":
            extract_package(stream, output, candidates, report)
        elif kind == "exfat":
            extract_volume(Volume(stream), output, roots, candidates)
        elif kind in ("gzip", "bzip2", "xz"):
            extract_stream(joined, kind, output, roots, candidates)
        elif kind == "tar":
            extract_tar(stream, output, roots, candidates)
        elif kind == "zip" or (not kind and zipfile.is_zipfile(stream)):
            with zipfile.ZipFile(stream) as archive:
                extract_zip(archive, output, roots, candidates)
        elif kind:
            extract_external(joined, kind, output, roots, candidates)
        else:
            raise ValueError(f"Unrecognized game archive or image in {source}")
    return candidates


def extract_game(source, output=None, *, nested=True, report=None):
    require(long_path(source).is_file(), f"Input file not found: {source}")
    source = first_part(source)
    if output is None:
        output = create_output(source)
    else:
        long_path(output).mkdir(mode=0o700)
    target = long_path(output)
    try:
        roots = set()
        pending = [(long_path(source), target)]
        while pending:
            current, folder = pending.pop()
            if report:
                report(f"Extracting {current.name}")
            candidates = unpack_layer(current, folder, roots, report)
            if nested:
                scheduled = set()
                for path in candidates:
                    if any(parent in roots for parent in path.parents):
                        continue
                    path = first_part(path)
                    if path in scheduled:
                        continue
                    scheduled.add(path)
                    if path.suffix.lower() in (".img", ".bin"):
                        with path.open("rb") as stream:
                            if not detect_format(stream.read(32774)) and not zipfile.is_zipfile(stream):
                                continue
                    pending.append((path, create_output(path)))
        if report:
            for root in sorted(roots):
                report(f"Game folder: {output / root.relative_to(target)}")
                describe_game(root, report)
            if not roots:
                report("No eboot.bin found. The extracted files may be a partial dump.")
        return output
    except BaseException:
        shutil.rmtree(target)
        raise


def main():
    parser = argparse.ArgumentParser(description="Extract a trusted game dump, archive, split set or disk image without mounting it.")
    parser.add_argument("source", type=Path, help="Image or archive file")
    parser.add_argument("output", type=Path, nargs="?", help="New folder (default: beside the input)")
    parser.add_argument("--single-layer", action="store_true", help="Keep nested archives unopened")
    args = parser.parse_args()
    try:
        output = extract_game(args.source, args.output, nested=not args.single_layer, report=print)
    except (OSError, ValueError, RuntimeError, EOFError, lzma.LZMAError, tarfile.TarError, zipfile.BadZipFile, zlib.error) as error:
        parser.exit(1, f"extract_game: {error}\n")
    print(f"Extracted to {output}")


if __name__ == "__main__":
    main()
