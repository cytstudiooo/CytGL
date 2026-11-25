#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>

"""
mkfont.py - generate the UI framework's bitmap font tables (UI/cgl_font_data.c)

Rasterises a freely redistributable TrueType font into fixed-cell bitmap glyphs
and writes exactly the format `src/core/cgl_font.c` reads:

    byte index = row * bytes_per_row + (column / 8)
    bit  index = column % 8        (bit0 = leftmost pixel, i.e. LSB on the left)

The default font is DejaVu Sans Mono (Bitstream Vera license, redistribution and
modified derivatives allowed), installed locally together with matplotlib, and
the script finds it automatically; --font picks a different one.

Usage
-----
    # generate both 8x16 and 12x24 (default output UI/cgl_font_data.c)
    python tools/mkfont.py

    # generate 8x16 only, with another font and a custom threshold
    python tools/mkfont.py --sizes 8x16 --font C:/path/to/some-mono.ttf --threshold 45

    # preview without writing any file
    python tools/mkfont.py --dry-run

NOTE: the font license
----
The rasterised bitmap is a derivative work of the font, so the original font's
license notice must ship with the source. The script copies the full license to
--license-out (default licenses/LICENSE_DEJAVU.txt) and states the provenance in the
header of the generated file. If you switch to another font, check for yourself
that its license allows redistribution."""

import argparse
import os
import re
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")
except (AttributeError, ValueError):
    pass

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:  # pragma: no cover
    sys.stderr.write("Pillow is required: pip install pillow\n")
    raise SystemExit(2)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

FIRST_CHAR = 0x20
LAST_CHAR = 0x7E
GLYPH_COUNT = LAST_CHAR - FIRST_CHAR + 1

# DejaVu Sans Mono font metrics (em normalised); used to derive a suitable render size
ADVANCE_EM = 0.60205
ASCENT_EM = 0.75970
DESCENT_EM = 0.24020

SUPERSAMPLE = 4  # Render large first, then downsample by area averaging, so thin strokes do not break up


def find_font(explicit):
    if explicit:
        if not os.path.exists(explicit):
            raise SystemExit("font not found: %s" % explicit)
        return explicit
    cands = []
    try:
        import matplotlib
        d = os.path.join(os.path.dirname(matplotlib.__file__), "mpl-data", "fonts", "ttf")
        cands += [os.path.join(d, n) for n in
                  ("DejaVuSansMono.ttf", "DejaVuSansMono-Bold.ttf")]
    except ImportError:
        pass
    cands += [
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "C:/Windows/Fonts/DejaVuSansMono.ttf",
    ]
    for p in cands:
        if os.path.exists(p):
            return p
    raise SystemExit("DejaVu Sans Mono not found; use --font to point at a freely redistributable monospace font")


def find_license(font_path):
    """Look for the license file next to the font (matplotlib keeps LICENSE_DEJAVU in the same directory)."""
    d = os.path.dirname(font_path)
    for name in ("LICENSE_DEJAVU", "LICENSE", "LICENSE.txt", "COPYING"):
        p = os.path.join(d, name)
        if os.path.exists(p):
            return p
    return None


def pick_em(cell_w, cell_h):
    """Pick a render size at which both the advance width and the height fit inside the cell."""
    em = min(cell_w / ADVANCE_EM, cell_h / (ASCENT_EM + DESCENT_EM))
    em = int(em)
    while em > 4:
        f = ImageFont.truetype(FONT_PATH, em)
        adv = f.getlength("M")
        asc, desc = f.getmetrics()
        if adv <= cell_w and (asc + desc) <= cell_h:
            return em
        em -= 1
    return em


def render_glyph_big(ch, cell_w, cell_h, em, pad=0, own_advance=False):
    """The supersampled image `render_glyph` downsamples.

    Kept separate because the digit face crops it to the ink **before** the area
    average: cropping the supersampled image keeps the partial coverage at the new
    edge, while cropping the already-averaged one would lose it.
    """
    big = SUPERSAMPLE
    font = ImageFont.truetype(FONT_PATH, em * big)
    adv = font.getlength(ch) if own_advance else font.getlength("M")
    asc, desc = font.getmetrics()

    img = Image.new("L", ((cell_w + 2 * pad) * big, (cell_h + 2 * pad) * big), 0)
    d = ImageDraw.Draw(img)
    # Everything is computed in "upscaled" coordinates: centre the ascender+descender em box vertically in the cell
    x = pad * big + (cell_w * big - adv) / 2.0
    y = pad * big + (cell_h * big - (asc + desc)) // 2
    d.text((x, y), ch, font=font, fill=255)
    return img


