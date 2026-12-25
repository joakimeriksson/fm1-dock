#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Make the two swing-note PNGs from Noto Music.

    NOTO_MUSIC_FONT=/path/to/NotoMusic-Regular.ttf \
        python3 kr-1/tools/make_note_icons.py

The old icons were two precomposed note glyphs side by side. Those carry
flags, not beams: the sixteenth-note flags make non-parallel tails. This
script uses Noto Music's quarter-note glyph (U+1D15F: black notehead and
stem) and draws the beams itself, so both edges are parallel. The swung
pair is a dotted eighth and a sixteenth: one beam across both stems, plus
a short second beam on the sixteenth side. The dot is U+1D16D, positioned
by Noto Music.

The font is not shipped; only the resulting PNGs are.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
MODULE = HERE.parent
PROJECT = MODULE.parent
SS = 4                                      # supersample, then shrink to 95 px high
FONT_SIZE = 95 * SS
COLOR = (184, 176, 154, 255)                # the panel's print colour
TARGET_H = 95


def glyph(font: ImageFont.FreeTypeFont, text: str) -> Image.Image:
    im = Image.new("RGBA", (FONT_SIZE * 3, FONT_SIZE * 3), (0, 0, 0, 0))
    ImageDraw.Draw(im).text((FONT_SIZE, FONT_SIZE * 1.5), text, font=font,
                            fill=COLOR, anchor="ls")
    box = im.getchannel("A").getbbox()
    if not box:
        raise SystemExit(f"Noto Music has no ink for {text!r}")
    return im.crop(box)


def stem(im: Image.Image, x_hint: int | None = None):
    """The stem's columns and top row: the tallest vertical run near x_hint."""
    alpha = im.getchannel("A")
    w, h = im.size
    best = (0, 0, 0)                        # run, column, top
    first = 0 if x_hint is None else max(0, x_hint - 20)
    last = w if x_hint is None else min(w, x_hint + 21)
    for x in range(first, last):
        run = top = best_run = best_top = 0
        for y in range(h):
            if alpha.getpixel((x, y)) > 128:
                if run == 0:
                    top = y
                run += 1
                if run > best_run:
                    best_run, best_top = run, top
            else:
                run = 0
        if best_run > best[0]:
            best = (best_run, x, best_top)
    if not best[0]:
        raise SystemExit("no stem found in the note glyph")
    cols = []
    for x in range(max(0, best[1] - 12), min(w, best[1] + 13)):
        run = best_run = 0
        for y in range(h):
            if alpha.getpixel((x, y)) > 128:
                run += 1
                best_run = max(best_run, run)
            else:
                run = 0
        if best_run > h * 0.4:
            cols.append(x)
    return min(cols), max(cols), best[2]


def make_icon(font: ImageFont.FreeTypeFont, swung: bool) -> Image.Image:
    first = glyph(font, chr(0x1D15F) + (chr(0x1D16D) if swung else ""))
    second = glyph(font, chr(0x1D15F))
    height = max(first.height, second.height)

    def align(im: Image.Image) -> Image.Image:
        out = Image.new("RGBA", (im.width, height), (0, 0, 0, 0))
        out.paste(im, (0, height - im.height))
        return out

    first, second = align(first), align(second)
    gap = 80                               # 4x the final gap
    canvas = Image.new("RGBA", (first.width + gap + second.width, height), (0, 0, 0, 0))
    canvas.paste(first, (0, 0))
    second_x = first.width + gap
    canvas.paste(second, (second_x, 0))

    s1_left, s1_right, top1 = stem(first)
    s2_left, s2_right, top2 = stem(second, second.width - 1)
    s2_left += second_x
    s2_right += second_x
    beam = max(12, s1_right - s1_left + 1)
    thickness = round(beam * 2.0)
    top = min(top1, top2)
    draw = ImageDraw.Draw(canvas)
    draw.rectangle((s1_left, top, s2_right, top + thickness - 1), fill=COLOR)

    if swung:
        span = s2_left - s1_right
        second_top = top + thickness + round(thickness * 0.65)
        left = max(s1_right + 1, s2_left - round(span * 0.62))
        draw.rectangle((left, second_top, s2_right, second_top + thickness - 1), fill=COLOR)

    box = canvas.getchannel("A").getbbox()
    content = canvas.crop(box)
    width = max(1, round(content.width * TARGET_H / content.height))
    return content.resize((width, TARGET_H), Image.LANCZOS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--font", type=Path, default=os.environ.get("NOTO_MUSIC_FONT"))
    ap.add_argument("--out", type=Path, action="append",
                    help="output directory (default: kr-1/assets and local/kr1-mockups)")
    a = ap.parse_args()
    if not a.font:
        raise SystemExit("set NOTO_MUSIC_FONT or pass --font /path/to/NotoMusic-Regular.ttf")
    font = ImageFont.truetype(str(a.font), FONT_SIZE)
    outs = a.out or [MODULE / "assets", PROJECT / "local" / "kr1-mockups"]
    icons = {"note-straight.png": make_icon(font, False),
             "note-swung.png": make_icon(font, True)}
    for out in outs:
        out.mkdir(parents=True, exist_ok=True)
        for name, im in icons.items():
            im.save(out / name)
            print(f"{out / name}: {im.width}x{im.height}")


if __name__ == "__main__":
    main()
