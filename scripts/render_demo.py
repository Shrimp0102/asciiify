#!/usr/bin/env python3
"""Render asciiify output to a PNG for README/demo use.

Parses the ANSI SGR stream + glyphs emitted by asciiify and draws them
terminal-style: per-cell background/foreground colors and the glyph in a
monospace font. Optionally composites the source image beside the result.

Usage:
    python3 scripts/render_demo.py <image> <out.png> [options]

Options:
    --cols N          output columns (default 140)
    --mode MODE       truecolor (default) | bgfill | 256 | luma
    --edges N         edge threshold (default 64)
    --font-size PX    glyph size in px (default 13)
    --side-by-side    composite the source image to the left
    --label           draw small panel labels in side-by-side mode
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

SGR = re.compile(r"\x1b\[([0-9;]*)m")

# xterm-256 base palette (approximate, good enough for demo renders)
BASE16 = [
    (0, 0, 0), (205, 0, 0), (0, 205, 0), (205, 205, 0),
    (0, 0, 238), (205, 0, 205), (0, 205, 205), (229, 229, 229),
    (127, 127, 127), (255, 0, 0), (0, 255, 0), (255, 255, 0),
    (92, 92, 255), (255, 0, 255), (0, 255, 255), (255, 255, 255),
]


def xterm_color(idx):
    if idx < 16:
        return BASE16[idx]
    if idx < 232:
        idx -= 16
        levels = (0, 95, 135, 175, 215, 255)
        r, g, b = levels[idx // 36], levels[(idx // 6) % 6], levels[idx % 6]
        return (r, g, b)
    v = 8 + 10 * (idx - 232)
    return (v, v, v)


def parse_cells(text):
    """Return rows: list of list of (fg, bg, glyph) per cell."""
    rows, row = [], []
    fg = bg = None
    i = 0
    while i < len(text):
        if text[i] == "\x1b":
            m = SGR.match(text, i)
            if m is None:
                i += 1
                continue
            params = m.group(1)
            # tokenize SGR params so combined sequences (e.g. chafa's
            # "38;2;r;g;b;48;2;r;g;b") parse as well as single ones
            parts = params.split(";") if params else []
            j = 0
            while j < len(parts):
                p = parts[j]
                if p == "0":
                    fg = bg = None
                elif p == "38" and j + 1 < len(parts) and parts[j + 1] == "2" \
                        and j + 4 < len(parts):
                    fg = (int(parts[j + 2]), int(parts[j + 3]), int(parts[j + 4]))
                    j += 4
                elif p == "38" and j + 1 < len(parts) and parts[j + 1] == "5" \
                        and j + 2 < len(parts):
                    fg = xterm_color(int(parts[j + 2]))
                    j += 2
                elif p == "48" and j + 1 < len(parts) and parts[j + 1] == "2" \
                        and j + 4 < len(parts):
                    bg = (int(parts[j + 2]), int(parts[j + 3]), int(parts[j + 4]))
                    j += 4
                elif p == "48" and j + 1 < len(parts) and parts[j + 1] == "5" \
                        and j + 2 < len(parts):
                    bg = xterm_color(int(parts[j + 2]))
                    j += 2
                j += 1
            i = m.end()
            continue
        ch = text[i]
        i += 1
        if ch == "\n":
            if row:
                rows.append(row)
            row = []
            continue
        row.append((fg, bg, ch))
    if row:
        rows.append(row)
    return rows


def find_font(size):
    for fam in ("FiraCode Nerd Font Mono", "JetBrains Mono", "DejaVu Sans Mono"):
        try:
            p = subprocess.run(["fc-match", "-f", "%{file}", fam],
                               capture_output=True, text=True, timeout=5)
            f = p.stdout.strip()
            if f and Path(f).exists():
                return ImageFont.truetype(f, size)
        except Exception:
            continue
    return ImageFont.load_default(size)


def render(rows, font, term_bg=(24, 24, 28), default_fg=(208, 208, 208)):
    # cell metrics from the font itself
    cw = max(1, round(font.getlength("M")))
    ch = max(1, round(font.getlength("M") * 2))  # match asciiify's 2:1 aspect
    pad = 16
    W = len(rows[0]) * cw + 2 * pad
    H = len(rows) * ch + 2 * pad
    img = Image.new("RGB", (W, H), term_bg)
    draw = ImageDraw.Draw(img)

    metrics = {}
    for y, row in enumerate(rows):
        for x, (fg, bg, glyph) in enumerate(row):
            cx, cy = pad + x * cw, pad + y * ch
            if bg is not None:
                draw.rectangle((cx, cy, cx + cw - 1, cy + ch - 1), fill=bg)
            if glyph == " ":
                continue
            m = metrics.get(glyph)
            if m is None:
                bb = draw.textbbox((0, 0), glyph, font=font)
                m = (bb[2] - bb[0], bb[3] - bb[1], bb[0], bb[1])
                metrics[glyph] = m
            gw, gh, ox, oy = m
            draw.text((cx + (cw - gw) // 2 - ox, cy + (ch - gh) // 2 - oy),
                      glyph, font=font, fill=fg or default_fg)
    return img


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("out")
    ap.add_argument("--cols", type=int, default=140)
    ap.add_argument("--mode", default="truecolor")
    ap.add_argument("--edges", type=int, default=64)
    ap.add_argument("--font-size", type=int, default=13)
    ap.add_argument("--side-by-side", action="store_true")
    ap.add_argument("--label", action="store_true")
    args = ap.parse_args()

    here = Path(__file__).resolve().parent.parent
    binary = here / "asciiify"
    cmd = [str(binary), "-w", str(args.cols), "-m", args.mode,
           "-e", str(args.edges), args.image]
    out = subprocess.run(cmd, capture_output=True, text=True)
    if out.returncode != 0:
        sys.exit(f"asciiify failed: {out.stderr.strip()}")

    rows = parse_cells(out.stdout)
    if not rows:
        sys.exit("no cells parsed")
    font = find_font(args.font_size)
    img = render(rows, font)

    if args.side_by_side:
        src = Image.open(args.image).convert("RGB")
        sh = img.height
        sw = max(1, round(src.width * sh / src.height))
        src = src.resize((sw, sh),
                         getattr(Image, "Resampling", Image).LANCZOS)
        gap = 24
        W = sw + gap + img.width
        comp = Image.new("RGB", (W, sh + (40 if args.label else 0)), (16, 16, 20))
        d = ImageDraw.Draw(comp)
        y0 = 40 if args.label else 0
        comp.paste(src, (0, y0))
        comp.paste(img, (sw + gap, y0))
        if args.label:
            lf = find_font(18)
            d.text((8, 10), "input", font=lf, fill=(160, 160, 170))
            d.text((sw + gap + 8, 10), "asciiify", font=lf, fill=(160, 160, 170))
        img = comp

    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    img.save(args.out)
    print(f"wrote {args.out} ({img.width}x{img.height}, "
          f"{len(rows)}x{len(rows[0])} cells)")


if __name__ == "__main__":
    main()