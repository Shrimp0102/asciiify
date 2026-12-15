#!/usr/bin/env python3
"""Deterministic benchmark fixtures for scripts/benchmark.py.

Writes test/bench/fixtures/*.png (committed, so the benchmark is
reproducible without ffmpeg or any network access):

  photo.png     colorful landscape scene (reuses generate_scenes.scene_day)
  lineart.png   black strokes on white: circles, diagonals, thick bars
  gradient.png  low-contrast smooth gray gradient (dithering hard case)
  icon.png      RGBA shape with real transparency (alpha compositing case)

Run:
    python3 scripts/gen_bench_fixtures.py
"""
import sys
from pathlib import Path

from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent.parent
OUT = HERE / "test" / "bench" / "fixtures"

sys.path.insert(0, str(HERE / "scripts"))
from generate_scenes import scene_day  # deterministic, committed


def make_lineart(w=640, h=480):
    """Black-on-white strokes: the case edge detection exists for."""
    img = Image.new("RGB", (w, h), (255, 255, 255))
    d = ImageDraw.Draw(img)
    for i, r in enumerate(range(30, 240, 34)):
        d.ellipse([w // 2 - r, h // 2 - r, w // 2 + r, h // 2 + r],
                  outline=(0, 0, 0), width=3 + (i % 3))
    for k in range(0, w, 90):
        d.line([(k, 0), (0, k)], fill=(0, 0, 0), width=4)
        d.line([(w - k, h), (w, h - k)], fill=(0, 0, 0), width=4)
    for y in range(40, h, 60):
        d.rectangle([w - 200, y, w - 40, y + 12], fill=(0, 0, 0))
    return img


def make_gradient(w=640, h=480):
    """Low-contrast 100..160 gray gradient: banding-prone, no real edges."""
    lo, hi = 100, 160
    img = Image.new("L", (w, h))
    px = img.load()
    assert px is not None
    for y in range(h):
        for x in range(w):
            v = lo + (hi - lo) * (0.7 * x / (w - 1) + 0.3 * y / (h - 1))
            px[x, y] = int(v + 0.5)
    return img.convert("RGB")


def make_icon(w=320, h=320):
    """RGBA icon with fully transparent surround and solid shapes."""
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.ellipse([20, 20, w - 20, h - 20], fill=(230, 60, 60, 255))
    d.polygon([(w // 2, 70), (w - 90, h - 80), (90, h - 80)],
              fill=(255, 205, 60, 255))
    d.rectangle([w // 2 - 25, h // 2, w // 2 + 25, h - 40],
                fill=(60, 130, 230, 255))
    return img


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    scene_day().save(OUT / "photo.png")
    make_lineart().save(OUT / "lineart.png")
    make_gradient().save(OUT / "gradient.png")
    make_icon().save(OUT / "icon.png")
    for p in sorted(OUT.iterdir()):
        print(f"{p.name}: {p.stat().st_size} bytes")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())