import argparse
import os
import shutil
import stat
import zipfile
import zlib
from pathlib import Path

from exfat import Volume, require, safe_name, stage


def extract_volume(volume, output):
    pending = [(volume.root, output)]
    seen = {volume.root.first}
    while pending:
        parent, folder = pending.pop()
        for entry in volume.children(parent).values():
            path = folder / entry.name
            if entry.directory:
                require(entry.first not in seen, "repeated exFAT directory cluster")
                seen.add(entry.first)
                path.mkdir()
                pending.append((entry, path))
            else:
                stage(volume, entry, path)


def extract_zip(archive, output):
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


def extract_game(source, output):
    with source.open("rb") as stream:
        header = stream.read(11)
        stream.seek(0)
        if os.name == "nt":
            absolute = os.path.abspath(output)
            if not absolute.startswith("\\\\?\\"):
                absolute = "UNC\\" + absolute[2:] if absolute.startswith("\\\\") else absolute
                output = Path("\\\\?\\" + absolute)
        output.mkdir(mode=0o700)
        try:
            if header[3:] == b"EXFAT   ":
                extract_volume(Volume(stream), output)
            elif zipfile.is_zipfile(stream):
                with zipfile.ZipFile(stream) as archive:
                    extract_zip(archive, output)
            else:
                raise ValueError("expected a raw exFAT volume or ZIP archive")
        except BaseException:
            shutil.rmtree(output)
            raise


def main():
    parser = argparse.ArgumentParser(description="Extract a trusted raw exFAT or ZIP game dump without mounting it.")
    parser.add_argument("source", type=Path, help="Image or archive file")
    parser.add_argument("output", type=Path, help="New folder under an existing directory")
    args = parser.parse_args()
    try:
        extract_game(args.source, args.output)
    except (OSError, ValueError, RuntimeError, EOFError, zipfile.BadZipFile, zlib.error) as error:
        parser.exit(1, f"extract_game: {error}\n")
    print(f"Extracted to {args.output}")


if __name__ == "__main__":
    main()
