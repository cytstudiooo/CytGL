#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
"""
mkbmp.py - bake PNG assets into C tables for CytGL's cgl_image module
===================================================================

Why this exists
---------------
The framework has no image assets and nowhere to put them: a 320x172 RGB565
screen is 110 KB and the reference MCU has 32 KB of RAM for everything. So an
asset is **flash-resident, `static const`, and decoded one pixel at a time** by
``cgl_image_draw()``. This script is the offline half of that contract -- it is
where every lossy decision gets made, on a PC, once, instead of on an MCU that
cannot afford to be the place where they are made.

It is ``mkfont.py`` and ``mklogo.py`` with a PNG decoder bolted on, and it keeps
their house rules:

  * **standard library only.** ``mkfont.py`` parses a TTF by hand and
    ``mklogo.py`` rasterises one; neither imports a third-party package. A
    framework whose README says "no heap, no libm, no printf" does not want its
    asset pipeline to need Pillow either. ``zlib`` and ``struct`` ship with
    Python, so a PNG decodes in about eighty lines.
  * **the output is a header, not a translation unit** (like ``logo_bitmap.h``),
    so an application can include it without adding a file to a build script --
    which matters here, because this repository's firmware build collects sources
    from **directory lists** and a file that is not in the list simply never gets
    compiled.
  * **the generator line goes in the file**, so the header says what it was made
    from and the reader does not have to guess.

The formats
-----------
``--format`` picks one of the four storage shapes ``cgl_image`` understands. They
are not four spellings of the same thing; each has a genuinely different inner
loop in the rasteriser, which is why they are four enum values rather than a
``bpp`` field:

============  =========  =====================================================
format        bytes/px   what the inner loop does
============  =========  =====================================================
``rgb565``    2          store the pixel (skip it if it equals the colour key)
``cov8``      1          ``blend(dst, ink, cov)``, skip when cov == 0
``pal8``      1          store ``palette[index]``, skip index ``key``
``mask1``     1/8        store ``ink`` where the bit is set
============  =========  =====================================================

``cov8`` is the interesting one for artwork: it turns a greyscale drawing into
an **8-bit coverage mask plus one ink colour supplied at run time by the
widget**. One baked table then serves a white sprite on black, an amber sprite
on dark, or a dimmed sprite in a disabled row -- which is exactly what
``cgl_icon`` does, except that ``cov8`` keeps the antialiased edges a 1-bit
mask has to throw away.

Sizing
------
Bake at the **displayed** size, not the source size. ``--scale N`` box-averages
an N x N block, and that is the single biggest lever on flash size in this whole
tool: an 80x80 source shown at 40x40 is four times smaller as ``cov8`` than the
same art baked at its native resolution. Scaling is **integer only**, because the
rasteriser is integer only (``cgl_icon`` is the same contract) -- a fractional
scale would make this tool and the firmware disagree about what a pixel is.

Colour and transparency
-----------------------
The firmware blends in RGB565 through exactly one function,
``cgl_color_blend_q8()``, so this tool quantises to RGB565 **before** deciding
anything else. Doing it the other way round (decide transparency, then quantise)
is how an edge pixel ends up one level away from the key colour and acquires a
one-pixel halo.

``--key RRGGBB`` marks exactly one RGB565 colour as "leave the destination
alone" -- the colour-key trick every 1980s LCD controller had, and the cheapest
transparency that costs **zero bytes per pixel**. ``--cov-from`` picks how a
``cov8`` table gets its coverage: ``alpha`` (the PNG's own alpha channel),
``luma`` (perceptual, for the white-line-on-black drawings), or ``none``
(always opaque).

Ordered dithering
-----------------
An RGB565 panel has 32/64/32 levels per channel, so a smooth ramp that spans a
handful of them comes out as flat bands -- the same reason
``CGL_CFG_GRADIENT_DITHER`` exists on the firmware side. ``--dither`` applies
the **same 4x4 Bayer matrix with the same rule** (a value landing exactly on a
level is untouched, because the comparison is ``residue > threshold`` and an exact
level has residue 0), so an asset that bakes dithered and a widget that bakes
live agree.

Usage
-----
::

    # one image, tinted sprite, baked at half size
    python tools/mkbmp.py --in logo.png --format cov8 --cov-from luma \
                          --scale 2 --name logo --out App/logo.h

    # a 14 frame animation strip, plus a preview to look at
    python tools/mkbmp.py --in "frames/*.png" --strip --format cov8 \
                          --cov-from luma --name astro --preview build/astro.ppm \
                          --out App/astro.h

    # a 4x4 atlas of coloured icons, with one colour keyed out
    python tools/mkbmp.py --in "icons/*.png" --atlas 4x4 --format pal8 \
                          --key ff00ff --name icons --out App/icons.h
"""

