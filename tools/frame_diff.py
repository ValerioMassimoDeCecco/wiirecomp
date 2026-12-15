#!/usr/bin/env python3
"""Compare two frames and report how far apart they are, pixel by pixel.

Input: BMP (24/32-bit, uncompressed) and PNG (8-bit, colour types 0/2/4/6, non-interlaced).
No third-party dependency: PNG decoding uses zlib, BMP is parsed by hand.

Metrics (all computed after an optional ±N pixel alignment search):

  mae            mean absolute error per channel (0-255)
  rmse           root mean square error
  p99            99th percentile of the per-pixel max-channel error
  within<=X      share of pixels whose max-channel error is <= X (X = 1, 2, 4, 8)
  structural     share of pixels with max-channel error > 16 that are NOT part of a
                 1-pixel edge (with --edge 1, a mismatch counts only if its 8 neighbours
                 differ too, so rasterisation ties on shared edges do not count)
  ssim           structural similarity on luminance
  yw_mae         mean error weighted like Y'CbCr (chroma weighted at 0.25)

Usage:
    python3 tools/frame_diff.py a.bmp b.png
    python3 tools/frame_diff.py a.bmp b.png --align 3 --json report.json --diff diff.bmp
    python3 tools/frame_diff.py --selftest

Exit code: 0 on success, 1 if the images cannot be compared.
See docs/visual-parity-plan.md for the thresholds these numbers are meant to feed.
"""

from __future__ import annotations

import json
import struct
import sys
import zlib
from typing import List, Optional, Sequence, Tuple

Pixel = Tuple[int, int, int]
Image = Tuple[int, int, List[Pixel]]  # width, height, rows top-down


# --------------------------------------------------------------------------- BMP

