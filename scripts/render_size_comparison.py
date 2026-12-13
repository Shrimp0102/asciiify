#!/usr/bin/env python3
"""Render the same image at several ASCII widths to show how quality
changes with resolution. Panels are stacked vertically, each labelled.

Reuses the ANSI parser / glyph renderer from render_demo.py.

Usage:
    python3 scripts/render_size_comparison.py <image> <out.png> [options]

Options:
    --cols LIST     comma-separated column counts (default 50,110,180,260)
    --mode MODE     truecolor (default) | bgfill | 256 | luma
    --edges N       edge threshold (default 64)
    --font-size PX  glyph size in px (default 13)
    --label         draw "{cols} columns" labels above each panel
"""
import argparse
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parent))
from render_demo import parse_cells, find_font, render


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("out")
    ap.add_argument("--cols", default="50,110,180,260")
    ap.add_argument("--mode", default="truecolor")
    ap.add_argument("--edges", type=int, default=64)
    ap.add_argument("--font-size", type=int, default=13)
    ap.add_argument("--label", action="store_true")
    args = ap.parse_args()

    here = Path(__file__).resolve().parent.parent
    binary = here / "asciiify"
    cols_list = [int(c) for c in args.cols.split(",") if c.strip()]
    if not cols_list:
        sys.exit("no column counts given")

    font = find_font(args.font_size)
    label_font = find_font(18)

    panels = []
    for cols in cols_list:
        cmd = [str(binary), "-w", str(cols), "-m", args.mode,
               "-e", str(args.edges), args.image]
        out = subprocess.run(cmd, capture_output=True, text=True)
        if out.returncode != 0:
            sys.exit(f"asciiify failed at {cols} cols: {out.stderr.strip()}")
        rows = parse_cells(out.stdout)
        if not rows:
            sys.exit(f"no cells parsed at {cols} cols")
        panels.append((cols, render(rows, font)))

    pad, gap, label_h = 16, 28, (30 if args.label else 0)
    W = max(img.width for _, img in panels) + 2 * pad
    H = (sum(img.height + label_h for _, img in panels)
         + gap * (len(panels) - 1) + 2 * pad)
    comp = Image.new("RGB", (W, H), (16, 16, 20))
    d = ImageDraw.Draw(comp)

    y = pad
    for cols, img in panels:
        if args.label:
            d.text((pad, y + 4), f"{cols} columns",
                   font=label_font, fill=(160, 160, 170))
            y += label_h
        x = pad + (W - 2 * pad - img.width) // 2  # center each panel
        comp.paste(img, (x, y))
        y += img.height + gap

    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    comp.save(args.out)
    print(f"wrote {args.out} ({comp.width}x{comp.height}) "
          f"from {len(panels)} panels: {cols_list}")


if __name__ == "__main__":
    main()