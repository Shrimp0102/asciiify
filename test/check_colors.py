#!/usr/bin/env python3
"""Verify asciiify truecolor output matches source-image cell averages.

Mirrors the C implementation's cell geometry and rounding exactly, so any
mismatch is a real bug, not tolerance fuzz. Usage:

    python3 test/check_colors.py <image> [cols] [--edges-off]

Exit 0 = colors verified, 1 = mismatch or wrong grid.
"""
import os
import re
import subprocess
import sys
from pathlib import Path

try:
    from PIL import Image
except ImportError:
    print("SKIP: PIL not available", file=sys.stderr)
    sys.exit(0)

ANSI = re.compile(r"\x1b\[([0-9;]*)m")


def expected_rows(cols, w, h, aspect=2.0):
    return max(1, int(cols * h / w / aspect + 0.5))


def cell_bounds(i, n, size):
    """Mirror of the C cell mapping (integer truncation + upscale guard)."""
    a = int(i * size / n)
    b = int((i + 1) * size / n)
    if b <= a:
        b = a + 1
    if b > size:
        a, b = size - 1, size
    return a, b


def parse_output(text):
    """Return grid where grid[row][col] = (r,g,b) or None."""
    grid, row, cur = [], [], None
    i = 0
    while i < len(text):
        if text[i] == "\x1b":
            m = ANSI.match(text, i)
            if m is None:
                i += 1
                continue
            params = m.group(1)
            if params == "0":
                cur = None
            elif params.startswith("38;2;"):
                _, _, r, g, b = params.split(";")
                cur = (int(r), int(g), int(b))
            i = m.end()
            continue
        ch = text[i]
        i += 1
        if ch == "\n":
            if row:
                grid.append(row)
            row = []
            continue
        row.append(cur)
    if row:
        grid.append(row)
    return grid


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    edges_off = "--edges-off" in sys.argv
    if not args:
        print(__doc__)
        return 1
    img = args[0]
    cols = int(args[1]) if len(args) > 1 else 100

    here = Path(__file__).resolve().parent.parent
    # BIN lets the sanitized-build run exercise the same binary the suite
    # uses (run.sh passes BIN through, e.g. "./asciiify"); resolve so a
    # relative BIN works from any cwd.
    binary = Path(os.environ.get("BIN") or here / "asciiify").resolve()
    cmd = [str(binary), "-w", str(cols), "-m", "truecolor"]
    if edges_off:
        cmd += ["-e", "0"]
    cmd.append(img)
    out = subprocess.run(cmd, capture_output=True, text=True)
    if out.returncode != 0:
        print(f"FAIL: asciiify exited {out.returncode}: {out.stderr.strip()}")
        return 1

    im = Image.open(img).convert("RGB")
    w, h = im.size
    px = im.load()
    rows = expected_rows(cols, w, h)

    grid = parse_output(out.stdout)
    if len(grid) != rows:
        print(f"FAIL: grid rows {len(grid)} != expected {rows}")
        return 1
    for ri, row in enumerate(grid):
        if len(row) != cols:
            print(f"FAIL: row {ri} has {len(row)} cells, expected {cols}")
            return 1

    worst = 0
    worst_at = None
    mismatches = 0
    for cy in range(rows):
        py0, py1 = cell_bounds(cy, rows, h)
        for cx in range(cols):
            px0, px1 = cell_bounds(cx, cols, w)
            sr = sg = sb = 0
            for y in range(py0, py1):
                for x in range(px0, px1):
                    r, g, b = px[x, y]
                    sr += r
                    sg += g
                    sb += b
            cnt = (px1 - px0) * (py1 - py0)
            exp = ((sr + cnt // 2) // cnt,
                   (sg + cnt // 2) // cnt,
                   (sb + cnt // 2) // cnt)
            got = grid[cy][cx]
            if got is None:
                print(f"FAIL: cell ({cy},{cx}) has no color (missing SGR?)")
                return 1
            d = max(abs(a - b) for a, b in zip(exp, got))
            if d > worst:
                worst, worst_at = d, (cy, cx)
            if d > 1:
                mismatches += 1

    if mismatches:
        print(f"FAIL: {mismatches} cells off by more than 1 "
              f"(worst delta {worst} at {worst_at})")
        return 1
    print(f"OK: {cols}x{rows} grid, worst per-channel delta {worst} "
          f"({'exact' if worst == 0 else 'rounding-only'}) at {worst_at}")
    return 0


if __name__ == "__main__":
    sys.exit(main())