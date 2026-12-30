#!/usr/bin/env python3
"""Compare frames dumped by two runs of a title, and count isolated black dots.

Reads uncompressed 24-bit or 32-bit BMP files (what APS5_DUMP_FRAMES writes) and
8-bit RGB or RGBA non-interlaced PNG files (what the screenshot key and
APS5_SCREENSHOT_TRIGGER write). Uses the standard library only.

  python tools/frame_diff.py compare DIR_A DIR_B [--out DIFF_DIR] [--threshold 24]
  python tools/frame_diff.py dots DIR_OR_FILE [--out MARK_DIR]

compare pairs files with the same name in both folders and prints, per pair, the
share of pixels whose largest channel difference is above the threshold, the
largest difference and the bounding box of the changed pixels. With --out it
writes diff_<name>.bmp: changed pixels in red over a darkened copy of frame A.

dots counts pixels that are near black while every one of their 8 neighbours is
clearly brighter: the single black pixels that show up as black dots. With --out
it writes dots_<name>.bmp with each dot marked in magenta.

Both commands print one JSON line per file with --json.

Exit codes: 0 when every frame was compared (or read), 1 when a frame could not be
compared or read (different size, unsupported or broken file), 2 when there was
nothing to compare, and with compare --strict 3 when a frame differs or is in
only one folder.
"""
import argparse
import json
import os
import struct
import sys
import zlib


class Image:
    def __init__(self, width, height, pixels):
        self.width = width
        self.height = height
        self.pixels = pixels  # bytearray, RGB, top row first

    def at(self, x, y):
        i = (y * self.width + x) * 3
        return self.pixels[i], self.pixels[i + 1], self.pixels[i + 2]


def read_bmp(data):
    if data[:2] != b'BM' or len(data) < 54:
        raise ValueError('not a BMP file')
    offset = struct.unpack_from('<I', data, 10)[0]
    header = struct.unpack_from('<I', data, 14)[0]
    if header < 40:
        raise ValueError('unsupported BMP header')
    width, height, planes, bits, compression = struct.unpack_from('<iiHHI', data, 18)
    if compression not in (0, 3) or bits not in (24, 32) or width <= 0 or height == 0:
        raise ValueError(f'unsupported BMP ({bits} bits, compression {compression})')
    top_down = height < 0
    height = abs(height)
    step = bits // 8
    stride = (width * step + 3) & ~3
    if offset + stride * height > len(data):
        raise ValueError('truncated BMP')
    pixels = bytearray(width * height * 3)
    for row in range(height):
        source_row = row if top_down else height - 1 - row
        start = offset + source_row * stride
        line = data[start:start + width * step]
        out = row * width * 3
        for x in range(width):
            b, g, r = line[x * step], line[x * step + 1], line[x * step + 2]
            pixels[out] = r
            pixels[out + 1] = g
            pixels[out + 2] = b
            out += 3
    return Image(width, height, pixels)


def _paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def read_png(data):
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('not a PNG file')
    pos = 8
    width = height = None
    color = depth = interlace = None
    compressed = bytearray()
    while pos + 8 <= len(data):
        length, kind = struct.unpack_from('>I4s', data, pos)
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b'IHDR':
            width, height, depth, color, _, _, interlace = struct.unpack('>IIBBBBB', body)
        elif kind == b'IDAT':
            compressed += body
        elif kind == b'IEND':
            break
    if width is None or depth != 8 or color not in (2, 6) or interlace != 0:
        raise ValueError('unsupported PNG (8-bit RGB or RGBA, not interlaced, only)')
    channels = 3 if color == 2 else 4
    raw = zlib.decompress(bytes(compressed))
    stride = width * channels
    previous = bytearray(stride)
    pixels = bytearray(width * height * 3)
    pos = 0
    for row in range(height):
        kind = raw[pos]
        line = bytearray(raw[pos + 1:pos + 1 + stride])
        pos += 1 + stride
        for i in range(stride):
            left = line[i - channels] if i >= channels else 0
            up = previous[i]
            corner = previous[i - channels] if i >= channels else 0
            if kind == 1:
                line[i] = (line[i] + left) & 0xFF
            elif kind == 2:
                line[i] = (line[i] + up) & 0xFF
            elif kind == 3:
                line[i] = (line[i] + ((left + up) >> 1)) & 0xFF
            elif kind == 4:
                line[i] = (line[i] + _paeth(left, up, corner)) & 0xFF
            elif kind != 0:
                raise ValueError(f'bad PNG filter {kind}')
        out = row * width * 3
        for x in range(width):
            pixels[out:out + 3] = line[x * channels:x * channels + 3]
            out += 3
        previous = line
    return Image(width, height, pixels)


