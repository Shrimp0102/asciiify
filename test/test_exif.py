#!/usr/bin/env python3
"""EXIF orientation test: JPEGs tagged with an orientation must render
in display orientation.

Builds a 100x50 image (left half red, right half blue), tags it with
EXIF orientation tags, and checks asciiify applies the transform:
  - orient 1 (normal):  wide output, first row spans red+blue
  - orient 6 (rot 90 CW):  tall output, red on top, blue on bottom
  - orient 8 (rot 270 CW): tall output, blue on top, red on bottom
  - orient 3 (rot 180): wide output, blue on left / red on right

Requires PIL. Exit 0 = pass.
"""
import os
import re
import subprocess
import sys
import tempfile

BIN = os.environ.get("BIN", "./asciiify")

try:
    from PIL import Image
except ImportError:
    print("skip: PIL not available")
    sys.exit(0)


def make_jpeg(path, w, h, orient):
    img = Image.new("RGB", (w, h))
    px = img.load()
    for x in range(w):
        for y in range(h):
            px[x, y] = (255, 0, 0) if x < w // 2 else (0, 0, 255)
    exif = img.getexif()
    exif[0x0112] = orient
    img.save(path, "JPEG", exif=exif)


def render(path, cols=25):
    r = subprocess.run(
        [BIN, "-w", str(cols), "-e", "0", path],
        capture_output=True, text=True,
    )
    assert r.returncode == 0, r.stderr
    return r.stdout


def row_colors(text, which):
    """FG color runs of the first or last row. The renderer only emits
    an SGR when the color changes, so a row without one inherits the
    current color (as a terminal would)."""
    rows = [l for l in text.split("\n") if l.strip()]
    if not rows:
        return []
    per_row = []
    cur = None
    for line in rows:
        m = [(int(a), int(b), int(c))
             for a, b, c in re.findall(r"38;2;(\d+);(\d+);(\d+)m", line)]
        if m:
            cur = m[0]
        per_row.append(m if m else ([cur] if cur else []))
    return per_row[0] if which == "first" else per_row[-1]


def n_rows(text):
    return len([l for l in text.split("\n") if l.strip()])


def is_red(c):
    return c[0] > 150 and c[1] < 100 and c[2] < 100


def is_blue(c):
    return c[2] > 150 and c[0] < 100 and c[1] < 100


def main():
    tmp = tempfile.mkdtemp(prefix="asciiify_exif_")
    fails = []

    def check(name, cond):
        if not cond:
            fails.append(name)
        print(("ok: " if cond else "FAIL: ") + name)

    # orient 1: normal — wide, first row has both halves
    p1 = os.path.join(tmp, "o1.jpg")
    make_jpeg(p1, 100, 50, 1)
    t1 = render(p1)
    c1 = row_colors(t1, "first")
    check("orient 1: wide", n_rows(t1) < 20)
    check("orient 1: red+blue in first row",
          any(is_red(c) for c in c1) and any(is_blue(c) for c in c1))

    # orient 6: rot 90 CW — tall, red (orig left) on top
    p6 = os.path.join(tmp, "o6.jpg")
    make_jpeg(p6, 100, 50, 6)
    t6 = render(p6)
    check("orient 6: tall (dims swapped)", n_rows(t6) > n_rows(t1))
    c6 = row_colors(t6, "first")
    c6l = row_colors(t6, "last")
    check("orient 6: red on top", c6 and all(is_red(c) for c in c6))
    check("orient 6: blue on bottom", c6l and all(is_blue(c) for c in c6l))

    # orient 8: rot 270 CW — tall, blue (orig right) on top
    p8 = os.path.join(tmp, "o8.jpg")
    make_jpeg(p8, 100, 50, 8)
    t8 = render(p8)
    check("orient 8: tall", n_rows(t8) > n_rows(t1))
    c8 = row_colors(t8, "first")
    c8l = row_colors(t8, "last")
    check("orient 8: blue on top", c8 and all(is_blue(c) for c in c8))
    check("orient 8: red on bottom", c8l and all(is_red(c) for c in c8l))

    # orient 3: rot 180 — wide, blue on left / red on right
    p3 = os.path.join(tmp, "o3.jpg")
    make_jpeg(p3, 100, 50, 3)
    t3 = render(p3)
    c3 = row_colors(t3, "first")
    check("orient 3: blue on left", c3 and is_blue(c3[0]))
    check("orient 3: red on right", c3 and is_red(c3[-1]))

    if fails:
        print(f"{len(fails)} failure(s): {fails}")
        sys.exit(1)
    print("EXIF orientation: all checks passed")


if __name__ == "__main__":
    main()