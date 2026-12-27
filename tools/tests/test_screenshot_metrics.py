import io
import json
import struct
import sys
import tempfile
import unittest
import zlib
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parents[1]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import screenshot_metrics as sm


def make_bmp(path, width, height, pixels):
    stride = (width * 3 + 3) & ~3
    size = 54 + stride * height
    out = bytearray(struct.pack("<2sIHHI", b"BM", size, 0, 0, 54))
    out += struct.pack("<IiiHHIIiiII", 40, width, -height, 1, 24, 0, stride * height, 2835, 2835, 0, 0)
    pad = bytes(stride - width * 3)
    for y in range(height):
        row = pixels[y * width * 3:(y + 1) * width * 3]
        bgr = bytearray(len(row))
        bgr[0::3] = row[2::3]
        bgr[1::3] = row[1::3]
        bgr[2::3] = row[0::3]
        out += bgr + pad
    Path(path).write_bytes(out)


def _png_chunk(kind, body):
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)


def make_png(path, width, height, pixels):
    raw = bytearray()
    row_bytes = width * 3
    for y in range(height):
        raw.append(0)
        raw.extend(pixels[y * row_bytes:(y + 1) * row_bytes])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    data = b"\x89PNG\r\n\x1a\n" + _png_chunk(b"IHDR", ihdr) + _png_chunk(b"IDAT", zlib.compress(bytes(raw))) + _png_chunk(b"IEND", b"")
    Path(path).write_bytes(data)


def fill_rect(pixels, width, x0, y0, x1, y1, rgb):
    r, g, b = rgb
    for y in range(y0, y1):
        for x in range(x0, x1):
            i = (y * width + x) * 3
            pixels[i] = r
            pixels[i + 1] = g
            pixels[i + 2] = b