from __future__ import annotations

import argparse
import glob as globmod
import os
import re
import struct
import sys
import zlib

# --------------------------------------------------------------------------
# The 4x4 Bayer matrix, identical to the one in src/core/cgl_gradient.c
# (grad__pack), as a **threshold in 1/256 of a level**: 0 means "always step up",
# 255 means "never step up" -- so a threshold of 255 degenerates to plain
# truncation, which is what CGL_CFG_GRADIENT_DITHER=0 is documented to be.
#
# The comparison is `residue > threshold` with the residue scaled to 0..255, so a
# value that lands **exactly** on a level has residue 0 and is bit-identical to
# the undithered answer whatever the threshold is. That is the property that makes
# it safe at all: flat areas and both ends of a ramp cannot start to shimmer.
# --------------------------------------------------------------------------
BAYER4 = tuple(v * 17 for v in (
     0,  8,  2, 10,
    12,  4, 14,  6,
     3, 11,  1,  9,
    15,  7, 13,  5,
))


# ==========================================================================
# PNG decoding (standard library only)
# ==========================================================================

class PngError(Exception):
    """A PNG this decoder will not handle, with the reason."""


def _paeth(a: int, b: int, c: int) -> int:
    """The PNG Paeth predictor. Exactly the spec's function, in integers."""
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def _unfilter(raw: bytes, w: int, h: int, bpp: int, stride: int) -> list:
    """Reverse the per-row filters into plain scanlines."""
    out = []
    prev = bytearray(stride)
    pos = 0
    for _ in range(h):
        ft = raw[pos]
        pos += 1
        line = bytearray(raw[pos:pos + stride])
        pos += stride
        if ft == 0:
            pass
        elif ft == 1:  # Sub
            for i in range(bpp, stride):
                line[i] = (line[i] + line[i - bpp]) & 0xFF
        elif ft == 2:  # Up
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif ft == 3:  # Average
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif ft == 4:  # Paeth
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                c = prev[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + _paeth(a, prev[i], c)) & 0xFF
        else:
            raise PngError("unknown PNG row filter %d" % ft)
        out.append(line)
        prev = line
    if pos != len(raw):
        raise PngError("IDAT stream is longer than the image needs")
    return out


def _scale8(v: int, depth: int) -> int:
    """Widen a sample of `depth` bits to 0..255 (16 bit inputs arrive pre-truncated)."""
    if depth in (8, 16):
        return v
    return (v * 255) // ((1 << depth) - 1)