def _read_bmp(path: str) -> Image:
    with open(path, "rb") as handle:
        data = handle.read()
    if len(data) < 54 or data[:2] != b"BM":
        raise ValueError(f"{path}: not a BMP file")
    offset = struct.unpack_from("<I", data, 10)[0]
    header_size = struct.unpack_from("<I", data, 14)[0]
    width, height = struct.unpack_from("<ii", data, 18)
    bits = struct.unpack_from("<H", data, 28)[0]
    compression = struct.unpack_from("<I", data, 30)[0]
    if header_size < 40:
        raise ValueError(f"{path}: unsupported BMP header")
    if compression != 0:
        raise ValueError(f"{path}: compressed BMP is not supported")
    if bits not in (24, 32):
        raise ValueError(f"{path}: only 24/32-bit BMP is supported")

    top_down = height < 0
    height = abs(height)
    stride = ((width * bits // 8) + 3) & ~3
    rows: List[List[Pixel]] = []
    for y in range(height):
        src_row = y if top_down else (height - 1 - y)
        base = offset + src_row * stride
        row: List[Pixel] = []
        for x in range(width):
            b, g, r = data[base + x * (bits // 8)], data[base + x * (bits // 8) + 1], data[base + x * (bits // 8) + 2]
            row.append((r, g, b))
        rows.append(row)
    return width, height, [px for row in rows for px in row]


def _write_bmp(path: str, img: Image) -> None:
    width, height, pixels = img
    stride = (width * 3 + 3) & ~3
    body = bytearray()
    for y in range(height):
        row = bytearray()
        for x in range(width):
            r, g, b = pixels[y * width + x]
            row += bytes((b, g, r))
        row += b"\x00" * (stride - len(row))
        body += row
    header = struct.pack("<2sIHHI", b"BM", 54 + len(body), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, len(body), 2835, 2835, 0, 0)
    with open(path, "wb") as handle:
        handle.write(header + info + body)


# --------------------------------------------------------------------------- PNG

def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def _read_png(path: str) -> Image:
    with open(path, "rb") as handle:
        data = handle.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path}: not a PNG file")
    pos, idat, width, height, bits, colour = 8, bytearray(), 0, 0, 0, 0
    interlace = 0
    while pos < len(data):
        length, kind = struct.unpack_from(">I4s", data, pos)
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height, bits, colour, _, _, interlace = struct.unpack(">IIBBBBB", chunk)
        elif kind == b"IDAT":
            idat += chunk
        elif kind == b"IEND":
            break
    if bits != 8 or colour not in (0, 2, 4, 6) or interlace != 0:
        raise ValueError(f"{path}: only 8-bit non-interlaced PNG (grey/RGB/RGBA) is supported")

    channels = {0: 1, 2: 3, 4: 2, 6: 4}[colour]
    raw = zlib.decompress(bytes(idat))
    stride = width * channels
    rows: List[bytearray] = []
    prev = bytearray(stride)
    p = 0
    for _ in range(height):
        filter_type = raw[p]
        p += 1
        line = bytearray(raw[p:p + stride])
        p += stride
        for i in range(stride):
            left = line[i - channels] if i >= channels else 0
            up = prev[i]
            up_left = prev[i - channels] if i >= channels else 0
            if filter_type == 0:
                value = line[i]
            elif filter_type == 1:
                value = line[i] + left
            elif filter_type == 2:
                value = line[i] + up
            elif filter_type == 3:
                value = line[i] + (left + up) // 2
            elif filter_type == 4:
                value = line[i] + _paeth(left, up, up_left)
            else:
                raise ValueError(f"{path}: unknown PNG filter {filter_type}")
            line[i] = value & 0xFF
        rows.append(line)
        prev = line

    pixels: List[Pixel] = []
    for line in rows:
        for x in range(width):
            base = x * channels
            if colour == 0:
                grey = line[base]
                pixels.append((grey, grey, grey))
            elif colour == 4:
                grey = line[base]
                pixels.append((grey, grey, grey))
            else:
                pixels.append((line[base], line[base + 1], line[base + 2]))
    return width, height, pixels


def load_image(path: str) -> Image:
    lowered = path.lower()
    if lowered.endswith(".bmp"):
        return _read_bmp(path)
    if lowered.endswith(".png"):
        return _read_png(path)
    raise ValueError(f"{path}: unsupported extension (use .bmp or .png)")


# ----------------------------------------------------------------------- metrics

def _max_err(a: Pixel, b: Pixel) -> int:
    return max(abs(a[0] - b[0]), abs(a[1] - b[1]), abs(a[2] - b[2]))


def _mean_abs(a: Pixel, b: Pixel) -> float:
    return (abs(a[0] - b[0]) + abs(a[1] - b[1]) + abs(a[2] - b[2])) / 3.0


def _luma(px: Pixel) -> float:
    return 0.299 * px[0] + 0.587 * px[1] + 0.114 * px[2]


def _shifted_mean_abs(a: Image, b: Image, dx: int, dy: int, step: int = 3) -> float:
    aw, ah, ap = a
    bw, bh, bp = b
    total, count = 0.0, 0
    for y in range(0, min(ah, bh), step):
        by = y + dy
        if not 0 <= by < bh:
            continue
        for x in range(0, min(aw, bw), step):
            bx = x + dx
            if not 0 <= bx < bw:
                continue
            total += _mean_abs(ap[y * aw + x], bp[by * bw + bx])
            count += 1
    return total / count if count else float("inf")


def find_alignment(a: Image, b: Image, radius: int) -> Tuple[int, int, float]:
    """Best (dx, dy) in [-radius, radius]^2 minimising mean absolute error."""
    best = (0, 0, _shifted_mean_abs(a, b, 0, 0))
    for dy in range(-radius, radius + 1):
        for dx in range(-radius, radius + 1):
            if dx == 0 and dy == 0:
                continue
            score = _shifted_mean_abs(a, b, dx, dy)
            if score < best[2]:
                best = (dx, dy, score)
    return best


def _interior(mask: List[bool], w: int, h: int) -> List[bool]:
    """Pixels that differ and are surrounded by differing pixels on all 8 sides.

    A 1-pixel mismatch (rasterisation tie on a shared edge) disappears; a real
    region mismatch survives. This is what separates "edges are 1 px off" from
    "this surface is wrong".
    """
    out = list(mask)
    for y in range(h):
        for x in range(w):
            if not mask[y * w + x]:
                continue
            for ny in (y - 1, y, y + 1):
                for nx in (x - 1, x, x + 1):
                    if 0 <= nx < w and 0 <= ny < h and not mask[ny * w + nx]:
                        out[y * w + x] = False
                        break
                if not out[y * w + x]:
                    break
    return out


def _ssim(a: Image, b: Image, block: int = 8) -> float:
    aw, ah, ap = a
    bw, bh, bp = b
    w, h = min(aw, bw), min(ah, bh)
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    scores: List[float] = []
    for by in range(0, h - block + 1, block):
        for bx in range(0, w - block + 1, block):
            la: List[float] = []
            lb: List[float] = []
            for y in range(by, by + block):
                for x in range(bx, bx + block):
                    la.append(_luma(ap[y * aw + x]))
                    lb.append(_luma(bp[y * bw + x]))
            n = len(la)
            ma = sum(la) / n
            mb = sum(lb) / n
            va = sum((v - ma) ** 2 for v in la) / n
            vb = sum((v - mb) ** 2 for v in lb) / n
            cov = sum((la[i] - ma) * (lb[i] - mb) for i in range(n)) / n
            scores.append(((2 * ma * mb + c1) * (2 * cov + c2)) / ((ma * ma + mb * mb + c1) * (va + vb + c2)))
    return sum(scores) / len(scores) if scores else 1.0


def _crop(a: Image, b: Image, dx: int, dy: int) -> Tuple[Image, Image]:
    """Crop both images to the region that overlaps once b is shifted by (dx, dy)."""
    aw, ah, ap = a
    bw, bh, bp = b
    x0, x1 = max(0, -dx), min(aw, bw - dx)
    y0, y1 = max(0, -dy), min(ah, bh - dy)
    if x1 <= x0 or y1 <= y0:
        raise ValueError("the two images do not overlap")
    cw, ch = x1 - x0, y1 - y0
    ca: List[Pixel] = []
    cb: List[Pixel] = []
    for y in range(y0, y1):
        for x in range(x0, x1):
            ca.append(ap[y * aw + x])
            cb.append(bp[(y + dy) * bw + (x + dx)])
    return (cw, ch, ca), (cw, ch, cb)


def compare(a: Image, b: Image, align: int = 0, edge: int = 1) -> dict:
    dx = dy = 0
    if align > 0:
        dx, dy, _ = find_alignment(a, b, align)

    a, b = _crop(a, b, dx, dy)
    w, h, ap = a
    _, _, bp = b

    total_abs = total_sq = yw_abs = 0.0
    max_errors: List[int] = []
    masks: List[bool] = []
    diff_pixels: List[Pixel] = []
    count = w * h

    for i in range(count):
        pa, pb = ap[i], bp[i]
        err_max = _max_err(pa, pb)
        max_errors.append(err_max)
        masks.append(err_max > 16)
        total_abs += _mean_abs(pa, pb)
        total_sq += (pa[0] - pb[0]) ** 2 + (pa[1] - pb[1]) ** 2 + (pa[2] - pb[2]) ** 2
        yw_abs += (abs(_luma(pa) - _luma(pb))
                   + 0.25 * (abs((pa[0] - pa[2]) - (pb[0] - pb[2])) + abs((pa[1] - pa[2]) - (pb[1] - pb[2]))))
        amplified = min(255, err_max * 4)
        diff_pixels.append((amplified, amplified, amplified))

    ordered = sorted(max_errors)
    p99 = ordered[min(len(ordered) - 1, int(0.99 * len(ordered)))]
    counted = _interior(masks, w, h) if edge > 0 else masks
    structural = sum(1 for m in counted if m) / count

    report = {
        "width": w,
        "height": h,
        "alignment": [dx, dy],
        "mae": round(total_abs / count, 4),
        "rmse": round((total_sq / (count * 3)) ** 0.5, 4),
        "p99": p99,
        "within_1": round(sum(1 for e in max_errors if e <= 1) / count, 5),
        "within_2": round(sum(1 for e in max_errors if e <= 2) / count, 5),
        "within_4": round(sum(1 for e in max_errors if e <= 4) / count, 5),
        "within_8": round(sum(1 for e in max_errors if e <= 8) / count, 5),
        "structural": round(structural, 6),
        "ssim": round(_ssim(a, b), 5),
        "yw_mae": round(yw_abs / count, 4),
    }
    return {"report": report, "diff": (w, h, diff_pixels)}


# ---------------------------------------------------------------------- reporting

def print_report(report: dict) -> None:
    print(f"size          {report['width']}x{report['height']}")
    print(f"alignment     dx={report['alignment'][0]} dy={report['alignment'][1]}")
    print(f"mae           {report['mae']:.3f}")
    print(f"rmse          {report['rmse']:.3f}")
    print(f"p99           {report['p99']}")
    for key in ("within_1", "within_2", "within_4", "within_8"):
        print(f"{key:<13} {report[key] * 100:.2f}%")
    print(f"structural    {report['structural'] * 100:.3f}% (1 px edges ignored)")
    print(f"ssim          {report['ssim']:.4f}")
    print(f"yw_mae        {report['yw_mae']:.3f}")


def selftest() -> int:
    """Build synthetic images and check the metrics against known answers."""
    w = h = 32

    def solid(colour: Pixel) -> Image:
        return w, h, [colour] * (w * h)

    def shifted(base: Image, dx: int, dy: int) -> Image:
        bw, bh, bp = base
        out = [(0, 0, 0)] * (w * h)
        for y in range(h):
            for x in range(w):
                sx, sy = x - dx, y - dy
                if 0 <= sx < bw and 0 <= sy < bh:
                    out[y * w + x] = bp[sy * bw + sx]
        return w, h, out

    blue = solid((10, 20, 200))
    same = compare(blue, blue)
    assert same["report"]["mae"] == 0.0, same["report"]
    assert same["report"]["within_1"] == 1.0
    assert same["report"]["structural"] == 0.0
    assert same["report"]["ssim"] == 1.0, same["report"]["ssim"]

    # One channel off by 4 everywhere: mae 4/3, all pixels within 4, none within 2.
    off = solid((14, 20, 200))
    delta = compare(blue, off)["report"]
    assert abs(delta["mae"] - 4 / 3) < 1e-3, delta
    assert delta["within_4"] == 1.0 and delta["within_2"] == 0.0, delta

    # A 4 px shift must be found by the alignment search and cancel out.
    checker = [(255, 255, 255) if (x // 4 + y // 4) % 2 else (0, 0, 0) for y in range(h) for x in range(w)]
    checker_img = (w, h, checker)
    moved = shifted(checker_img, 4, 0)
    aligned = compare(checker_img, moved, align=6)["report"]
    assert aligned["alignment"] == [4, 0], aligned["alignment"]
    assert aligned["mae"] == 0.0, aligned

    # A 16x16 black block on white: 25% of pixels differ, 19% are interior to the block.
    white = (w and [(255, 255, 255)] * (w * h))
    blocked = list(white)
    for y in range(8, 24):
        for x in range(8, 24):
            blocked[y * w + x] = (0, 0, 0)
    structural = compare((w, h, blocked), (w, h, white), edge=1)["report"]["structural"]
    assert 0.18 < structural < 0.20, structural
    raw = compare((w, h, blocked), (w, h, white), edge=0)["report"]["structural"]
    assert abs(raw - 0.25) < 1e-6, raw

    # A 1-pixel outline is not structural: the metric must ignore it.
    outline = list(white)
    for i in range(w):
        outline[i] = (0, 0, 0)
        outline[(h - 1) * w + i] = (0, 0, 0)
    edge_only = compare((w, h, outline), (w, h, white), edge=1)["report"]["structural"]
    assert edge_only == 0.0, edge_only

    # File round-trip: the BMP writer/reader must agree with itself.
    import tempfile, os
    with tempfile.TemporaryDirectory() as tmp:
        bmp_path = os.path.join(tmp, "a.bmp")
        _write_bmp(bmp_path, (w, h, blocked))
        reloaded = _read_bmp(bmp_path)
        assert reloaded[0] == w and reloaded[1] == h
        assert reloaded[2] == blocked, "BMP round-trip lost pixels"

        # Minimal PNG writer (filter 0, RGB) to exercise the decoder.
        def write_png(path: str, img: Image) -> None:
            iw, ih, ipx = img
            raw = bytearray()
            for y in range(ih):
                raw.append(0)
                for x in range(iw):
                    raw.extend(bytes(ipx[y * iw + x]))
            def chunk(kind: bytes, payload: bytes) -> bytes:
                return (struct.pack(">I", len(payload)) + kind + payload
                        + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))
            ihdr = struct.pack(">IIBBBBB", iw, ih, 8, 2, 0, 0, 0)
            with open(path, "wb") as handle:
                handle.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr)
                             + chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b""))

        png_path = os.path.join(tmp, "a.png")
        write_png(png_path, (w, h, blocked))
        from_png = _read_png(png_path)
        assert from_png[2] == blocked, "PNG decode lost pixels"

        # And the CLI end-to-end, including the JSON report.
        report_path = os.path.join(tmp, "r.json")
        assert main(["frame_diff.py", bmp_path, png_path, "--json", report_path]) == 0
        with open(report_path, encoding="utf-8") as handle:
            written = json.load(handle)
        assert written["mae"] == 0.0 and written["ssim"] == 1.0, written

    print("frame_diff selftest OK")
    return 0


def main(argv: Sequence[str]) -> int:
    args = list(argv[1:])
    if "--selftest" in args:
        return selftest()

    positional: List[str] = []
    align, edge, json_path, diff_path = 0, 1, None, None
    index = 0
    while index < len(args):
        arg = args[index]
        if arg in ("--align", "--edge", "--json", "--diff"):
            if index + 1 >= len(args):
                print(f"frame_diff: {arg} needs a value", file=sys.stderr)
                return 1
            value = args[index + 1]
            if arg == "--align":
                align = int(value)
            elif arg == "--edge":
                edge = int(value)
            elif arg == "--json":
                json_path = value
            else:
                diff_path = value
            index += 2
        else:
            positional.append(arg)
            index += 1

    if len(positional) != 2:
        print(__doc__)
        return 1

    result = compare(load_image(positional[0]), load_image(positional[1]), align=align, edge=edge)
    print_report(result["report"])
    if json_path:
        with open(json_path, "w", encoding="utf-8") as handle:
            json.dump(result["report"], handle, indent=2)
            handle.write("\n")
        print(f"json          {json_path}")
    if diff_path:
        _write_bmp(diff_path, result["diff"])
        print(f"diff          {diff_path}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main(sys.argv))
    except (ValueError, OSError) as exc:
        print(f"frame_diff: {exc}", file=sys.stderr)
        raise SystemExit(1)