class ScreenshotMetricsTests(unittest.TestCase):
    def test_detects_dark_patch_bg_distortion_and_colored_line(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            w, h = 120, 100
            ref_px = bytearray([80, 90, 100] * (w * h))
            cand_px = bytearray(ref_px)
            fill_rect(cand_px, w, 70, 60, 82, 72, (0, 0, 0))
            fill_rect(cand_px, w, 5, 5, 35, 35, (180, 120, 40))
            for k in range(10, 105):
                y = int(42 + k * 0.45)
                fill_rect(cand_px, w, k, y, min(w, k + 2), min(h, y + 2), (240, 20, 250))

            ref_path = root / "ref.png"
            cand_path = root / "cand.png"
            make_png(ref_path, w, h, ref_px)
            make_png(cand_path, w, h, cand_px)

            metrics_fast = sm.compare_pair(
                cand_path,
                ref_path,
                dark_region=(65, 55, 25, 25),
                bg_regions=[(0, 0, 40, 40)],
                min_line_span_px=40,
                dark_stride=1,
                bg_stride=1,
                line_stride=1,
                pure_python=False,
            )
            metrics_pure = sm.compare_pair(
                cand_path,
                ref_path,
                dark_region=(65, 55, 25, 25),
                bg_regions=[(0, 0, 40, 40)],
                min_line_span_px=40,
                dark_stride=1,
                bg_stride=1,
                line_stride=1,
                pure_python=True,
            )
            self.assertEqual(metrics_fast, metrics_pure)
            self.assertEqual(metrics_pure["dark_pixels"], 144)
            self.assertEqual(metrics_pure["dark_excess_vs_ref"], 144)
            self.assertEqual(metrics_pure["largest_dark_patch_px"], 144)
            self.assertEqual(metrics_pure["bg_changed_pixels"], 900)
            self.assertGreater(metrics_pure["bg_mae"], 35.0)
            self.assertGreaterEqual(metrics_pure["colored_line_components"], 1)
            self.assertGreater(metrics_pure["colored_line_pixels"], 100)
            self.assertGreater(metrics_pure["max_line_span_px"], 80.0)

    def test_identical_bmps_report_zero_deltas(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            w, h = 64, 64
            px = bytearray([120, 100, 90] * (w * h))
            ref_path = root / "reference-0.bmp"
            cand_path = root / "replay-0.bmp"
            make_bmp(ref_path, w, h, px)
            make_bmp(cand_path, w, h, px)
            stdout = io.StringIO()
            with redirect_stdout(stdout):
                rc = sm.main(
                    [
                        "--candidate",
                        str(cand_path),
                        "--ref",
                        str(ref_path),
                        "--dark-region",
                        "0.5,0.5,0.25,0.25",
                        "--bg-region",
                        "0.0,0.0,0.4,0.4",
                        "--json",
                    ]
                )
            self.assertEqual(rc, 0)
            row = json.loads(stdout.getvalue())[0]
            self.assertEqual(row["dark_pixels"], 0)
            self.assertEqual(row["dark_excess_vs_ref"], 0)
            self.assertEqual(row["bg_mae"], 0.0)
            self.assertEqual(row["bg_changed_pixels"], 0)
            self.assertEqual(row["colored_line_pixels"], 0)
            self.assertEqual(row["colored_line_components"], 0)

    def test_pairs_run_directories_by_flip_number(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cand_run = root / "cand"
            ref_run = root / "ref"
            (cand_run / "shots").mkdir(parents=True)
            (ref_run / "shots").mkdir(parents=True)
            px = bytearray([90, 90, 90] * (32 * 32))
            make_bmp(cand_run / "shots" / "a.bmp", 32, 32, px)
            make_bmp(ref_run / "shots" / "b.bmp", 32, 32, px)
            (cand_run / "shots.json").write_text(json.dumps({"flips": {"190": "a.bmp", "210": "missing.bmp"}}), encoding="utf-8")
            (ref_run / "shots.json").write_text(json.dumps({"flips": {"190": "b.bmp", "230": "other.bmp"}}), encoding="utf-8")
            regions_path = root / "regions.json"
            regions_path.write_text(
                json.dumps({"dark_region": [0.1, 0.1, 0.2, 0.2], "background_regions": [[0.5, 0.5, 0.4, 0.4]]}),
                encoding="utf-8-sig",
            )
            stdout = io.StringIO()
            with redirect_stdout(stdout):
                rc = sm.main(["--candidate-run", str(cand_run), "--ref-run", str(ref_run), "--regions", str(regions_path), "--json"])
            self.assertEqual(rc, 0)
            rows = json.loads(stdout.getvalue())
            self.assertEqual(len(rows), 1)
            self.assertEqual(rows[0]["flip"], 190)

    def test_pairs_directories_by_filename_flip_and_rejects_corrupt_inputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cand_dir = root / "cand"
            ref_dir = root / "ref"
            cand_dir.mkdir()
            ref_dir.mkdir()
            px = bytearray([80, 90, 100] * (32 * 32))
            make_bmp(cand_dir / "runA-flip190.bmp", 32, 32, px)
            make_bmp(ref_dir / "runB-flip190.bmp", 32, 32, px)
            make_bmp(cand_dir / "replay-0.bmp", 32, 32, px)
            make_bmp(ref_dir / "reference-0.bmp", 32, 32, px)
            pairs = sm.pair_paths(cand_dir, ref_dir)
            self.assertEqual([(f, c.name, r.name) for f, c, r in pairs], [
                (0, "replay-0.bmp", "reference-0.bmp"),
                (190, "runA-flip190.bmp", "runB-flip190.bmp"),
            ])

            corrupt_png = root / "corrupt.png"
            corrupt_png.write_bytes(
                b"\x89PNG\r\n\x1a\n"
                + _png_chunk(b"IHDR", struct.pack(">IIBBBBB", 4, 4, 8, 2, 0, 0, 0))
                + _png_chunk(b"IDAT", b"not-zlib")
                + _png_chunk(b"IEND", b"")
            )
            stderr = io.StringIO()
            with redirect_stderr(stderr):
                rc_bad = sm.main(["--candidate", str(corrupt_png), "--pure-python"])
            self.assertEqual(rc_bad, 2)
            self.assertIn("corrupt PNG", stderr.getvalue())

            trunc_png = root / "trunc.png"
            trunc_png.write_bytes(
                b"\x89PNG\r\n\x1a\n"
                + _png_chunk(b"IHDR", struct.pack(">IIBBBBB", 4, 4, 8, 2, 0, 0, 0))
                + _png_chunk(b"IDAT", zlib.compress(b"\x00\x01\x02"))
                + _png_chunk(b"IEND", b"")
            )
            stderr2 = io.StringIO()
            with redirect_stderr(stderr2):
                rc_trunc = sm.main(["--candidate", str(trunc_png), "--pure-python"])
            self.assertEqual(rc_trunc, 2)
            self.assertIn("truncated PNG", stderr2.getvalue())

            stderr3 = io.StringIO()
            with redirect_stderr(stderr3):
                rc_neg = sm.main(["--candidate", str(cand_dir / "replay-0.bmp"), "--dark-region=-0.1,0.2,0.2,0.2"])
            self.assertEqual(rc_neg, 2)
            self.assertIn("non-negative", stderr3.getvalue())


if __name__ == "__main__":
    unittest.main()