def render_glyph(ch, cell_w, cell_h, em, pad=0, own_advance=False):
    """Render one character -> a (cell_w + 2*pad) x (cell_h + 2*pad) coverage matrix.

    `pad` exists for the digit face's em search: with pad = 0 anything larger than the
    cell is silently **clipped**, and a clipped glyph reports an ink box that fits the
    cell perfectly -- so the search happily picks an em far too large and emits a
    sliced digit. With a pad the overflow is visible and can be rejected.

    `own_advance` centres the glyph on **its own** advance instead of on the `M` of
    the font. The ASCII faces are centred on `M` because they are monospaced and every
    cell must line up; a proportional digit face centred on `M` lands off-centre by
    `(adv_M - adv_digit) / 2` -- about 7 px at em 60, which pushed the digits out of
    the cell on the left while the right third stayed empty.
    """
    return render_glyph_big(ch, cell_w, cell_h, em, pad, own_advance).resize(
        (cell_w + 2 * pad, cell_h + 2 * pad), Image.BOX).load()


def build_face(cell_w, cell_h, threshold):
    em = pick_em(cell_w, cell_h)
    if em < 6:
        raise SystemExit("cell %dx%d is too small to lay out" % (cell_w, cell_h))

    row_bytes = (cell_w + 7) // 8
    glyphs = []
    for code in range(FIRST_CHAR, LAST_CHAR + 1):
        ch = chr(code)
        if ch == " ":
            glyphs.append(bytes(row_bytes * cell_h))
            continue
        px = render_glyph(ch, cell_w, cell_h, em)
        buf = bytearray(row_bytes * cell_h)
        for y in range(cell_h):
            for x in range(cell_w):
                if px[x, y] >= threshold:
                    buf[y * row_bytes + (x >> 3)] |= (1 << (x & 7))   # LSB = left
        glyphs.append(bytes(buf))
    return em, row_bytes, glyphs


"""----------------------------------------------------------------------------
A DIGIT FACE -- the ten digits and the colon, at the size they are displayed

Why this exists next to the ASCII faces above: a page that *magnifies* a 12x24 cell
(the split-flap clock does, by 3x) shows a 12x24 picture stretched over 36x72 --
every glyph row is drawn three times, so a curve or a diagonal steps in three-pixel
stairs and the digit has fewer than a dozen distinct rows to describe it.
Rasterising the same font at the display size instead removes the magnification
entirely: the same area then carries two to three times as many distinct rows.

The cell is fitted to the **ink** (this mode is always tight), not to the em box: a
text face spends 30..40 % of its cell on leading, which a clock has no use for. The
digit is centred in the cell, so the flip's hinge (the cell's middle row) cuts the
ink in half, and the card adds the margin back as padding.

Output is one table per face, index 0..9 = '0'..'9', index 10 = ':'. Same row layout
as the ASCII faces (cgl_font.h): row major, LSB = leftmost pixel.
----------------------------------------------------------------------------"""

DIGIT_CHARS = "0123456789"


def ink_box_of(px, cell_w, cell_h, level=8, pad=0):
    """Bounding box of the coverage matrix **in cell coordinates**, or None.

    `pad` is the margin the matrix was rendered with, so the answer may be negative or
    past the cell: that is the point -- a box outside the cell means the glyph does not
    fit, which is what the tight em search rejects.
    """
    xs, ys = [], []
    for y in range(cell_h + 2 * pad):
        for x in range(cell_w + 2 * pad):
            if px[x, y] > level:
                xs.append(x - pad)
                ys.append(y - pad)
    if not xs:
        return None
    return min(xs), min(ys), max(xs), max(ys)


def fit_em(path, cell_w, cell_h, chars, margin=1):
    """Largest em at which every digit's ink still fits the cell (both axes).

    This is what makes the digit face tight: the em is not derived from the font's em
    box (which includes the leading) but from the digits' own bounding box, so the ink
    ends up filling the cell instead of floating in the middle of it.
    """
    global FONT_PATH
    saved, FONT_PATH = FONT_PATH, path
    pad = 8
    try:
        def fits(em):
            for ch in chars:
                b = ink_box_of(render_glyph(ch, cell_w, cell_h, em, pad, own_advance=True),
                               cell_w, cell_h, pad=pad)
                if b is None:
                    return False
                if b[0] < margin or b[1] < margin or b[2] >= cell_w - margin or b[3] >= cell_h - margin:
                    return False
            return True

        lo, hi = 4, cell_h * 3
        while lo < hi:
            mid = (lo + hi + 1) // 2
            if fits(mid):
                lo = mid
            else:
                hi = mid - 1
        return lo
    finally:
        FONT_PATH = saved


