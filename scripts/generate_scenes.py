#!/usr/bin/env python3
"""Procedurally generate nature / sky demo scenes for asciiify.

Every scene is drawn from scratch (no sourced artwork), so each rendered
demo is fully free to use with no attribution or share-alike obligations.
Committing this script proves provenance: anyone can regenerate the exact
demo images.

Run one scene at a time:
    python3 scripts/generate_scenes.py night   test/src/night.png
    python3 scripts/generate_scenes.py sunrise test/src/sunrise.png
    python3 scripts/generate_scenes.py day     test/src/day.png
"""
import math
import random
import sys

from PIL import Image, ImageDraw

W, H = 1200, 800


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def multi_gradient(d, w, h, stops):
    """Vertical gradient through stops = [(pos 0..1, (r,g,b)), ...]."""
    for y in range(h):
        t = y / (h - 1)
        c = stops[-1][1]
        for i in range(len(stops) - 1):
            p0, c0 = stops[i]
            p1, c1 = stops[i + 1]
            if p0 <= t <= p1:
                f = (t - p0) / (p1 - p0) if p1 > p0 else 0.0
                c = lerp(c0, c1, f)
                break
        d.line([(0, y), (w, y)], fill=c)


def radial_glow(layer, cx, cy, radius, color, peak=200):
    """Soft radial glow onto an RGBA layer (additive-ish alpha falloff)."""
    gd = ImageDraw.Draw(layer)
    steps = 40
    for i in range(steps, 0, -1):
        r = radius * i / steps
        a = int(peak * (1 - i / steps) ** 2)
        if a <= 0:
            continue
        gd.ellipse([cx - r, cy - r, cx + r, cy + r], fill=color + (a,))


def scatter_stars(d, w, h, n, seed, max_y=None, bright_max=255):
    rnd = random.Random(seed)
    for _ in range(n):
        x = rnd.randint(0, w - 1)
        y = rnd.randint(0, (max_y if max_y else h) - 1)
        b = rnd.randint(120, bright_max)
        tint = rnd.randint(0, 25)
        r = min(255, b)
        g = min(255, b - rnd.randint(0, 10))
        bl = min(255, b - tint // 2)
        rr = rnd.uniform(0.5, 2.2)
        d.ellipse([x - rr, y - rr, x + rr, y + rr], fill=(r, g, bl))


# ---------------------------------------------------------------------------
def scene_night():
    """Deep night sky: navy gradient, faint milky-way band, stars, full moon."""
    img = Image.new("RGB", (W, H))
    d = ImageDraw.Draw(img)
    multi_gradient(d, W, H, [
        (0.0, (6, 8, 26)),
        (0.6, (12, 18, 44)),
        (1.0, (24, 32, 62)),
    ])

    # faint milky-way band (diagonal soft glow)
    band = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    bd = ImageDraw.Draw(band)
    rnd = random.Random(7)
    for _ in range(220):
        # cluster along a diagonal from top-left to bottom-right
        t = rnd.random()
        cx = int(t * W)
        cy = int((1 - t) * H * 0.5 + H * 0.15 + rnd.gauss(0, 60))
        r = rnd.uniform(20, 70)
        a = rnd.randint(6, 16)
        bd.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(150, 170, 220, a))
    img = Image.alpha_composite(img.convert("RGBA"), band).convert("RGB")
    d = ImageDraw.Draw(img)

    # stars (denser near the band, sparser elsewhere)
    scatter_stars(d, W, H, 420, seed=11, bright_max=255)

    # full moon with glow, upper-right
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    radial_glow(glow, int(W * 0.78), int(H * 0.24), 150, (235, 230, 205), peak=120)
    img = Image.alpha_composite(img.convert("RGBA"), glow).convert("RGB")
    d = ImageDraw.Draw(img)
    mx, my, mr = int(W * 0.78), int(H * 0.24), 58
    d.ellipse([mx - mr, my - mr, mx + mr, my + mr], fill=(240, 236, 214))
    # a few subtle craters
    for (ox, oy, cr) in [(-18, -10, 9), (12, 16, 7), (20, -20, 5), (-6, 24, 6)]:
        d.ellipse([mx + ox - cr, my + oy - cr, mx + ox + cr, my + oy + cr],
                  fill=(222, 218, 198))
    return img