def read_png(path: str):
    """Decode a PNG into (w, h, scanlines of RGBA tuples).

    Supports colour types 0/2/3/4/6 at bit depth 8 (and 16, truncated to 8 bits
    per channel -- the framework has no use for the extra precision) and the
    greyscale/palette types at 1/2/4 bits.

    Interlaced (Adam7) PNGs are **refused** rather than half-supported: a decoder
    that quietly returns the wrong picture is worse than one that says no.
    """
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise PngError("%s: not a PNG" % path)

    pos = 8
    idat = bytearray()
    w = h = depth = ctype = interlace = 0
    palette = []
    trns = b""

    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos:pos + 4])
        ctag = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctag == b"IHDR":
            w, h, depth, ctype, _comp, _filt, interlace = struct.unpack(">IIBBBBB", chunk)
        elif ctag == b"PLTE":
            palette = [tuple(chunk[i:i + 3]) for i in range(0, len(chunk), 3)]
        elif ctag == b"tRNS":
            trns = chunk
        elif ctag == b"IDAT":
            idat += chunk
        elif ctag == b"IEND":
            break

    if interlace != 0:
        raise PngError("%s: interlaced (Adam7) PNGs are not supported; "
                       "re-save it non-interlaced" % path)
    if w == 0 or h == 0:
        raise PngError("%s: zero-sized image" % path)
    if depth not in (1, 2, 4, 8, 16):
        raise PngError("%s: unsupported bit depth %d" % (path, depth))

    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    stride = (w * channels * depth + 7) // 8
    bpp = max(1, channels * depth // 8)
    lines = _unfilter(zlib.decompress(bytes(idat)), w, h, bpp, stride)

    scanlines = []
    for line in lines:
        # Expand sub-byte samples to one value per pixel channel.
        samples = []
        if depth == 16:
            for x in range(w * channels):
                samples.append(line[x * 2])          # keep the high byte only
        elif depth == 8:
            samples = list(line[:w * channels])
        else:
            mask = (1 << depth) - 1
            per_byte = 8 // depth
            for i in range(w * channels):
                byte = line[i // per_byte]
                shift = 8 - depth * (i % per_byte + 1)
                samples.append((byte >> shift) & mask)

        row = []
        for x in range(w):
            base = x * channels
            if ctype == 0:                                  # greyscale
                g = _scale8(samples[base], depth)
                row.append((g, g, g, 255))
            elif ctype == 2:                                # RGB
                row.append((_scale8(samples[base], depth),
                            _scale8(samples[base + 1], depth),
                            _scale8(samples[base + 2], depth), 255))
            elif ctype == 3:                                # palette
                idx = samples[base]
                if idx >= len(palette):
                    raise PngError("%s: palette index %d out of range" % (path, idx))
                r, g, b = palette[idx]
                row.append((r, g, b, trns[idx] if idx < len(trns) else 255))
            elif ctype == 4:                                # grey + alpha
                g = _scale8(samples[base], depth)
                row.append((g, g, g, _scale8(samples[base + 1], depth)))
            else:                                           # RGBA
                row.append((_scale8(samples[base], depth),
                            _scale8(samples[base + 1], depth),
                            _scale8(samples[base + 2], depth),
                            _scale8(samples[base + 3], depth)))
        scanlines.append(row)

    return w, h, scanlines


# ==========================================================================
# RGB565 -- the firmware's only pixel format
# ==========================================================================

def to_rgb565(r: int, g: int, b: int, x: int, y: int, dither: bool = False) -> int:
    """One RGBA pixel -> the RGB565 word the firmware will store.

    The channel masks are **the framework's own** (CGL_RGB565 in cgl_types.h):
    red and blue keep 5 bits with a quantum of 8, green keeps 6 with a quantum
    of 4. Quantising to anything else here would produce an asset the firmware
    cannot reproduce exactly, and an image gradient that does not match the same
    gradient drawn live.

    With `dither`, the part of the value truncation throws away is compared
    against the 4x4 threshold (see BAYER4) and may step **up** by one level. The
    threshold is indexed by the **absolute pixel** of the output grid, so the
    pattern is a pure function of position -- the same reason the firmware's
    gradient dither cannot be error-diffused (see CGL_CFG_GRADIENT_DITHER).
    """
    t = BAYER4[(y & 3) * 4 + (x & 3)] if dither else 256

    def chan(v: int, quantum: int) -> int:
        top = v & ~(quantum - 1)          # the grid the panel can actually show
        residue = ((v - top) * 255) // quantum
        if residue > t:
            top += quantum
        return top

    return (chan(r, 8) << 8) | (chan(g, 4) << 3) | (chan(b, 8) >> 3)


def luma(r: int, g: int, b: int) -> int:
    """ITU-R BT.601 luma in 0..255 -- the `--cov-from luma` weight."""
    return (r * 299 + g * 587 + b * 114) // 1000


# ==========================================================================
# Resampling: integer, box average down / nearest up
# ==========================================================================

def flatten(scanlines: list) -> list:
    """A scanline list -> one flat row-major pixel list.

    Needed because the pipeline has two producers and they must not disagree:
    ``read_png`` hands back scanlines, ``resample`` hands back a flat list, and
    the encoder indexes ``rows[y * w + x]``. Without this the no-scaling path
    quietly feeds the encoder the wrong shape.
    """
    return [px for line in scanlines for px in line]


def resample(w: int, h: int, scanlines: list, fw: int, fh: int) -> list:
    """Resample to fw x fh, box-averaging each fw x fh block of source pixels.

    Downscale averages **every** source pixel in the block, which is the only
    honest way to throw information away: nearest-neighbour downscaling of an
    80x80 drawing to 40x40 drops every other pixel and turns a soft edge into a
    dotted one. Upscaling (fw > w) cannot average, so it replicates.

    Alpha is averaged like any other channel and the result is **clamped** to
    0..255, because a fractional sum can overshoot and an alpha of 256 would
    index one past the end of a coverage table.
    """
    out = []
    for dy in range(fh):
        y0 = (dy * h) // fh
        y1 = max(y0 + 1, ((dy + 1) * h) // fh)
        for dx in range(fw):
            x0 = (dx * w) // fw
            x1 = max(x0 + 1, ((dx + 1) * w) // fw)
            ar = ag = ab = aa = n = 0
            for yy in range(y0, y1):
                line = scanlines[yy]
                for xx in range(x0, x1):
                    pr, pg, pb, pa = line[xx]
                    ar += pr
                    ag += pg
                    ab += pb
                    aa += pa
                    n += 1
            out.append((ar // n, ag // n, ab // n, min(255, aa // n)))
    return out


# ==========================================================================
# Encoding
# ==========================================================================

def encode(fmt: str, w: int, h: int, rows: list, opts):
    """Return (data, palette, has_key, key) for one already-flat pixel buffer.

    ``rows`` is row-major and already resampled to w x h. ``palette`` is empty
    for every format except pal8.
    """
    dither = opts.dither

    if fmt == "rgb565":
        out = bytearray()
        for y in range(h):
            for x in range(w):
                r, g, b, _a = rows[y * w + x]
                v = to_rgb565(r, g, b, x, y, dither)
                out.append((v >> 8) & 0xFF)
                out.append(v & 0xFF)
        key = opts.key565 if opts.key565 >= 0 else 0
        return bytes(out), [], (1 if opts.key565 >= 0 else 0), key

    if fmt == "cov8":
        out = bytearray()
        for y in range(h):
            for x in range(w):
                r, g, b, a = rows[y * w + x]
                if opts.cov_from == "alpha":
                    c = a
                elif opts.cov_from == "luma":
                    c = luma(r, g, b)
                else:
                    c = 255
                out.append(c)
        return bytes(out), [], 0, 0

    if fmt == "mask1":
        bpr = (w + 7) // 8
        out = bytearray(bpr * h)
        for y in range(h):
            for x in range(w):
                r, g, b, a = rows[y * w + x]
                on = (a >= opts.mask_threshold) if opts.cov_from == "alpha" \
                    else (luma(r, g, b) >= opts.mask_threshold)
                if on:
                    # **The font's convention, bit for bit** (cgl_icon.h):
                    # byte = row * bpr + x/8, bit 0 = left-most pixel.
                    out[y * bpr + (x >> 3)] |= 1 << (x & 7)
        return bytes(out), [], 0, 0

    if fmt == "pal8":
        # Build the palette by exact RGB565 value: two source pixels that land on
        # the same panel colour share one index, which is the whole point of
        # quantising first.
        #
        # `key` is a **palette index** here (0), not a colour -- the firmware's
        # transparent test is "index == key", and the rasteriser's inner loop is
        # already a table lookup, so one more compare against a register is free.
        # Index 0 is only given up for transparency when there is something to be
        # transparent *about*: an explicit --key reserves it, otherwise fully
        # transparent source pixels take it. With neither, index 0 is an ordinary
        # colour and `has_key` stays 0 -- losing one of 256 entries to a rule that
        # never fires would be a silent 0.4 % of the palette.
        key565 = opts.key565
        table = {}
        pal = []
        indices = bytearray()
        for y in range(h):
            for x in range(w):
                r, g, b, a = rows[y * w + x]
                if (a < 255) and (key565 < 0) and (opts.cov_from == "alpha"):
                    # Fully transparent source pixels take index 0 and are skipped.
                    if not pal:
                        pal.append(0)          # a palette always needs entry 0
                    indices.append(0)
                    continue
                v = to_rgb565(r, g, b, x, y, dither)
                if (key565 >= 0) and (v == key565):
                    if not pal:
                        pal.append(key565)     # reserve index 0 for the key
                    indices.append(0)
                    continue
                idx = table.get(v)
                if idx is None:
                    if len(pal) + 1 > opts.palette:
                        raise SystemExit(
                            "error: more than %d colours in this image; "
                            "raise --palette or pick --format rgb565" % opts.palette)
                    idx = len(pal)
                    table[v] = idx
                    pal.append(v)
                indices.append(idx)
        if len(pal) == 0:
            pal.append(0)
        out = bytearray()
        for v in pal:
            out.append((v >> 8) & 0xFF)
            out.append(v & 0xFF)
        return bytes(indices), pal, 1, 0

    raise SystemExit("error: unknown format %s" % fmt)


# ==========================================================================
# Output
# ==========================================================================

def c_array(name: str, data: bytes, per_line: int = 16) -> str:
    lines = []
    for i in range(0, len(data), per_line):
        chunk = data[i:i + per_line]
        lines.append("    " + ",".join("0x%02X" % b for b in chunk) + ",")
    return "static const uint8_t %s[%d] = {\n%s\n};" % (name, len(data),
                                                         "\n".join(lines))


def write_preview(path: str, w: int, h: int, rows: list) -> None:
    """A binary PPM, so the asset can be looked at without flashing anything.

    This is the same format `tests/test_image_out.c` writes and
    `tools/ppm2gif.py` reads, so a preview and a test dump are the same file.
    """
    with open(path, "wb") as f:
        f.write(("P6\n%d %d\n255\n" % (w, h)).encode())
        for r, g, b, _a in rows:
            f.write(bytes((r, g, b)))


def c_ident(s: str) -> str:
    return re.sub(r"[^A-Za-z0-9_]", "_", s).lower()


def main() -> int:
    p = argparse.ArgumentParser(
        description="Bake PNG assets into C tables for CytGL's cgl_image module")
    p.add_argument("--in", dest="inputs", nargs="+", required=True,
                   help="PNG file(s); a quoted glob is expanded by this script")
    p.add_argument("--format", default="cov8",
                   choices=["rgb565", "cov8", "pal8", "mask1"])
    p.add_argument("--name", default="img",
                   help="symbol prefix, e.g. astro -> astro_data / astro_img")
    p.add_argument("--out", required=True, help="output header path")
    p.add_argument("--scale", type=int, default=1,
                   help="integer downscale factor (box average), e.g. 2 = half size")
    p.add_argument("--size", default=None,
                   help="explicit target WxH (overrides --scale when given)")
    p.add_argument("--atlas", default=None,
                   help="pack the inputs into a CxR grid (e.g. 4x4)")
    p.add_argument("--strip", action="store_true",
                   help="pack the inputs into one horizontal strip")
    p.add_argument("--cov-from", default="luma", choices=["alpha", "luma", "none"],
                   help="how cov8/mask1 derive coverage (default: luma)")
    p.add_argument("--key", default=None,
                   help="RRGGBB colour to treat as fully transparent")
    p.add_argument("--palette", type=int, default=256,
                   help="maximum palette entries for --format pal8")
    p.add_argument("--mask-threshold", type=int, default=128,
                   help="coverage at which a mask1 bit is set (default: 128)")
    p.add_argument("--dither", action="store_true",
                   help="4x4 ordered dither on the RGB565 quantisation "
                        "(same matrix and rule as CGL_CFG_GRADIENT_DITHER)")
    p.add_argument("--preview", default=None, help="also write a binary PPM preview")
    opts = p.parse_args()

    if opts.scale < 1:
        raise SystemExit("error: --scale must be >= 1 (scaling is integer only)")
    if not (2 <= opts.palette <= 256):
        raise SystemExit("error: --palette must be 2..256")

    # Resolved **before** anything is encoded: the encoder compares quantised
    # pixels against it, so it has to exist by the time encode() runs. Deciding
    # transparency after quantising is how an edge pixel ends up one level away
    # from the key and picks up a one-pixel halo.
    opts.key565 = (int(opts.key, 16) & 0xFFFF) if opts.key is not None else -1

    files = []
    for pattern in opts.inputs:
        hits = sorted(f for f in globmod.glob(pattern)
                      if os.path.isfile(f) and f.lower().endswith(".png"))
        if not hits:
            raise SystemExit("error: no PNG matched %r" % pattern)
        files.extend(hits)

    frames = []
    for path in files:
        w, h, scan = read_png(path)
        frames.append((os.path.basename(path), w, h, scan))

    # --- one geometry for the whole asset: a grid/strip must be uniform -------
    fw = frames[0][1] // opts.scale
    fh = frames[0][2] // opts.scale
    if opts.size:
        m = re.match(r"^(\d+)[xX](\d+)$", opts.size)
        if not m:
            raise SystemExit("error: --size wants WxH, e.g. 64x64")
        fw, fh = int(m.group(1)), int(m.group(2))
    for name, w, h, _scan in frames:
        if (w // opts.scale) != fw or (h // opts.scale) != fh:
            raise SystemExit(
                "error: %s is %dx%d but the first input scales to %dx%d; "
                "an atlas/strip needs every cell the same size"
                % (name, w, h, fw, fh))

    small = []
    for name, w, h, scan in frames:
        small.append(flatten(scan) if (w, h) == (fw, fh)
                     else resample(w, h, scan, fw, fh))

    n = len(small)
    if opts.atlas:
        m = re.match(r"^(\d+)[xX](\d+)$", opts.atlas)
        if not m:
            raise SystemExit("error: --atlas wants CxR, e.g. 4x4")
        cols, rws = int(m.group(1)), int(m.group(2))
        if cols * rws < n:
            raise SystemExit("error: --atlas %dx%d holds %d cells, got %d inputs"
                             % (cols, rws, cols * rws, n))
    elif opts.strip:
        cols, rws = n, 1
    else:
        if n != 1:
            raise SystemExit("error: several inputs need --atlas or --strip")
        cols, rws = 1, 1

    aw, ah = fw * cols, fh * rws

    # --- flatten the grid into one row-major buffer --------------------------
    canvas = [(0, 0, 0, 0)] * (aw * ah)
    for i, rows in enumerate(small):
        cx, cy = (i % cols) * fw, (i // cols) * fh
        for y in range(fh):
            base = (cy + y) * aw + cx
            canvas[base:base + fw] = rows[y * fw:(y + 1) * fw]

    data, palette, has_key, key = encode(opts.format, aw, ah, canvas, opts)

    # --- emit ----------------------------------------------------------------
    name = c_ident(opts.name)
    guard = "%s_BITMAP_H" % name.upper()
    fmt_const = {"rgb565": "CGL_IMG_RGB565", "cov8": "CGL_IMG_COV8",
                 "pal8": "CGL_IMG_PAL8", "mask1": "CGL_IMG_MASK1"}[opts.format]
    # The asset type is **cgl_img_t**; `cgl_image_t` is the *widget* that draws one
    # (the same split as cgl_icon_mask_t / cgl_icon_t).

    bpr = (aw + 7) // 8 if opts.format == "mask1" else 0
    if opts.format == "pal8":
        # Emitted through CGL_RGB565 so the palette is written the way every other
        # colour in this repository is, and so a reader sees the channel values
        # rather than a hex blob. The 5/6/5 words are widened back to 8 bits
        # (r5*8, g6*4, b5*8), which round-trips exactly: the low bits CGL_RGB565
        # drops are zero in the word being widened.
        pal_src = []
        for i in range(0, len(palette), 4):
            pal_src.append("    " + ",".join(
                "CGL_RGB565(0x%02X, 0x%02X, 0x%02X)"
                % ((w2 & 0xF800) >> 3, (w2 & 0x07E0) << 2, (w2 & 0x001F) << 3)
                for w2 in palette[i:i + 4]) + ",")
        pal_txt = ("static const cgl_color_t %s_palette[%d] = {\n%s\n};"
                   % (name, len(palette), "\n".join(pal_src)))
    else:
        pal_txt = ""

    src_list = ", ".join(f for f, _w, _h, _s in frames)
    lines = [
        "// SPDX-License-Identifier: Apache-2.0",
        "// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>",
        "/**",
        "  ******************************************************************************",
        "  * @file    %s" % os.path.basename(opts.out),
        "  * @brief   Image asset - auto generated by tools/mkbmp.py. Do not edit.",
        "  *",
        "  *  Source : %s" % src_list,
        "  *  Grid   : %d x %d px (%d x %d cells of %d x %d)%s"
        % (aw, ah, cols, rws, fw, fh, (", %d frame(s)" % n) if n > 1 else ""),
        "  *  Format : %s  (%d bytes%s%s)"
        % (opts.format, len(data),
           (", palette %d" % len(palette)) if opts.format == "pal8" else "",
           (", row bytes %d" % bpr) if opts.format == "mask1" else ""),
        "  *  Scale  : --scale %d%s, --cov-from %s"
        % (opts.scale, (" / --size %s" % opts.size) if opts.size else "",
           opts.cov_from),
        "  *          --dither: yes" if opts.dither else "  *          --dither: no",
        "  *",
        "  *  Storage: row major, `stride` pixels per row. mask1 uses the **font's**",
        "  *          bit order, bit for bit (cgl_icon.h): byte = row*bpr + x/8, bit 0",
        "  *          = the left-most pixel.",
        "  *  Regenerate: %s %s" % (sys.argv[0], " ".join(sys.argv[1:])),
        "  ******************************************************************************",
        "  */",
        "#ifndef %s" % guard,
        "#define %s" % guard,
        "",
        "#include <cytgl/cgl_image.h>",
        "",
    ]
    if pal_txt:
        lines.append(pal_txt)
        lines.append("")
    lines.append(c_array("%s_data" % name, data))
    lines.append("")
    lines.append("static const cgl_img_t %s_img = {" % name)
    lines.append("    .w       = %d," % aw)
    lines.append("    .h       = %d," % ah)
    lines.append("    .stride  = %d," % aw)
    lines.append("    .bytes   = %d," % len(data))
    lines.append("    .fmt     = %s," % fmt_const)
    lines.append("    .n_pal   = %d," % len(palette))
    lines.append("    .has_key = %d," % has_key)
    lines.append("    .key     = 0x%04X," % key)
    lines.append("    .data    = %s_data," % name)
    lines.append("    .pal     = %s_palette," % name if opts.format == "pal8"
                 else "    .pal     = NULL,")
    lines.append("};")
    lines.append("")
    lines.append("#endif /* %s */" % guard)
    lines.append("")

    with open(opts.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))

    if opts.preview:
        write_preview(opts.preview, aw, ah, canvas)

    extra = (", palette %d" % len(palette)) if opts.format == "pal8" else ""
    print("%s: %dx%d %s %d B%s" % (opts.out, aw, ah, opts.format, len(data), extra))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())