def build_digit_face(cell_w, cell_h, threshold, margin=1):
    """One digit face, cropped to the ink.

    `cell_w x cell_h` is the room the face may use; the cell it is **emitted** with is
    the digits' own ink box plus `margin` on every side. Two things fall out of that,
    and both matter to the flip clock: the digit fills its cell instead of floating in
    a text face's leading, and the cell's middle row is the middle of the **ink** --
    which is where the flip's hinge goes, so the two halves of the digit are equal.

    Returns (em, row_bytes, glyphs, ink_box_in_emitted_cell, cell_w, cell_h).
    """
    em = fit_em(FONT_PATH, cell_w, cell_h, DIGIT_CHARS, margin)
    if em < 6:
        raise SystemExit("digit cell %dx%d is too small to lay out" % (cell_w, cell_h))

    big = SUPERSAMPLE
    pad = 8

    # Pass 1: the union ink box of the digits, in the room's coordinates.
    union = None
    for ch in DIGIT_CHARS:
        px = render_glyph(ch, cell_w, cell_h, em, pad, own_advance=True)
        b = ink_box_of(px, cell_w, cell_h, pad=pad)
        union = b if union is None else (min(union[0], b[0]), min(union[1], b[1]),
                                         max(union[2], b[2]), max(union[3], b[3]))
    ink_w = union[2] - union[0] + 1
    ink_h = union[3] - union[1] + 1

    # The emitted cell: the ink plus a margin, so the ink is centred and therefore the
    # cell's middle row is the ink's middle row.
    out_w = ink_w + 2 * margin
    out_h = ink_h + 2 * margin
    if (out_h % 2) != 0:
        out_h += 1  # an even cell so the hinge falls between two rows, not on one
    row_bytes = (out_w + 7) // 8

    # WARNING: the ink box is in **cell** coordinates, and the supersampled image has
    # `pad` pixels of canvas around that cell -- so the crop origin is `pad + union`,
    # not `union`. Cropping at `union` shifted the whole face 8 px right and down
    # inside its cell: the ink ended up against the cell's right and bottom edges, the
    # digit hung out of the bottom-right of its card, and the flip's hinge (the cell's
    # middle row) no longer cut the digit in half. It is the classic off-by-the-margin
    # bug, and it is invisible in the generator's own "ink box" printout, which is
    # computed before the crop.
    crop_big = ((pad + union[0] - margin) * big, (pad + union[1] - margin) * big,
                (pad + union[0] - margin) * big + out_w * big,
                (pad + union[1] - margin) * big + out_h * big)

    glyphs = []
    for ch in DIGIT_CHARS:
        img = render_glyph_big(ch, cell_w, cell_h, em, pad, own_advance=True).crop(crop_big)
        px = img.resize((out_w, out_h), Image.BOX).load()
        buf = bytearray(row_bytes * out_h)
        for y in range(out_h):
            for x in range(out_w):
                if px[x, y] >= threshold:
                    buf[y * row_bytes + (x >> 3)] |= (1 << (x & 7))
        glyphs.append(bytes(buf))

    ink_box = (margin, margin, margin + ink_w - 1, margin + ink_h - 1)
    return em, row_bytes, glyphs, ink_box, out_w, out_h


