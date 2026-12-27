import argparse
import collections
import json
import math
import os
import struct
import sys
import zlib
from pathlib import Path


IMAGE_SUFFIXES = (".png", ".bmp")
PIXEL_FORMAT_24BPP_RGB = 0x00021808
IMAGE_LOCK_MODE_READ = 1


class Image:
    def __init__(self, width, height, pixels):
        self.width = width
        self.height = height
        self.pixels = pixels


def read_bmp_bytes(data):
    if data[:2] != b"BM" or len(data) < 54:
        raise ValueError("not a BMP file")
    offset = struct.unpack_from("<I", data, 10)[0]
    header = struct.unpack_from("<I", data, 14)[0]
    if header < 40:
        raise ValueError("unsupported BMP header")
    width, height, _, bits, compression = struct.unpack_from("<iiHHI", data, 18)
    if compression not in (0, 3) or bits not in (24, 32) or width <= 0 or height == 0:
        raise ValueError(f"unsupported BMP ({bits} bits, compression {compression})")
    top_down = height < 0
    height = abs(height)
    step = bits // 8
    stride = (width * step + 3) & ~3
    if offset + stride * height > len(data):
        raise ValueError("truncated BMP")
    pixels = bytearray(width * height * 3)
    row_bytes = width * step
    row_rgb = width * 3
    for row in range(height):
        src_row = row if top_down else height - 1 - row
        start = offset + src_row * stride
        line = data[start:start + row_bytes]
        out = row * row_rgb
        pixels[out:out + row_rgb:3] = line[2::step]
        pixels[out + 1:out + row_rgb:3] = line[1::step]
        pixels[out + 2:out + row_rgb:3] = line[0::step]
    return Image(width, height, pixels)


def _paeth(a, b, c):
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def read_png_bytes_pure(data):
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG file")
    pos = 8
    width = height = depth = color = interlace = None
    compressed = bytearray()
    while pos + 8 <= len(data):
        length, kind = struct.unpack_from(">I4s", data, pos)
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            compressed += body
        elif kind == b"IEND":
            break
    if width is None or depth != 8 or color not in (2, 6) or interlace != 0:
        raise ValueError("unsupported PNG (8-bit RGB or RGBA, non-interlaced only)")
    channels = 3 if color == 2 else 4
    raw = zlib.decompress(bytes(compressed))
    stride = width * channels
    previous = bytearray(stride)
    pixels = bytearray(width * height * 3)
    pos = 0
    for row in range(height):
        filt = raw[pos]
        line = bytearray(raw[pos + 1:pos + 1 + stride])
        pos += 1 + stride
        if filt == 1:
            for i in range(channels, stride):
                line[i] = (line[i] + line[i - channels]) & 0xFF
        elif filt == 2:
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 0xFF
        elif filt == 3:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                line[i] = (line[i] + ((left + previous[i]) >> 1)) & 0xFF
        elif filt == 4:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                up = previous[i]
                corner = previous[i - channels] if i >= channels else 0
                line[i] = (line[i] + _paeth(left, up, corner)) & 0xFF
        elif filt != 0:
            raise ValueError(f"unsupported PNG filter {filt}")
        out = row * width * 3
        if channels == 3:
            pixels[out:out + stride] = line
        else:
            row_rgb = width * 3
            pixels[out:out + row_rgb:3] = line[0::4]
            pixels[out + 1:out + row_rgb:3] = line[1::4]
            pixels[out + 2:out + row_rgb:3] = line[2::4]
        previous = line
    return Image(width, height, pixels)