def read_image(path):
    with open(path, 'rb') as handle:
        data = handle.read()
    if data[:2] == b'BM':
        return read_bmp(data)
    return read_png(data)


def write_bmp(path, image):
    stride = (image.width * 3 + 3) & ~3
    size = 54 + stride * image.height
    out = bytearray(struct.pack('<2sIHHI', b'BM', size, 0, 0, 54))
    out += struct.pack('<IiiHHIIiiII', 40, image.width, -image.height, 1, 24, 0, stride * image.height, 2835, 2835, 0, 0)
    pad = bytes(stride - image.width * 3)
    for row in range(image.height):
        start = row * image.width * 3
        line = image.pixels[start:start + image.width * 3]
        bgr = bytearray(len(line))
        bgr[0::3] = line[2::3]
        bgr[1::3] = line[1::3]
        bgr[2::3] = line[0::3]
        out += bgr + pad
    with open(path, 'wb') as handle:
        handle.write(out)


def compare(a, b, threshold):
    if (a.width, a.height) != (b.width, b.height):
        return {'error': f'size differs: {a.width}x{a.height} vs {b.width}x{b.height}'}, None
    changed = 0
    largest = 0
    box = [a.width, a.height, -1, -1]
    marked = bytearray(len(a.pixels))
    for y in range(a.height):
        for x in range(a.width):
            i = (y * a.width + x) * 3
            d = max(abs(a.pixels[i] - b.pixels[i]), abs(a.pixels[i + 1] - b.pixels[i + 1]), abs(a.pixels[i + 2] - b.pixels[i + 2]))
            largest = max(largest, d)
            if d > threshold:
                changed += 1
                box[0] = min(box[0], x)
                box[1] = min(box[1], y)
                box[2] = max(box[2], x)
                box[3] = max(box[3], y)
                marked[i] = 255
            else:
                marked[i] = a.pixels[i] // 3
                marked[i + 1] = a.pixels[i + 1] // 3
                marked[i + 2] = a.pixels[i + 2] // 3
    total = a.width * a.height
    result = {
        'changed_pixels': changed,
        'changed_percent': round(100.0 * changed / total, 4) if total else 0.0,
        'largest_difference': largest,
        'changed_box': box if changed else None,
    }
    return result, Image(a.width, a.height, marked)


def black_dots(image, dark, margin):
    dots = []
    w, h = image.width, image.height
    p = image.pixels
    for y in range(1, h - 1):
        for x in range(1, w - 1):
            i = (y * w + x) * 3
            if max(p[i], p[i + 1], p[i + 2]) > dark:
                continue
            isolated = True
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    if dx == 0 and dy == 0:
                        continue
                    j = ((y + dy) * w + (x + dx)) * 3
                    if max(p[j], p[j + 1], p[j + 2]) < dark + margin:
                        isolated = False
                        break
                if not isolated:
                    break
            if isolated:
                dots.append((x, y))
    return dots


def image_files(folder):
    return sorted(name for name in os.listdir(folder) if name.lower().endswith(('.bmp', '.png')))


