import argparse
import errno
import os
import shutil
import stat
import zipfile
import zlib
from pathlib import Path

from exfat import Volume, require, safe_name, stage


def check_space(output, size):
    free = shutil.disk_usage(output).free
    if size > free:
        raise OSError(errno.ENOSPC, f"Insufficient disk space. Need {size} bytes, have {free}", str(output))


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
                elif path.suffix.lower() in (".zip", ".exfat", ".img"):
                    candidates.append(path)


def extract_zip(archive, output, roots, candidates):
    check_space(output, sum(item.file_size for item in archive.infolist()))
    directories = {}
    members = set()
    for item in archive.infolist():
        name = item.orig_filename
        require(name == item.filename and "\\" not in name, f"unsafe ZIP path {name!r}")
        require(not item.flag_bits & 1, f"encrypted ZIP entry {name!r}")
        directory = item.is_dir()
        kind = stat.S_IFMT(item.external_attr >> 16)
        require(kind in (0, stat.S_IFDIR if directory else stat.S_IFREG), f"unsupported ZIP entry {name!r}")
        parts = [safe_name(part) for part in name.removesuffix("/").split("/")]
        path = output
        parent = 0
        for index, part in enumerate(parts):
            path = path / part
            key = (parent, part.casefold())
            last = index == len(parts) - 1
            if last:
                require(key not in members, f"duplicate ZIP entry {name!r}")
                members.add(key)
            if last and not directory:
                require(key not in directories, f"ZIP file conflicts with directory {name!r}")
                with archive.open(item) as src, path.open("xb") as dst:
                    header = src.read(11)
                    dst.write(header)
                    if part.casefold() == "eboot.bin":
                        roots.add(path.parent)
                    elif header[3:] == b"EXFAT   " or header.startswith((b"PK\x03\x04", b"PK\x05\x06")) or path.suffix.lower() in (".zip", ".exfat"):
                        candidates.append(path)
                    shutil.copyfileobj(src, dst, 1 << 20)
                    require(dst.tell() == item.file_size, f"short ZIP entry {name!r}")
            elif key in directories:
                spelling, parent = directories[key]
                require(spelling == part, f"ambiguous ZIP directory {name!r}")
            else:
                require(last or key not in members, f"ZIP directory conflicts with file {name!r}")
                path.mkdir()
                parent = len(directories) + 1
                directories[key] = (part, parent)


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
    with source.open("rb") as stream:
        header = stream.read(11)
        stream.seek(0)
        if header[3:] == b"EXFAT   ":
            extract_volume(Volume(stream), output, roots, candidates)
        elif zipfile.is_zipfile(stream):
            with zipfile.ZipFile(stream) as archive:
                extract_zip(archive, output, roots, candidates)
        else:
            raise ValueError(f"expected a raw exFAT volume or ZIP archive in {source}")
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
    except (OSError, ValueError, RuntimeError, EOFError, zipfile.BadZipFile, zlib.error) as error:
        parser.exit(1, f"extract_game: {error}\n")
    print(f"Extracted to {output}")


if __name__ == "__main__":
    main()