def emit_digit_face(cell_w, cell_h, em, row_bytes, glyphs, box, font_path, license_rel,
                    out_path, guard):
    """Write one digit face as a C header (App-local: only the clock includes it)."""
    lines = []
    lines.append("// SPDX-License-Identifier: Apache-2.0 AND Bitstream-Vera")
    lines.append("// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>")
    lines.append("/**")
    lines.append("  ******************************************************************************")
    lines.append("  * @file    %s" % os.path.basename(out_path))
    lines.append("  * @brief   Digit face for the split-flap clock: the ten digits, rendered at")
    lines.append("  *          the size they are displayed, never magnified.")
    lines.append("  *")
    lines.append("  *  AUTO GENERATED by tools/mkfont.py --digits %dx%d -- do not edit by hand." % (cell_w, cell_h))
    lines.append("  *")
    lines.append("  *  Source font : %s" % os.path.basename(font_path))
    lines.append("  *  Font licence: %s" % license_rel)
    lines.append("  *  Rendered at : %d px em, 4x supersampled and area averaged, thresholded" % em)
    lines.append("  *  Ink box     : x %d..%d, y %d..%d  (%d x %d px in the %dx%d cell)"
                 % (box[0], box[2], box[1], box[3], box[2] - box[0] + 1, box[3] - box[1] + 1,
                    cell_w, cell_h))
    lines.append("  *  Regenerate  : python tools/mkfont.py --digits %dx%d" % (cell_w, cell_h))
    lines.append("  *")
    lines.append("  *  Layout (what the page reads): row major, %d bytes per row, bit 0 = leftmost" % row_bytes)
    lines.append("  *  pixel -- the same layout as `cgl_font_t` in cgl_font.h. Index 0..9 are '0'..'9';")
    lines.append("  *  the colon is **not** here on purpose: the page draws its own two dots so that")
    lines.append("  *  they are symmetric about the hinge, which a text face's colon is not.")
    lines.append("  ******************************************************************************")
    lines.append("  */")
    lines.append("#ifndef %s" % guard)
    lines.append("#define %s" % guard)
    lines.append("")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append("#define %s_W %d" % (guard, cell_w))
    lines.append("#define %s_H %d" % (guard, cell_h))
    lines.append("#define %s_ROW_BYTES %d" % (guard, row_bytes))
    lines.append("")
    lines.append("/* The ink, inside the cell. It is centred (see the generator), which is what")
    lines.append("   lets the caller put the flip's hinge on the cell's middle row and have it")
    lines.append("   cut the digit in half: the page asserts this with a _Static_assert. */")
    lines.append("#define %s_INK_X0 %d" % (guard, box[0]))
    lines.append("#define %s_INK_Y0 %d" % (guard, box[1]))
    lines.append("#define %s_INK_X1 %d" % (guard, box[2]))
    lines.append("#define %s_INK_Y1 %d" % (guard, box[3]))
    lines.append("")
    lines.append("static const uint8_t %s[%d][%d] = {" % (guard.lower(), len(glyphs),
                                                   row_bytes * cell_h))
    for i, g in enumerate(glyphs):
        body = []
        for y in range(cell_h):
            body.append(",".join("0x%02X" % b for b in g[y * row_bytes:(y + 1) * row_bytes]))
        label = "'%s'" % DIGIT_CHARS[i]
        lines.append("    /* %-3s */" % label)
        lines.append("    {")
        for y in range(0, cell_h, 6):
            lines.append("        " + ",".join(body[y:y + 6]) + ("," if y + 6 < cell_h else ""))
        lines.append("    }" + ("," if i + 1 < len(glyphs) else ""))
    lines.append("};")
    lines.append("")
    lines.append("#endif /* %s */" % guard)
    lines.append("")

    with open(out_path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines))


def preview(glyphs, cell_w, cell_h, text, indent="    "):
    row_bytes = (cell_w + 7) // 8
    out = []
    for y in range(cell_h):
        line = indent
        for ch in text:
            g = glyphs[ord(ch) - FIRST_CHAR]
            for x in range(cell_w):
                on = (g[y * row_bytes + (x >> 3)] >> (x & 7)) & 1
                line += "#" if on else "."
        out.append(line)
    return "\n".join(out)