def main(argv=None):
    parser = argparse.ArgumentParser(description='Compare dumped frames of two runs, or count isolated black dots.')
    sub = parser.add_subparsers(dest='command', required=True)
    c = sub.add_parser('compare')
    c.add_argument('a')
    c.add_argument('b')
    c.add_argument('--threshold', type=int, default=24, help='largest channel difference that still counts as equal (0-255, default 24)')
    c.add_argument('--out', help='folder for diff_<name>.bmp images')
    c.add_argument('--json', action='store_true')
    c.add_argument('--strict', action='store_true', help='also fail when a frame is in only one folder or any frame differs')
    d = sub.add_parser('dots')
    d.add_argument('path')
    d.add_argument('--dark', type=int, default=16, help='brightest channel value that counts as black (default 16)')
    d.add_argument('--margin', type=int, default=48, help='how much brighter every neighbour must be (default 48)')
    d.add_argument('--out', help='folder for dots_<name>.bmp images')
    d.add_argument('--json', action='store_true')
    args = parser.parse_args(argv)

    if args.command == 'compare':
        if not 0 <= args.threshold <= 255:
            parser.error('--threshold must be 0 to 255')
        names_a = set(image_files(args.a))
        names_b = set(image_files(args.b))
        common = sorted(names_a & names_b)
        if not common:
            print('error: no frame has the same name in both folders', file=sys.stderr)
            return 2
        if args.out:
            os.makedirs(args.out, exist_ok=True)
        failed = 0
        differed = 0
        for name in common:
            try:
                result, marked = compare(read_image(os.path.join(args.a, name)), read_image(os.path.join(args.b, name)), args.threshold)
            except (OSError, ValueError, zlib.error) as error:
                result, marked = {'error': str(error)}, None
            result = {'frame': name, **result}
            if 'error' in result:
                failed += 1
            elif result['changed_pixels']:
                differed += 1
            if marked is not None and args.out:
                write_bmp(os.path.join(args.out, 'diff_' + os.path.splitext(name)[0] + '.bmp'), marked)
            if args.json:
                print(json.dumps(result))
            elif 'error' in result:
                print(f"{name}: {result['error']}")
            else:
                print(f"{name}: {result['changed_pixels']} pixels ({result['changed_percent']}%) changed, largest difference {result['largest_difference']}, box {result['changed_box']}")
        only = sorted(names_a ^ names_b)
        if only:
            print(f'note: {len(only)} frames are in only one folder: {", ".join(only[:10])}', file=sys.stderr)
        if failed:
            print(f'error: {failed} of {len(common)} frames could not be compared', file=sys.stderr)
            return 1
        if args.strict and (only or differed):
            print(f'error: {differed} frames differ, {len(only)} frames are in only one folder', file=sys.stderr)
            return 3
        return 0

    if not 0 <= args.dark <= 255 or not 0 <= args.margin <= 255:
        parser.error('--dark and --margin must be 0 to 255')
    paths = [args.path] if os.path.isfile(args.path) else [os.path.join(args.path, n) for n in image_files(args.path)]
    if not paths:
        print('error: no BMP or PNG files', file=sys.stderr)
        return 2
    if args.out:
        os.makedirs(args.out, exist_ok=True)
    unreadable = 0
    for path in paths:
        name = os.path.basename(path)
        try:
            image = read_image(path)
        except (OSError, ValueError, zlib.error) as error:
            print(json.dumps({'frame': name, 'error': str(error)}) if args.json else f'{name}: {error}')
            unreadable += 1
            continue
        dots = black_dots(image, args.dark, args.margin)
        if args.out:
            marked = Image(image.width, image.height, bytearray(image.pixels))
            for x, y in dots:
                i = (y * image.width + x) * 3
                marked.pixels[i:i + 3] = b'\xff\x00\xff'
            write_bmp(os.path.join(args.out, 'dots_' + os.path.splitext(name)[0] + '.bmp'), marked)
        if args.json:
            print(json.dumps({'frame': name, 'black_dots': len(dots), 'first': dots[:10]}))
        else:
            print(f'{name}: {len(dots)} isolated black dots' + (f', first at {dots[:5]}' if dots else ''))
    if unreadable:
        print(f'error: {unreadable} of {len(paths)} files could not be read', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
