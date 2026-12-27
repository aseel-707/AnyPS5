import argparse
import errno
import os
import re
import shutil
import stat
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
    if header[3:11] == b"EXFAT   ":
        return "exfat"
    if header.startswith((b"PK\x03\x04", b"PK\x05\x06")):
        return "zip"
    if header[257:262] == b"ustar" or header.startswith((b"\x1f\x8b", b"BZh", b"\xfd7zXZ\0")):
        return "tar"
    return None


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


def copy_member(src, path, size, roots, candidates):
    with path.open("xb") as dst:
        header = src.read(512)
        dst.write(header)
        shutil.copyfileobj(src, dst, 1 << 20)
        require(dst.tell() == size, f"Wrong size for {path.name!r}")
    if path.name.casefold() == "eboot.bin":
        roots.add(path.parent)
    elif detect_format(header) or path.suffix.lower() in (".zip", ".exfat", ".001"):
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


def extract_tar(stream, output, roots, candidates):
    entries = {}, set()
    with tarfile.open(fileobj=stream, mode="r|*") as archive:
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
                elif path.suffix.lower() in (".zip", ".exfat", ".img", ".tar", ".tgz", ".001"):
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


def unpack_layer(source, output, roots):
    candidates = []
    with joined_source(source, output) as joined, joined.open("rb") as stream:
        kind = detect_format(stream.read(512))
        stream.seek(0)
        if kind == "exfat":
            extract_volume(Volume(stream), output, roots, candidates)
        elif kind == "tar":
            extract_tar(stream, output, roots, candidates)
        elif kind == "zip" or zipfile.is_zipfile(stream):
            with zipfile.ZipFile(stream) as archive:
                extract_zip(archive, output, roots, candidates)
        else:
            raise ValueError(f"Unrecognized game archive or image in {source}")
    return candidates


def extract_game(source, output=None, *, nested=True, report=None):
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
            candidates = unpack_layer(current, folder, roots)
            if nested:
                for path in candidates:
                    if any(parent in roots for parent in path.parents):
                        continue
                    if path.suffix.lower() == ".img":
                        with path.open("rb") as stream:
                            if stream.read(11)[3:] != b"EXFAT   " and not zipfile.is_zipfile(stream):
                                continue
                    pending.append((path, create_output(path)))
        if report:
            for root in sorted(roots):
                report(f"Game folder: {output / root.relative_to(target)}")
            if not roots:
                report("No eboot.bin found. The extracted files may be a partial dump.")
        return output
    except BaseException:
        shutil.rmtree(target)
        raise


def main():
    parser = argparse.ArgumentParser(description="Extract a trusted raw exFAT or ZIP game dump without mounting it.")
    parser.add_argument("source", type=Path, help="Image or archive file")
    parser.add_argument("output", type=Path, nargs="?", help="New folder (default: beside the input)")
    parser.add_argument("--single-layer", action="store_true", help="Keep nested archives unopened")
    args = parser.parse_args()
    try:
        output = extract_game(args.source, args.output, nested=not args.single_layer, report=print)
    except (OSError, ValueError, RuntimeError, EOFError, tarfile.TarError, zipfile.BadZipFile, zlib.error) as error:
        parser.exit(1, f"extract_game: {error}\n")
    print(f"Extracted to {output}")


if __name__ == "__main__":
    main()