def emit(faces, font_path, license_rel, out_path):
    lines = []
    lines.append("// SPDX-License-Identifier: Apache-2.0 AND Bitstream-Vera")
    lines.append("// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>")
    lines.append("/**")
    lines.append("  ******************************************************************************")
    lines.append("  * @file    %s" % os.path.basename(out_path))
    lines.append("  * @brief   Dot matrix UI fonts (printable ASCII 0x20..0x7E).")
    lines.append("  *")
    lines.append("  *  AUTO GENERATED by tools/mkfont.py - do not edit by hand.")
    lines.append("  *")
    lines.append("  *  The table layout and the generator are Apache-2.0. The glyph")
    lines.append("  *  bitmaps themselves are a rasterisation of the source font below, so")
    lines.append("  *  they stay under that font's own licence.")
    lines.append("  *")
    lines.append("  *  Source font : %s" % os.path.basename(font_path))
    lines.append("  *  Font licence: Bitstream Vera / DejaVu - full text in %s" % license_rel)
    lines.append("  *  Regenerate  : python tools/mkfont.py")
    lines.append("  *")
    lines.append("  *  Layout (what cgl_font.c reads):")
    lines.append("  *      byte index = row * bytes_per_row + (column / 8)")
    lines.append("  *      bit  index = column % 8   (bit 0 = left most pixel)")
    lines.append("  ******************************************************************************")
    lines.append("  */")
    lines.append('#include <cytgl/cgl_font.h>')
    lines.append("")

    tables = []
    for (cell_w, cell_h), (em, row_bytes, glyphs) in faces.items():
        name = "font_%dx%d_glyphs" % (cell_w, cell_h)
        tables.append((cell_w, cell_h, name, row_bytes))
        lines.append("/* %d x %d, rendered at %d px em, %d bytes per glyph */"
                     % (cell_w, cell_h, em, row_bytes * cell_h))
        lines.append("static const uint8_t %s[%d][%d] = {" % (name, GLYPH_COUNT, row_bytes * cell_h))
        for idx, g in enumerate(glyphs):
            ch = chr(FIRST_CHAR + idx)
            label = "0x%02X" % (FIRST_CHAR + idx)
            if ch == "\\":
                ch = "backslash"
            lines.append("    {%s}, /* %s  %s */"
                         % (",".join("0x%02X" % b for b in g), label, ch))
        lines.append("};")
        lines.append("")

    for cell_w, cell_h, name, row_bytes in tables:
        lines.append("const cgl_font_t cgl_font_%dx%d = {" % (cell_w, cell_h))
        lines.append("    %du, %du, %du, (const uint8_t *)%s, 0x%02Xu, 0x%02Xu"
                     % (cell_w, cell_h, row_bytes * cell_h, name, FIRST_CHAR, LAST_CHAR))
        lines.append("};")
        lines.append("")

    text = "\n".join(lines).rstrip() + "\n"
    with open(out_path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)


def verify(out_path, faces):
    """Read the generated file back and confirm that the glyph count and the pixel count match the expectation."""
    src = open(out_path, encoding="utf-8").read()
    ok = True
    for (cell_w, cell_h), (_em, row_bytes, glyphs) in faces.items():
        m = re.search(r"cgl_font_%dx%d = \{\s*(\d+)u, (\d+)u, (\d+)u" % (cell_w, cell_h), src)
        if not m:
            print("  verify failed: cgl_font_%dx%d definition not found" % (cell_w, cell_h)); ok = False; continue
        w, h, b = (int(x) for x in m.groups())
        if (w, h, b) != (cell_w, cell_h, row_bytes * cell_h):
            print("  verify failed: %dx%d size mismatch" % (cell_w, cell_h)); ok = False; continue
        body = re.search(r"font_%dx%d_glyphs\[\d+\]\[\d+\] = \{(.*?)\n\};" % (cell_w, cell_h), src, re.S)
        # Strip the end-of-line comments first, otherwise a "0x20" inside a comment is taken for glyph data
        body_text = re.sub(r"/\*.*?\*/", "", body.group(1), flags=re.S)
        data = [int(v, 16) for v in re.findall(r"0x([0-9A-Fa-f]{2})", body_text)]
        if len(data) != GLYPH_COUNT * row_bytes * cell_h:
            print("  verify failed: %dx%d glyph data length mismatch" % (cell_w, cell_h)); ok = False; continue
        dots = sum(bin(v).count("1") for v in data)
        exp = sum(bin(v).count("1") for g in glyphs for v in g)
        if dots != exp:
            print("  verify failed: %dx%d set-bit count %d != %d" % (cell_w, cell_h, dots, exp)); ok = False
        else:
            print("  %-6s verify passed: %d glyphs, %d set pixels"
                  % ("%dx%d" % (cell_w, cell_h), GLYPH_COUNT, dots))
    return ok


# --------------------------------------------------------------------------
FONT_PATH = None