def _read_png_gdiplus(path):
    if os.name != "nt":
        return None
    import ctypes
    from ctypes import wintypes

    class GdiplusStartupInput(ctypes.Structure):
        _fields_ = [
            ("GdiplusVersion", wintypes.UINT),
            ("DebugEventCallback", ctypes.c_void_p),
            ("SuppressBackgroundThread", wintypes.BOOL),
            ("SuppressExternalCodecs", wintypes.BOOL),
        ]

    class Rect(ctypes.Structure):
        _fields_ = [("X", ctypes.c_int), ("Y", ctypes.c_int), ("Width", ctypes.c_int), ("Height", ctypes.c_int)]

    class BitmapData(ctypes.Structure):
        _fields_ = [
            ("Width", wintypes.UINT),
            ("Height", wintypes.UINT),
            ("Stride", ctypes.c_int),
            ("PixelFormat", ctypes.c_int),
            ("Scan0", ctypes.c_void_p),
            ("Reserved", ctypes.c_size_t),
        ]

    gdiplus = ctypes.WinDLL("gdiplus")
    token = ctypes.c_size_t()
    startup_input = GdiplusStartupInput(1, None, False, False)
    if gdiplus.GdiplusStartup(ctypes.byref(token), ctypes.byref(startup_input), None) != 0:
        return None
    bitmap = ctypes.c_void_p()
    locked = False
    bdata = BitmapData()
    try:
        if gdiplus.GdipCreateBitmapFromFile(ctypes.c_wchar_p(str(Path(path).resolve())), ctypes.byref(bitmap)) != 0:
            return None
        width = wintypes.UINT()
        height = wintypes.UINT()
        if gdiplus.GdipGetImageWidth(bitmap, ctypes.byref(width)) != 0:
            return None
        if gdiplus.GdipGetImageHeight(bitmap, ctypes.byref(height)) != 0:
            return None
        w = int(width.value)
        h = int(height.value)
        rect = Rect(0, 0, w, h)
        if gdiplus.GdipBitmapLockBits(bitmap, ctypes.byref(rect), IMAGE_LOCK_MODE_READ, PIXEL_FORMAT_24BPP_RGB, ctypes.byref(bdata)) != 0:
            return None
        locked = True
        stride = bdata.Stride
        abs_stride = abs(stride)
        total = abs_stride * h
        raw = (ctypes.c_ubyte * total).from_address(bdata.Scan0)
        buf = memoryview(raw).tobytes()
        pixels = bytearray(w * h * 3)
        row_rgb = w * 3
        for row in range(h):
            src_row = row if stride >= 0 else h - 1 - row
            start = src_row * abs_stride
            line = buf[start:start + row_rgb]
            out = row * row_rgb
            pixels[out:out + row_rgb:3] = line[2::3]
            pixels[out + 1:out + row_rgb:3] = line[1::3]
            pixels[out + 2:out + row_rgb:3] = line[0::3]
        return Image(w, h, pixels)
    finally:
        if locked:
            gdiplus.GdipBitmapUnlockBits(bitmap, ctypes.byref(bdata))
        if bitmap.value:
            gdiplus.GdipDisposeImage(bitmap)
        gdiplus.GdiplusShutdown(token)


def read_image(path, pure_python=False):
    file_path = Path(path)
    with file_path.open("rb") as handle:
        magic = handle.read(8)
    if magic[:2] == b"BM":
        return read_bmp_bytes(file_path.read_bytes())
    if magic == b"\x89PNG\r\n\x1a\n":
        if not pure_python and os.name == "nt":
            fast = _read_png_gdiplus(file_path)
            if fast is not None:
                return fast
        return read_png_bytes_pure(file_path.read_bytes())
    raise ValueError(f"unsupported image format: {file_path.name}")


def parse_region_spec(spec):
    if isinstance(spec, (list, tuple)) and len(spec) == 4:
        vals = [float(v) for v in spec]
    elif isinstance(spec, str):
        parts = [p.strip() for p in spec.split(",")]
        if len(parts) != 4:
            raise ValueError(f"region must have 4 values x,y,w,h, got {spec!r}")
        vals = [float(p) for p in parts]
    else:
        raise ValueError(f"invalid region specification: {spec!r}")
    if any(not math.isfinite(v) for v in vals):
        raise ValueError(f"region coordinates must be finite: {spec!r}")
    if vals[2] <= 0 or vals[3] <= 0:
        raise ValueError(f"region width and height must be positive: {spec!r}")
    return tuple(vals)


def resolve_region_px(region, width, height):
    rx, ry, rw, rh = region
    normalized = rx <= 1.0 and ry <= 1.0 and rw <= 1.0 and rh <= 1.0 and (rx + rw) <= 1.0001 and (ry + rh) <= 1.0001
    if normalized:
        x0 = max(0, min(width - 1, int(round(rx * width))))
        y0 = max(0, min(height - 1, int(round(ry * height))))
        x1 = max(x0 + 1, min(width, int(round((rx + rw) * width))))
        y1 = max(y0 + 1, min(height, int(round((ry + rh) * height))))
    else:
        x0 = max(0, min(width - 1, int(round(rx))))
        y0 = max(0, min(height - 1, int(round(ry))))
        x1 = max(x0 + 1, min(width, int(round(rx + rw))))
        y1 = max(y0 + 1, min(height, int(round(ry + rh))))
    return x0, y0, x1, y1


