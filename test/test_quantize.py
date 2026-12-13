#!/usr/bin/env python3
"""xterm-256 quantizer test: the C quantizer must pick the palette
entry nearest in CIELAB delta-E (CIE76), matching this Python mirror.

For a grid of solid colors, renders 1x1 images in -m 256 mode and
compares the emitted 38;5;N index against the Python CIE76 nearest
neighbour over the same 240-entry palette (6x6x6 cube + gray ramp).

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


def srgb_lin(v):
    s = v / 255.0
    return s / 12.92 if s <= 0.04045 else ((s + 0.055) / 1.055) ** 2.4


def rgb2lab(r, g, b):
    R, G, B = srgb_lin(r), srgb_lin(g), srgb_lin(b)
    X = 0.4124564 * R + 0.3575761 * G + 0.1804375 * B
    Y = 0.2126729 * R + 0.7151522 * G + 0.0721750 * B
    Z = 0.0193339 * R + 0.1191920 * G + 0.9503041 * B
    Xn, Yn, Zn = 0.95047, 1.0, 1.08883
    e, k = 216.0 / 24389.0, 24389.0 / 27.0

    def f(t):
        return t ** (1.0 / 3.0) if t > e else (k * t + 16.0) / 116.0

    fx, fy, fz = f(X / Xn), f(Y / Yn), f(Z / Zn)
    return (116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz))


def build_palette():
    levels = [0, 95, 135, 175, 215, 255]
    pal = {}
    i = 16
    for ri in range(6):
        for gi in range(6):
            for bi in range(6):
                pal[i] = rgb2lab(levels[ri], levels[gi], levels[bi])
                i += 1
    for g in range(24):
        v = 8 + 10 * g
        pal[232 + g] = rgb2lab(v, v, v)
    return pal


PAL = build_palette()


def nn_lab(r, g, b):
    cl = rgb2lab(r, g, b)
    best, bd = None, float("inf")
    for idx, (L, a, bb) in PAL.items():  # insertion order = 16..255
        d = (cl[0] - L) ** 2 + (cl[1] - a) ** 2 + (cl[2] - bb) ** 2
        if d < bd:
            bd, best = d, idx
    return best


SAMPLES = [
    (255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255),
    (0, 0, 0), (128, 128, 128), (255, 128, 0), (128, 0, 255),
    (0, 128, 128), (255, 255, 0), (128, 0, 0), (0, 128, 0),
    (0, 0, 128), (64, 64, 64), (192, 192, 192), (250, 250, 250),
    (10, 10, 10), (200, 100, 50), (50, 100, 200), (100, 200, 50),
    (255, 0, 128), (128, 255, 0), (0, 255, 128), (32, 64, 96),
]


def main():
    tmp = tempfile.mkdtemp(prefix="asciiify_quant_")
    fails = []
    for n, (r, g, b) in enumerate(SAMPLES):
        p = os.path.join(tmp, f"c{n}.png")
        Image.new("RGB", (2, 2), (r, g, b)).save(p)
        out = subprocess.run(
            [BIN, "-w", "1", "-e", "0", "-m", "256", p],
            capture_output=True, text=True,
        )
        assert out.returncode == 0, out.stderr
        m = re.search(r"38;5;(\d+)m", out.stdout)
        if not m:
            fails.append(f"{(r,g,b)}: no 38;5 emitted")
            continue
        got = int(m.group(1))
        want = nn_lab(r, g, b)
        status = "ok" if got == want else "FAIL"
        if got != want:
            fails.append(f"{(r,g,b)}: got {got}, want {want}")
        print(f"{status}: ({r},{g},{b}) -> {got} (CIE76 nn: {want})")

    if fails:
        print(f"{len(fails)} failure(s)")
        sys.exit(1)
    print(f"xterm256 CIE76 quantizer: {len(SAMPLES)} colors matched")


if __name__ == "__main__":
    main()