def main(argv=None):
    global FONT_PATH
    p = argparse.ArgumentParser(
        description="Generate the UI bitmap font tables (UI/cgl_font_data.c)",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog='Example: python tools/mkfont.py')
    p.add_argument("--sizes", nargs="+", default=["8x16", "12x24"],
                   help="list of cell sizes, default 8x16 12x24")
    p.add_argument("--digits", metavar="WxH",
                   help="emit a DIGIT face (0-9) for the split-flap clock instead of "
                        "the ASCII faces: the cell is fitted to the digits' ink, so the face is "
                        "drawn 1:1 and never magnified (see the note above emit_digit_face)")
    p.add_argument("--guard", default=None,
                   help="include guard / table name prefix for --digits (default FLIP_DIGITS_BOLD)")
    p.add_argument("--font", help="TrueType font path (default: find DejaVu Sans Mono automatically)")
    p.add_argument("--threshold", type=int, default=45,
                   help="coverage threshold %%, lower means thicker strokes (default 45)")
    p.add_argument("--out", default="src/core/cgl_font_data.c", help="output file")
    p.add_argument("--license-out", default="licenses/LICENSE_DEJAVU.txt",
                   help="where to write the full font license text")
    p.add_argument("--dry-run", action="store_true", help="preview only, write no file")
    args = p.parse_args(argv)

    FONT_PATH = find_font(args.font)
    print("font      : %s" % FONT_PATH)
    lic = find_license(FONT_PATH)
    print("license   : %s" % (lic if lic else "(not found, please supply it yourself)"))
    print()

    if args.digits:
        m = re.fullmatch(r"(\d+)x(\d+)", args.digits)
        if not m:
            raise SystemExit("--digits takes WxH, e.g. --digits 40x56: %s" % args.digits)
        cw, ch = int(m.group(1)), int(m.group(2))
        em, row_bytes, glyphs, box, cw, ch = build_digit_face(cw, ch, args.threshold * 255 // 100)
        print("digit face %dx%d  em=%dpx  %d bytes per glyph  %d glyphs  ink x %d..%d y %d..%d"
              % (cw, ch, em, row_bytes * ch, len(glyphs), box[0], box[2], box[1], box[3]))
        print("total flash: %d bytes (%d per glyph)" % (row_bytes * ch * len(glyphs), row_bytes * ch))
        print()
        for ch_ in DIGIT_CHARS:
            g = glyphs[DIGIT_CHARS.index(ch_)]
            print("  '%s'" % ch_)
            for y in range(ch):
                row = "".join("#" if (g[y * row_bytes + (x >> 3)] >> (x & 7)) & 1 else "."
                              for x in range(cw))
                print("    " + row)
            print()
        if args.dry_run:
            print("(--dry-run: no files written)")
            return 0
        guard = args.guard or "FLIP_DIGITS_BOLD"
        out_path = args.out if os.path.isabs(args.out) else os.path.join(ROOT, args.out)
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        lic_rel = os.path.basename(args.license_out)
        emit_digit_face(cw, ch, em, row_bytes, glyphs, box, FONT_PATH, lic_rel, out_path, guard)
        print("written   : %s" % out_path)
        return 0

    sizes = []
    for s in args.sizes:
        m = re.fullmatch(r"(\d+)x(\d+)", s)
        if not m:
            raise SystemExit("size format must be WxH, e.g. 8x16: %s" % s)
        sizes.append((int(m.group(1)), int(m.group(2))))

    faces = {}
    for (w, h) in sizes:
        em, row_bytes, glyphs = build_face(w, h, args.threshold * 255 // 100)
        faces[(w, h)] = (em, row_bytes, glyphs)
        print("cell %-6s em=%dpx  %d bytes per glyph" % ("%dx%d" % (w, h), em, row_bytes * h))

    sample = "CytStudio 0123 fps"
    for (w, h), (em, row_bytes, glyphs) in faces.items():
        print("\npreview %dx%d  %r" % (w, h, sample))
        print(preview(glyphs, w, h, sample))

    if args.dry_run:
        print("\n(--dry-run: no files written)")
        return 0

    out_path = args.out if os.path.isabs(args.out) else os.path.join(ROOT, args.out)
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    lic_rel = os.path.basename(args.license_out)
    if lic:
        dst = args.license_out if os.path.isabs(args.license_out) else os.path.join(ROOT, args.license_out)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(lic, "r", encoding="utf-8", errors="replace") as src, \
             open(dst, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(src.read())
        print("\nlicense   -> %s" % dst)

    emit(faces, FONT_PATH, lic_rel, out_path)
    print("written   : %s" % out_path)
    print("readback  :")
    return 0 if verify(out_path, faces) else 1


if __name__ == "__main__":
    raise SystemExit(main())