# ---------------------------------------------------------------------------
def scene_sunrise():
    """Sunrise: indigo->orange->gold gradient, glowing sun, mountain silhouettes."""
    img = Image.new("RGB", (W, H))
    d = ImageDraw.Draw(img)
    horizon = int(H * 0.66)
    multi_gradient(d, W, H, [
        (0.0, (38, 28, 78)),
        (0.35, (120, 55, 90)),
        (0.55, (214, 100, 70)),
        (0.66, (250, 178, 96)),
        (1.0, (250, 200, 120)),
    ])

    # sun glow + disc sitting on the horizon
    sx, sy = int(W * 0.5), horizon
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    radial_glow(glow, sx, sy, 230, (255, 210, 120), peak=170)
    img = Image.alpha_composite(img.convert("RGBA"), glow).convert("RGB")
    d = ImageDraw.Draw(img)
    sr = 74
    d.ellipse([sx - sr, sy - sr, sx + sr, sy + sr], fill=(255, 236, 170))

    # mountain silhouettes along the horizon (jagged, dark)
    rnd = random.Random(3)
    ridge = [(0, horizon)]
    x = 0
    base = horizon
    while x <= W:
        peak_h = rnd.randint(40, 170)
        ridge.append((x, base - peak_h))
        x += rnd.randint(70, 150)
        ridge.append((x, base - rnd.randint(0, 40)))
    ridge.append((W, horizon))
    ridge += [(W, H), (0, H)]
    d.polygon(ridge, fill=(28, 18, 40))

    # water below the horizon with a sun reflection column
    water = Image.new("RGB", (W, H - horizon))
    wd = ImageDraw.Draw(water)
    multi_gradient(wd, W, H - horizon, [
        (0.0, (210, 130, 80)),
        (1.0, (60, 40, 70)),
    ])
    img.paste(water, (0, horizon))
    d = ImageDraw.Draw(img)
    # shimmering reflection column under the sun
    for yy in range(horizon, H, 6):
        halfw = int(30 + (yy - horizon) * 0.25)
        a = max(0, 150 - (yy - horizon))
        col = lerp((255, 220, 150), (120, 70, 90), (yy - horizon) / (H - horizon))
        d.line([(sx - halfw, yy), (sx + halfw, yy)], fill=col, width=3)
    return img


# ---------------------------------------------------------------------------
def scene_day():
    """Daytime: blue sky, soft clouds, snow-capped layered mountains, lake."""
    img = Image.new("RGB", (W, H))
    d = ImageDraw.Draw(img)
    multi_gradient(d, W, H, [
        (0.0, (96, 156, 216)),
        (0.55, (150, 196, 232)),
        (0.72, (196, 220, 238)),
    ])

    # soft clouds (clusters of white ellipses)
    clouds = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    cd = ImageDraw.Draw(clouds)
    rnd = random.Random(5)
    for _ in range(9):
        cx = rnd.randint(0, W)
        cy = rnd.randint(int(H * 0.06), int(H * 0.3))
        for _ in range(rnd.randint(4, 8)):
            ox = rnd.randint(-70, 70)
            oy = rnd.randint(-18, 18)
            r = rnd.randint(24, 54)
            cd.ellipse([cx + ox - r, cy + oy - r * 0.6, cx + ox + r, cy + oy + r * 0.6],
                       fill=(252, 252, 250, rnd.randint(120, 190)))
    img = Image.alpha_composite(img.convert("RGBA"), clouds).convert("RGB")
    d = ImageDraw.Draw(img)

    # three mountain layers, far -> near, with snow caps on the far ones
    def mountain_layer(base_y, height, color, snow, seed, jag=120):
        rnd = random.Random(seed)
        pts = [(0, base_y)]
        x = 0
        while x <= W:
            pts.append((x, base_y - rnd.randint(height // 3, height)))
            x += rnd.randint(jag // 2, jag)
        pts.append((W, base_y))
        pts += [(W, H), (0, H)]
        d.polygon(pts, fill=color)
        if snow:
            # re-walk the ridge and add white caps near each peak
            rnd = random.Random(seed)
            x = 0
            prev = (0, base_y)
            while x <= W:
                px = x
                py = base_y - rnd.randint(height // 3, height)
                # snow cap triangle around the peak
                d.polygon([(px - 26, py + 30), (px, py), (px + 26, py + 30)],
                          fill=snow)
                x += rnd.randint(jag // 2, jag)

    mountain_layer(int(H * 0.62), 200, (120, 140, 170), (238, 242, 248), seed=21)
    mountain_layer(int(H * 0.70), 170, (86, 104, 130), None, seed=22)
    mountain_layer(int(H * 0.78), 120, (58, 74, 92), None, seed=23)

    # lake / valley foreground
    d.rectangle([0, int(H * 0.80), W, H], fill=(46, 70, 88))
    # subtle horizontal water lines
    for yy in range(int(H * 0.82), H, 10):
        d.line([(0, yy), (W, yy)], fill=(56, 82, 100), width=2)
    return img


SCENES = {
    "night": scene_night,
    "sunrise": scene_sunrise,
    "day": scene_day,
}


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in SCENES:
        print(f"usage: {sys.argv[0]} <{'|'.join(SCENES)}> <out.png>", file=sys.stderr)
        return 2
    name, out = sys.argv[1], sys.argv[2]
    img = SCENES[name]()
    img.save(out)
    print(f"wrote {out} ({name}, {W}x{H})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())