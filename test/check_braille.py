#!/usr/bin/env python3
"""Braille mode (-m braille): U+2800 glyphs from 2x4 thresholded
sub-cells, truecolor fg, bypasses edges/dither/sharpen, honors
--plain/--invert/--color."""
import os
import re
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.environ.get("BIN") or os.path.join(REPO, "asciiify")
FIX = os.path.join(REPO, "test", "bench", "fixtures")
TMP = os.path.join(REPO, "test", "out")

SGR = re.compile(rb"\x1b\[[0-9;]*m")


def run(args):
    r = subprocess.run([BIN] + args, capture_output=True)
    assert r.returncode == 0, r.stderr.decode()
    return r.stdout


def glyphs(out):
    """Strip SGR, return list of codepoints per cell (newline-separated)."""
    txt = SGR.sub(b"", out).decode("utf-8")
    cells = []
    for line in txt.splitlines():
        for ch in line:
            if ch != "\n":
                cells.append(ch)
    return cells


fails = 0


def check(name, cond, detail=""):
    global fails
    print(("ok: " if cond else "FAIL: ") + name + (f" ({detail})" if detail and not cond else ""))
    if not cond:
        fails += 1


# 1. all glyphs in the braille block U+2800..U+28FF
out = run(["-m", "braille", "-w", "40", os.path.join(FIX, "photo.png")])
gs = glyphs(out)
check("braille glyphs all in U+2800..U+28FF",
      all(0x2800 <= ord(c) <= 0x28FF for c in gs),
      f"bad: {[hex(ord(c)) for c in gs if not 0x2800 <= ord(c) <= 0x28FF][:5]}")
check("braille has some empty cells (U+2800) on dark photo",
      "\u2800" in "".join(gs))

# 2. gradient: dot count per cell increases left (dark) -> right (light)
out = run(["-m", "braille", "-w", "40", os.path.join(FIX, "gradient.png")])
lines = SGR.sub(b"", out).decode("utf-8").splitlines()
first, last = lines[0], lines[-1]


def dots(s):
    n = 0
    for ch in s:
        n += bin(ord(ch) - 0x2800).count("1")
    return n


check("gradient: right side denser than left",
      dots(last) > dots(first), f"{dots(first)} vs {dots(last)}")

# 3. --plain: no ANSI. (--plain replaces the mode with the ramp, like
#    every other mode — glyph choice follows opt.mode, not the policy.)
out = run(["-m", "braille", "--plain", "-w", "40", os.path.join(FIX, "photo.png")])
check("braille --plain has no ANSI", b"\x1b" not in out)

# 4. --invert flips dot polarity on a mid-gray image
#    (gradient midpoint cells: more dots when inverted)
out_a = run(["-m", "braille", "-w", "40", os.path.join(FIX, "gradient.png")])
out_b = run(["-m", "braille", "-i", "-w", "40", os.path.join(FIX, "gradient.png")])
ta = sum(dots(l) for l in SGR.sub(b"", out_a).decode().splitlines())
tb = sum(dots(l) for l in SGR.sub(b"", out_b).decode().splitlines())
check("--invert changes dot polarity", ta != tb, f"{ta} vs {tb}")

# 5. colors: truecolor SGR present, fg colors vary
out = run(["-m", "braille", "-w", "40", os.path.join(FIX, "photo.png")])
fgs = set(re.findall(rb"\x1b\[38;2;(\d+;\d+;\d+)m", out))
check("braille emits truecolor fg", len(fgs) > 10, f"{len(fgs)} distinct")

# 6. bypass: -e/-d/--sharpen must not change braille output
base = run(["-m", "braille", "-w", "40", os.path.join(FIX, "photo.png")])
for extra in (["-e", "200"], ["-dfs"], ["--sharpen", "1.5"]):
    out = run(["-m", "braille", "-w", "40"] + extra +
              [os.path.join(FIX, "photo.png")])
    check(f"braille bypasses {' '.join(extra)}", out == base)

# 7. --color never keeps the braille glyphs, strips ANSI (same contract
#    as halfblock: glyph choice follows opt.mode, color policy only
#    affects SGR emission).
out = run(["-m", "braille", "--color", "never", "-w", "40",
           os.path.join(FIX, "photo.png")])
check("braille --color never has no ANSI", b"\x1b" not in out)
check("braille --color never keeps braille glyphs",
      all(0x2800 <= ord(c) <= 0x28FF for c in glyphs(out)))

# 8. tiny image (1x1) doesn't crash (self-contained fixture)
import struct
import tempfile
import zlib


def write_png(path, w, h, rgb):
    def chunk(typ, data):
        return (struct.pack(">I", len(data)) + typ + data
                + struct.pack(">I", zlib.crc32(typ + data) & 0xFFFFFFFF))

    row = b"\x00" + bytes(rgb) * w
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n"
                + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(row * h))
                + chunk(b"IEND", b""))


tiny = os.path.join(TMP, "braille_tiny.png")
os.makedirs(TMP, exist_ok=True)
write_png(tiny, 1, 1, (255, 0, 0))
r = subprocess.run([BIN, "-m", "braille", tiny], capture_output=True)
check("braille tiny image ok", r.returncode == 0, r.stderr.decode()[:80])

print("ALL BRAILLE TESTS PASSED" if not fails else f"{fails} BRAILLE TEST FAILURES")
sys.exit(1 if fails else 0)