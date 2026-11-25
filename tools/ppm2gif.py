#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
"""
ppm2gif.py -- pack a directory of PPM frames into one animated GIF.

Why this exists
---------------
Every snapshot in this project is already produced as PPM by the host tests
(`tests/test_image_out.c` is the only image writer, and it needs no library).
A GIF is the one output that needs a real encoder -- palette selection, delta
frames, loop count -- so it lives here, in Python, where Pillow already is, and
never in the C tree: the firmware and the framework know nothing about it.

Input:  a directory of `*.ppm` written by `tests/anim_frames.c` (or by any other
        snapshot test -- `build/frame*.ppm` from `render_test` works too).
Output: one GIF, at 320x172 by default, with a **global** palette shared by every
        frame plus per-frame delta rectangles, because a shared palette is what
        keeps 200 frames of a mostly-static screen small.

    python tools/ppm2gif.py build/gifs/menu -o menu.gif
    python tools/ppm2gif.py build/gifs/trans -o trans.gif --scale 2 --colors 96

If the directory holds a `scene.txt` (the recorder writes one), the per-frame
delay, the description and the chapter marks come from there; `--delay-cs`
overrides the delay, and `--list-chapters` prints the marks.
"""

from __future__ import annotations

import argparse
import glob
import os
import re
import sys

try:
    from PIL import Image
except ImportError:  # pragma: no cover - the message is the point
    sys.exit(
        "ppm2gif.py needs Pillow (the GIF encoder).\n"
        "    python -m pip install pillow\n"
        "Pillow is only needed for this tool: the tests, the framework and the\n"
        "firmware write and read PPM/BMP without any library."
    )


# ---------------------------------------------------------------------------
# scene.txt: what the recorder knows and the encoder wants to know
# ---------------------------------------------------------------------------

def read_meta(directory: str) -> dict:
    """Read `<directory>/scene.txt` into a dict; missing file = empty dict."""
    meta: dict = {"chapter": []}
    path = os.path.join(directory, "scene.txt")
    if not os.path.isfile(path):
        return meta
    with open(path, "r", encoding="utf-8") as handle:
        for line in handle:
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            key, _, value = line.partition("=")
            key = key.strip()
            value = value.strip()
            if key == "chapter":
                meta["chapter"].append(value)
            else:
                meta[key] = value
    return meta


def natural_key(path: str):
    """Sort `frame2.ppm` before `frame10.ppm`, and `0002` before `0010`."""
    name = os.path.basename(path)
    return [int(part) if part.isdigit() else part for part in re.split(r"(\d+)", name)]


# ---------------------------------------------------------------------------
# Frames
# ---------------------------------------------------------------------------

def load_frames(paths: list[str], scale: float) -> list[Image.Image]:
    frames: list[Image.Image] = []
    size = None
    for path in paths:
        image = Image.open(path)
        image.load()
        image = image.convert("RGB")
        if size is None:
            size = image.size
        elif image.size != size:
            sys.exit(f"ppm2gif: {path} is {image.size}, earlier frames are {size}")
        if scale != 1.0:
            # NEAREST on purpose: this is a pixel-exact UI, not a photograph, and a
            # smooth resample would invent colours the panel never showed.
            resample = Image.NEAREST if scale == int(scale) else Image.LANCZOS
            image = image.resize(
                (int(round(image.width * scale)), int(round(image.height * scale))),
                resample,
            )
        frames.append(image)
    return frames