def measure_dark_region(cand, ref, region, *, dark_threshold=12, ref_bright_min=32, stride=1):
    x0, y0, x1, y1 = resolve_region_px(region, cand.width, cand.height)
    step = max(1, int(stride))
    gw = (x1 - x0 + step - 1) // step
    gh = (y1 - y0 + step - 1) // step
    mask = bytearray(gw * gh)
    dark_samples = 0
    excess_samples = 0
    total_samples = gw * gh
    cp = cand.pixels
    rp = ref.pixels if ref is not None else None
    w = cand.width
    for gy, y in enumerate(range(y0, y1, step)):
        row_base = y * w * 3
        m_row = gy * gw
        for gx, x in enumerate(range(x0, x1, step)):
            i = row_base + x * 3
            r = cp[i]
            g = cp[i + 1]
            b = cp[i + 2]
            cmax = r if r >= g and r >= b else (g if g >= b else b)
            if cmax <= dark_threshold:
                dark_samples += 1
                mask[m_row + gx] = 1
                if rp is not None:
                    rr = rp[i]
                    rg = rp[i + 1]
                    rb = rp[i + 2]
                    rmax = rr if rr >= rg and rr >= rb else (rg if rg >= rb else rb)
                    if rmax >= ref_bright_min:
                        excess_samples += 1

    visited = bytearray(gw * gh)
    largest = 0
    for idx in range(gw * gh):
        if not mask[idx] or visited[idx]:
            continue
        stack = [idx]
        visited[idx] = 1
        size = 0
        while stack:
            cur = stack.pop()
            size += 1
            cy, cx = divmod(cur, gw)
            if cx > 0 and mask[cur - 1] and not visited[cur - 1]:
                visited[cur - 1] = 1
                stack.append(cur - 1)
            if cx + 1 < gw and mask[cur + 1] and not visited[cur + 1]:
                visited[cur + 1] = 1
                stack.append(cur + 1)
            if cy > 0 and mask[cur - gw] and not visited[cur - gw]:
                visited[cur - gw] = 1
                stack.append(cur - gw)
            if cy + 1 < gh and mask[cur + gw] and not visited[cur + gw]:
                visited[cur + gw] = 1
                stack.append(cur + gw)
        if size > largest:
            largest = size

    scale = step * step
    return {
        "dark_pixels": dark_samples * scale,
        "dark_percent": round(100.0 * dark_samples / total_samples, 4) if total_samples else 0.0,
        "dark_excess_vs_ref": (excess_samples * scale) if ref is not None else None,
        "largest_dark_patch_px": largest * scale,
    }


def measure_background_regions(cand, ref, regions, *, diff_threshold=24, stride=2):
    if ref is None or not regions:
        return {
            "bg_mae": None,
            "bg_changed_pixels": None,
            "bg_changed_percent": None,
            "bg_max_diff": None,
        }
    step = max(1, int(stride))
    cp = cand.pixels
    rp = ref.pixels
    w = cand.width
    total_samples = 0
    changed_samples = 0
    abs_sum = 0
    max_diff = 0
    for region in regions:
        x0, y0, x1, y1 = resolve_region_px(region, cand.width, cand.height)
        for y in range(y0, y1, step):
            row_base = y * w * 3
            for x in range(x0, x1, step):
                i = row_base + x * 3
                dr = abs(cp[i] - rp[i])
                dg = abs(cp[i + 1] - rp[i + 1])
                db = abs(cp[i + 2] - rp[i + 2])
                abs_sum += dr + dg + db
                dmax = dr if dr >= dg and dr >= db else (dg if dg >= db else db)
                if dmax > max_diff:
                    max_diff = dmax
                if dmax > diff_threshold:
                    changed_samples += 1
                total_samples += 1
    scale = step * step
    return {
        "bg_mae": round(abs_sum / (3.0 * total_samples), 3) if total_samples else 0.0,
        "bg_changed_pixels": changed_samples * scale,
        "bg_changed_percent": round(100.0 * changed_samples / total_samples, 4) if total_samples else 0.0,
        "bg_max_diff": max_diff,
    }


