import contextlib
import io
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import frame_diff


def bottom_up_bmp(width, height, rgb, bits=32):
    step = bits // 8
    stride = (width * step + 3) & ~3
    body = bytearray()
    for row in range(height - 1, -1, -1):
        line = bytearray()
        for x in range(width):
            r, g, b = rgb[row * width + x]
            line += bytes((b, g, r)) + (b'\xff' if step == 4 else b'')
        body += line + bytes(stride - len(line))
    header = struct.pack('<2sIHHI', b'BM', 54 + len(body), 0, 0, 54)
    header += struct.pack('<IiiHHIIiiII', 40, width, height, 1, bits, 0, len(body), 0, 0, 0, 0)
    return header + bytes(body)


def png(width, height, rgb):
    raw = bytearray()
    previous = bytes(width * 3)
    for row in range(height):
        line = bytes(c for x in range(width) for c in rgb[row * width + x])
        # filter 2 (up) on odd rows, filter 0 elsewhere, to exercise unfiltering
        if row % 2:
            raw += b'\x02' + bytes((line[i] - previous[i]) & 0xFF for i in range(len(line)))
        else:
            raw += b'\x00' + line
        previous = line

    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xFFFFFFFF)

    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(bytes(raw))) + chunk(b'IEND', b'')


def run(argv):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        code = frame_diff.main(argv)
    return code, [json.loads(line) for line in out.getvalue().splitlines()]


class FrameDiffTests(unittest.TestCase):
    def test_bmp_and_png_decode_to_the_same_pixels(self):
        rgb = [(x * 40, y * 50, 7) for y in range(4) for x in range(5)]
        a = frame_diff.read_bmp(bottom_up_bmp(5, 4, rgb, 24))
        b = frame_diff.read_bmp(bottom_up_bmp(5, 4, rgb, 32))
        c = frame_diff.read_png(png(5, 4, rgb))
        self.assertEqual(a.pixels, b.pixels)
        self.assertEqual(a.pixels, c.pixels)
        self.assertEqual(a.at(4, 3), (160, 150, 7))

    def test_compare_reports_the_changed_box(self):
        base = [(100, 100, 100)] * 36
        changed = list(base)
        changed[2 * 6 + 3] = (100, 200, 100)
        changed[4 * 6 + 1] = (110, 100, 100)  # below the threshold
        with tempfile.TemporaryDirectory() as root:
            for folder, pixels in (('a', base), ('b', changed)):
                os.mkdir(os.path.join(root, folder))
                with open(os.path.join(root, folder, 'frame_000.bmp'), 'wb') as handle:
                    handle.write(bottom_up_bmp(6, 6, pixels))
            code, lines = run(['compare', os.path.join(root, 'a'), os.path.join(root, 'b'), '--out', os.path.join(root, 'diff'), '--json'])
            self.assertEqual(code, 0)
            self.assertEqual(lines[0]['changed_pixels'], 1)
            self.assertEqual(lines[0]['changed_box'], [3, 2, 3, 2])
            self.assertEqual(lines[0]['largest_difference'], 100)
            marked = frame_diff.read_image(os.path.join(root, 'diff', 'diff_frame_000.bmp'))
            self.assertEqual(marked.at(3, 2)[0], 255)
            self.assertEqual(marked.at(0, 0), (33, 33, 33))

    def test_dots_find_only_isolated_black_pixels(self):
        pixels = [(200, 180, 160)] * 64
        pixels[3 * 8 + 3] = (0, 0, 0)          # isolated dot
        pixels[6 * 8 + 5] = (5, 5, 5)          # two dark pixels side by side: not a dot
        pixels[6 * 8 + 6] = (5, 5, 5)
        with tempfile.TemporaryDirectory() as root:
            path = os.path.join(root, 'shot.png')
            with open(path, 'wb') as handle:
                handle.write(png(8, 8, pixels))
            code, lines = run(['dots', path, '--json'])
            self.assertEqual(code, 0)
            self.assertEqual(lines[0]['black_dots'], 1)
            self.assertEqual(lines[0]['first'], [[3, 3]])

    def test_size_mismatch_is_reported(self):
        with tempfile.TemporaryDirectory() as root:
            for folder, size in (('a', 2), ('b', 3)):
                os.mkdir(os.path.join(root, folder))
                with open(os.path.join(root, folder, 'f.bmp'), 'wb') as handle:
                    handle.write(bottom_up_bmp(size, size, [(1, 2, 3)] * (size * size)))
            code, lines = run(['compare', os.path.join(root, 'a'), os.path.join(root, 'b'), '--json'])
            self.assertEqual(code, 1)
            self.assertIn('size differs', lines[0]['error'])

    def test_broken_file_fails_compare_and_dots(self):
        with tempfile.TemporaryDirectory() as root:
            for folder in ('a', 'b'):
                os.mkdir(os.path.join(root, folder))
                with open(os.path.join(root, folder, 'f.bmp'), 'wb') as handle:
                    handle.write(bottom_up_bmp(2, 2, [(1, 2, 3)] * 4))
            with open(os.path.join(root, 'b', 'g.png'), 'wb') as handle:
                handle.write(b'not a picture')
            with open(os.path.join(root, 'a', 'g.png'), 'wb') as handle:
                handle.write(png(2, 2, [(1, 2, 3)] * 4))
            code, lines = run(['compare', os.path.join(root, 'a'), os.path.join(root, 'b'), '--json'])
            self.assertEqual(code, 1)
            self.assertEqual(lines[0]['changed_pixels'], 0)
            self.assertIn('error', lines[1])
            code, _ = run(['dots', os.path.join(root, 'b'), '--json'])
            self.assertEqual(code, 1)
            code, _ = run(['dots', os.path.join(root, 'a'), '--json'])
            self.assertEqual(code, 0)

    def test_strict_fails_on_differences_and_missing_frames(self):
        with tempfile.TemporaryDirectory() as root:
            for folder, value in (('a', 10), ('b', 200)):
                os.mkdir(os.path.join(root, folder))
                with open(os.path.join(root, folder, 'f.bmp'), 'wb') as handle:
                    handle.write(bottom_up_bmp(2, 2, [(value, 0, 0)] * 4))
            a, b = os.path.join(root, 'a'), os.path.join(root, 'b')
            self.assertEqual(run(['compare', a, b, '--json'])[0], 0)
            self.assertEqual(run(['compare', a, b, '--json', '--strict'])[0], 3)
            with open(os.path.join(root, 'b', 'f.bmp'), 'wb') as handle:
                handle.write(bottom_up_bmp(2, 2, [(10, 0, 0)] * 4))
            self.assertEqual(run(['compare', a, b, '--json', '--strict'])[0], 0)
            with open(os.path.join(root, 'a', 'extra.bmp'), 'wb') as handle:
                handle.write(bottom_up_bmp(2, 2, [(10, 0, 0)] * 4))
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(run(['compare', a, b, '--json', '--strict'])[0], 3)

    def test_nothing_in_common_is_an_error(self):
        with tempfile.TemporaryDirectory() as root:
            for folder, name in (('a', 'x.bmp'), ('b', 'y.bmp')):
                os.mkdir(os.path.join(root, folder))
                with open(os.path.join(root, folder, name), 'wb') as handle:
                    handle.write(bottom_up_bmp(1, 1, [(0, 0, 0)]))
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(run(['compare', os.path.join(root, 'a'), os.path.join(root, 'b')])[0], 2)


if __name__ == '__main__':
    unittest.main()