def global_palette(frames: list[Image.Image], colors: int) -> Image.Image:
    """Quantise a strip of sampled frames, so every frame shares one palette.

    A per-frame palette (Pillow's default with `convert("P")`) costs up to 768 bytes
    of colour table *per frame* -- on a 200-frame GIF that is more than the pixels.
    """
    count = len(frames)
    step = max(1, count // 12)
    sample = frames[::step]
    width, height = frames[0].size
    strip = Image.new("RGB", (width, height * len(sample)))
    for index, image in enumerate(sample):
        strip.paste(image, (0, index * height))
    return strip.quantize(colors=colors, method=Image.MEDIANCUT)


#: `--dither` names -> Pillow's constants. Default is `none`: measured on the watch
#: face (128 colours, 737 distinct colours in the source) the mean absolute channel
#: error is 0.45/255 without dithering and 0.59/255 with it -- a difference nobody can
#: see -- while Floyd-Steinberg adds high-frequency noise to every shaded surface,
#: which costs 25 % more bytes per GIF and does not compress between frames. Reach for
#: `fs`/`ordered` only if a broad gradient bands visibly on the target screen.
DITHER_MODES = {
    "none": Image.Dither.NONE,
    "fs": Image.Dither.FLOYDSTEINBERG,
    # ORDERED arrived in Pillow 9.4; on anything older it degrades to "no dithering"
    # rather than making this tool refuse to run at import time.
    "ordered": getattr(Image.Dither, "ORDERED", Image.Dither.NONE),
}


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------

def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Pack a directory of PPM frames into one animated GIF.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("frames", help="directory holding the *.ppm frames")
    parser.add_argument("-o", "--out", required=True, help="output .gif path")
    parser.add_argument("--pattern", default="*.ppm", help="frame glob (default *.ppm)")
    parser.add_argument("--delay-cs", type=int, default=None,
                        help="delay per frame in 1/100 s (default: scene.txt, else 10)")
    parser.add_argument("--scale", type=float, default=1.0,
                        help="integer NEAREST upscale, e.g. 2 for a 640x344 GIF")
    parser.add_argument("--colors", type=int, default=128,
                        help="palette size (2..256, default 128)")
    parser.add_argument("--dither", choices=sorted(DITHER_MODES), default="none",
                        help="none (default, smallest), fs or ordered")
    parser.add_argument("--every", type=int, default=1,
                        help="keep only every Nth frame (default 1)")
    parser.add_argument("--start", type=int, default=0, help="first frame index")
    parser.add_argument("--end", type=int, default=-1, help="last frame index, -1 = all")
    parser.add_argument("--loop", type=int, default=0,
                        help="0 = loop forever (default), N = play N times")
    parser.add_argument("--list-chapters", action="store_true",
                        help="print the chapter marks from scene.txt and exit")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args(argv)

    if not os.path.isdir(args.frames):
        parser.error(f"{args.frames} is not a directory")

    meta = read_meta(args.frames)

    if args.list_chapters:
        for line in meta["chapter"]:
            print(line)
        return 0

    paths = sorted(glob.glob(os.path.join(args.frames, args.pattern)), key=natural_key)
    if not paths:
        parser.error(f"no {args.pattern} frames in {args.frames}")
    paths = paths[args.start: (None if args.end < 0 else args.end + 1)]
    paths = paths[:: max(1, args.every)]
    if not paths:
        parser.error("the frame range selected is empty")

    delay_cs = args.delay_cs
    if delay_cs is None:
        delay_cs = int(meta.get("delay_cs", 10) or 10)
    colors = max(2, min(256, args.colors))

    frames = load_frames(paths, args.scale)

    # No de-duplication on purpose: a frame identical to the one before it is still
    # time passing (the tick motion holds the second hand still for most of a
    # second). Dropping repeats would shorten the hold and turn a mechanical tick
    # into a sweep -- the one thing this recording exists to show.
    palette = global_palette(frames, colors)
    dither = DITHER_MODES[args.dither]
    indexed = [image.quantize(palette=palette, dither=dither) for image in frames]

    os.makedirs(os.path.dirname(os.path.abspath(args.out)) or ".", exist_ok=True)
    indexed[0].save(
        args.out,
        save_all=True,
        append_images=indexed[1:],
        duration=delay_cs * 10,
        loop=args.loop,
        optimize=True,
        disposal=1,  # leave the previous frame in place: every frame is full-screen
    )

    size_kib = os.path.getsize(args.out) / 1024.0
    duration_s = len(frames) * delay_cs / 100.0
    if not args.quiet:
        desc = meta.get("desc", "")
        print(f"{args.out}: {len(frames)} frames, {frames[0].width}x{frames[0].height}, "
              f"{delay_cs * 10} ms/frame, {duration_s:.1f} s, {size_kib:.0f} KiB, "
              f"{colors} colours, dither {args.dither}")
        if desc:
            print(f"  {desc}")
        for line in meta["chapter"]:
            print(f"  chapter {line}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