def measure_colored_lines(
    cand,
    ref,
    region=(0.0, 0.0, 1.0, 1.0),
    *,
    chroma_min=70,
    value_min=110,
    diff_min=40,
    min_span_px=80,
    max_fill_ratio=0.35,
    stride=2,
):
    x0, y0, x1, y1 = resolve_region_px(region, cand.width, cand.height)
    step = max(1, int(stride))
    gw = (x1 - x0 + step - 1) // step
    gh = (y1 - y0 + step - 1) // step
    mask = bytearray(gw * gh)
    cp = cand.pixels
    rp = ref.pixels if ref is not None else None
    w = cand.width
    chroma_samples = 0
    for gy, y in enumerate(range(y0, y1, step)):
        row_base = y * w * 3
        m_row = gy * gw
        for gx, x in enumerate(range(x0, x1, step)):
            i = row_base + x * 3
            r = cp[i]
            g = cp[i + 1]
            b = cp[i + 2]
            cmax = r if r >= g and r >= b else (g if g >= b else b)
            if cmax < value_min:
                continue
            cmin = r if r <= g and r <= b else (g if g <= b else b)
            if cmax - cmin < chroma_min:
                continue
            if rp is not None:
                dr = abs(r - rp[i])
                dg = abs(g - rp[i + 1])
                db = abs(b - rp[i + 2])
                if dr <= diff_min and dg <= diff_min and db <= diff_min:
                    continue
            mask[m_row + gx] = 1
            chroma_samples += 1

    visited = bytearray(gw * gh)
    line_components = 0
    line_samples = 0
    max_span = 0.0
    for idx in range(gw * gh):
        if not mask[idx] or visited[idx]:
            continue
        queue = collections.deque([idx])
        visited[idx] = 1
        count = 0
        min_x = gw
        max_x = 0
        min_y = gh
        max_y = 0
        while queue:
            cur = queue.popleft()
            count += 1
            cy, cx = divmod(cur, gw)
            if cx < min_x:
                min_x = cx
            if cx > max_x:
                max_x = cx
            if cy < min_y:
                min_y = cy
            if cy > max_y:
                max_y = cy
            for dy in (-1, 0, 1):
                ny = cy + dy
                if ny < 0 or ny >= gh:
                    continue
                row_off = ny * gw
                for dx in (-1, 0, 1):
                    if dx == 0 and dy == 0:
                        continue
                    nx = cx + dx
                    if 0 <= nx < gw:
                        nidx = row_off + nx
                        if mask[nidx] and not visited[nidx]:
                            visited[nidx] = 1
                            queue.append(nidx)
        dx_px = (max_x - min_x + 1) * step
        dy_px = (max_y - min_y + 1) * step
        span_px = math.hypot(dx_px, dy_px)
        area_px = count * step * step
        fill_ratio = area_px / (span_px * span_px) if span_px > 0 else 1.0
        if span_px >= min_span_px and fill_ratio <= max_fill_ratio:
            line_components += 1
            line_samples += count
            if span_px > max_span:
                max_span = span_px

    scale = step * step
    return {
        "colored_line_pixels": line_samples * scale,
        "colored_line_components": line_components,
        "max_line_span_px": round(max_span, 1),
        "anomalous_chroma_pixels": chroma_samples * scale,
    }


def compare_pair(
    cand_path,
    ref_path,
    *,
    dark_region=None,
    bg_regions=None,
    line_region=(0.0, 0.0, 1.0, 1.0),
    dark_threshold=12,
    ref_bright_min=32,
    diff_threshold=24,
    line_chroma_min=70,
    line_value_min=110,
    line_diff_min=40,
    min_line_span_px=80,
    dark_stride=1,
    bg_stride=2,
    line_stride=2,
    pure_python=False,
    flip=None,
):
    cand = read_image(cand_path, pure_python=pure_python)
    ref = read_image(ref_path, pure_python=pure_python) if ref_path is not None else None
    if ref is not None and (cand.width, cand.height) != (ref.width, ref.height):
        raise ValueError(
            f"size differs: {Path(cand_path).name} ({cand.width}x{cand.height}) vs {Path(ref_path).name} ({ref.width}x{ref.height})"
        )
    result = {
        "name": Path(cand_path).name,
        "ref_name": Path(ref_path).name if ref_path is not None else None,
        "flip": flip,
        "width": cand.width,
        "height": cand.height,
    }
    if dark_region is not None:
        result.update(
            measure_dark_region(
                cand,
                ref,
                dark_region,
                dark_threshold=dark_threshold,
                ref_bright_min=ref_bright_min,
                stride=dark_stride,
            )
        )
    else:
        result.update({"dark_pixels": None, "dark_percent": None, "dark_excess_vs_ref": None, "largest_dark_patch_px": None})
    result.update(measure_background_regions(cand, ref, bg_regions or [], diff_threshold=diff_threshold, stride=bg_stride))
    result.update(
        measure_colored_lines(
            cand,
            ref,
            line_region,
            chroma_min=line_chroma_min,
            value_min=line_value_min,
            diff_min=line_diff_min,
            min_span_px=min_line_span_px,
            stride=line_stride,
        )
    )
    return result


def load_regions_file(path):
    data = json.loads(Path(path).read_text(encoding="utf-8-sig"))
    if not isinstance(data, dict):
        raise ValueError("regions file must contain a JSON object")
    dark_region = parse_region_spec(data["dark_region"]) if data.get("dark_region") is not None else None
    bg_raw = data.get("background_regions") or []
    bg_regions = [parse_region_spec(r) for r in bg_raw]
    line_region = parse_region_spec(data["line_region"]) if data.get("line_region") is not None else (0.0, 0.0, 1.0, 1.0)
    return dark_region, bg_regions, line_region


def list_images(directory):
    return sorted(
        item for item in Path(directory).iterdir() if item.is_file() and item.suffix.lower() in IMAGE_SUFFIXES
    )


def pair_run_directories(cand_run, ref_run):
    cand_meta = json.loads((Path(cand_run) / "shots.json").read_text(encoding="utf-8-sig"))
    ref_meta = json.loads((Path(ref_run) / "shots.json").read_text(encoding="utf-8-sig"))
    cand_flips = cand_meta.get("flips") or {}
    ref_flips = ref_meta.get("flips") or {}
    common = sorted(set(cand_flips.keys()) & set(ref_flips.keys()), key=lambda k: int(k))
    pairs = []
    for flip_key in common:
        cpath = Path(cand_run) / "shots" / cand_flips[flip_key]
        rpath = Path(ref_run) / "shots" / ref_flips[flip_key]
        if cpath.is_file() and rpath.is_file():
            pairs.append((int(flip_key), cpath, rpath))
    return pairs


def pair_paths(candidate, reference):
    cand = Path(candidate)
    ref = Path(reference) if reference else None
    if cand.is_file():
        if ref is not None and not ref.is_file():
            raise ValueError(f"reference must be a file when candidate is a file: {ref}")
        return [(None, cand, ref)]
    if not cand.is_dir():
        raise ValueError(f"candidate path does not exist: {cand}")
    cand_files = list_images(cand)
    if ref is None:
        return [(None, item, None) for item in cand_files]
    if ref.is_file():
        return [(None, item, ref) for item in cand_files]
    if not ref.is_dir():
        raise ValueError(f"reference path does not exist: {ref}")
    ref_map = {item.name: item for item in list_images(ref)}
    pairs = []
    for item in cand_files:
        if item.name in ref_map:
            pairs.append((None, item, ref_map[item.name]))
        elif item.name.startswith("replay-"):
            alt = "reference-" + item.name[len("replay-"):]
            if alt in ref_map:
                pairs.append((None, item, ref_map[alt]))
    return pairs


def fmt_val(value):
    return "-" if value is None else str(value)


def format_table(rows):
    headers = [
        "Flip",
        "Image",
        "Dark px",
        "Dark excess",
        "Max dark patch",
        "BG MAE",
        "BG diff %",
        "BG max",
        "Line px",
        "Line comps",
        "Max line span",
        "Chroma px",
    ]
    lines = [
        "| " + " | ".join(headers) + " |",
        "|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for r in rows:
        lines.append(
            f"| {fmt_val(r['flip'])} | {r['name']} | {fmt_val(r['dark_pixels'])} | "
            f"{fmt_val(r['dark_excess_vs_ref'])} | {fmt_val(r['largest_dark_patch_px'])} | "
            f"{fmt_val(r['bg_mae'])} | {fmt_val(r['bg_changed_percent'])} | {fmt_val(r['bg_max_diff'])} | "
            f"{fmt_val(r['colored_line_pixels'])} | {fmt_val(r['colored_line_components'])} | "
            f"{fmt_val(r['max_line_span_px'])} | {fmt_val(r['anomalous_chroma_pixels'])} |"
        )
    return "\n".join(lines)


def build_parser():
    parser = argparse.ArgumentParser(description="Compute numeric screenshot comparison metrics locally (numbers only, no judgments).")
    parser.add_argument("--candidate", help="Candidate image file or directory")
    parser.add_argument("--ref", help="Known-good reference image file or directory")
    parser.add_argument("--candidate-run", help="Candidate run directory containing shots.json and shots/")
    parser.add_argument("--ref-run", help="Known-good reference run directory containing shots.json and shots/")
    parser.add_argument("--regions", help="Local JSON file defining dark_region, background_regions, line_region")
    parser.add_argument("--dark-region", help="Dark-patch region x,y,w,h (normalized 0..1 or pixels)")
    parser.add_argument("--bg-region", action="append", default=[], help="Background distortion region x,y,w,h (repeatable)")
    parser.add_argument("--line-region", help="Colored-line scan region x,y,w,h (default full image)")
    parser.add_argument("--dark-threshold", type=int, default=12)
    parser.add_argument("--ref-bright-min", type=int, default=32)
    parser.add_argument("--diff-threshold", type=int, default=24)
    parser.add_argument("--line-chroma-min", type=int, default=70)
    parser.add_argument("--line-value-min", type=int, default=110)
    parser.add_argument("--line-diff-min", type=int, default=40)
    parser.add_argument("--min-line-span-px", type=int, default=80)
    parser.add_argument("--dark-stride", type=int, default=1)
    parser.add_argument("--bg-stride", type=int, default=2)
    parser.add_argument("--line-stride", type=int, default=2)
    parser.add_argument("--pure-python", action="store_true", help="Force pure-Python PNG decoder")
    parser.add_argument("--json", action="store_true", help="Emit JSON array")
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        dark_region = None
        bg_regions = []
        line_region = (0.0, 0.0, 1.0, 1.0)
        if args.regions:
            dark_region, bg_regions, line_region = load_regions_file(args.regions)
        if args.dark_region:
            dark_region = parse_region_spec(args.dark_region)
        if args.bg_region:
            bg_regions = [parse_region_spec(r) for r in args.bg_region]
        if args.line_region:
            line_region = parse_region_spec(args.line_region)
        if args.candidate_run and args.ref_run:
            pairs = pair_run_directories(args.candidate_run, args.ref_run)
        elif args.candidate:
            pairs = pair_paths(args.candidate, args.ref)
        else:
            raise ValueError("specify either --candidate [--ref] or both --candidate-run and --ref-run")
        if not pairs:
            print("error: no image pairs found", file=sys.stderr)
            return 2
        rows = []
        for flip, cpath, rpath in pairs:
            rows.append(
                compare_pair(
                    cpath,
                    rpath,
                    dark_region=dark_region,
                    bg_regions=bg_regions,
                    line_region=line_region,
                    dark_threshold=args.dark_threshold,
                    ref_bright_min=args.ref_bright_min,
                    diff_threshold=args.diff_threshold,
                    line_chroma_min=args.line_chroma_min,
                    line_value_min=args.line_value_min,
                    line_diff_min=args.line_diff_min,
                    min_line_span_px=args.min_line_span_px,
                    dark_stride=args.dark_stride,
                    bg_stride=args.bg_stride,
                    line_stride=args.line_stride,
                    pure_python=args.pure_python,
                    flip=flip,
                )
            )
    except (OSError, ValueError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    if args.json:
        print(json.dumps(rows, indent=2, ensure_ascii=True))
    else:
        print(format_table(rows))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
