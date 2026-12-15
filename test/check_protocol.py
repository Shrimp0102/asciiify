#!/usr/bin/env python3
"""Graphics protocol checks (--protocol kitty/iterm/sixel/auto).

Self-contained: fixtures are the committed bench PNGs plus hand-written
PPM/PNG files (no PIL dependency). The sixel decoder below is a minimal
DEC SCS decoder used to verify the encoder's output end-to-end.
"""
import base64
import os
import re
import struct
import subprocess
import sys
import zlib

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.environ.get("BIN") or os.path.join(REPO, "asciiify")
FIX = os.path.join(REPO, "test", "bench", "fixtures")
TMP = os.path.join(REPO, "test", "out")
os.makedirs(TMP, exist_ok=True)

fails = 0


def check(name, cond, detail=""):
    global fails
    print(("ok: " if cond else "FAIL: ") + name
          + (f" ({detail})" if detail and not cond else ""))
    if not cond:
        fails += 1


def run(args, env=None, stdin=None):
    return subprocess.run([BIN] + args, capture_output=True, env=env,
                          input=stdin)


# ---------- minimal PNG / PPM writers ----------

def write_png(path, w, h, rgb):
    def chunk(typ, data):
        return (struct.pack(">I", len(data)) + typ + data
                + struct.pack(">I", zlib.crc32(typ + data) & 0xFFFFFFFF))

    row = b"\x00" + bytes(rgb) * w
    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(row * h))
           + chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def write_ppm(path, w, h, rgb):
    with open(path, "wb") as f:
        f.write(f"P6\n{w} {h}\n255\n".encode())
        f.write(bytes(rgb) * w * h)


# ---------- minimal DEC sixel decoder ----------

def decode_sixel(data):
    """Decode a sixel DCS stream -> (w, h, palette, raster).

    palette: {pen: (r,g,b)} 0-255. raster[y][x] = pen index or None.
    Handles '#pen' selects, '#pen;2;R;G;B' defs (percent values),
    0x3F-0x7E pixel chars, '!' run-length, '$' CR, '-' GNL.
    """
    m = re.search(rb'\x1bP0;1;0q"1;1;(\d+);(\d+)', data)
    if not m:
        raise ValueError("not a sixel DCS stream")
    W, H = int(m.group(1)), int(m.group(2))
    body = data[m.end():]
    end = body.find(b"\x1b\\")
    if end >= 0:
        body = body[:end]
    palette = {}
    raster = [[None] * W for _ in range(H)]
    band = col = 0
    pen = None
    i, n = 0, len(body)
    while i < n:
        c = body[i]
        ch = chr(c)
        if ch == "#":
            i += 1
            num = ""
            while i < n and 48 <= body[i] <= 57:
                num += chr(body[i])
                i += 1
            p = int(num)
            if body[i:i + 2] == b";2":
                i += 2
                vals = []
                for _ in range(3):
                    if body[i:i + 1] == b";":
                        i += 1
                    num = ""
                    while i < n and 48 <= body[i] <= 57:
                        num += chr(body[i])
                        i += 1
                    vals.append(int(num))
                palette[p] = tuple(min(255, v * 255 // 100) for v in vals)
                continue
            pen = p
            continue  # next char is pixel data
        if 0x3F <= c <= 0x7E:
            bits = c - 0x3F
            for b in range(6):
                if bits & (1 << b):
                    y = band * 6 + b
                    if y < H and col < W:
                        raster[y][col] = pen
            col += 1
            i += 1
            continue
        if ch == "!":
            i += 1
            num = ""
            while i < n and 48 <= body[i] <= 57:
                num += chr(body[i])
                i += 1
            cnt = int(num)
            if i < n and 0x3F <= body[i] <= 0x7E:
                bits = body[i] - 0x3F
                # one repetition = one COLUMN; the 6 bits are that
                # column's rows, so col advances once per repetition
                for _ in range(cnt):
                    if col < W:
                        for b in range(6):
                            if bits & (1 << b):
                                y = band * 6 + b
                                if y < H:
                                    raster[y][col] = pen
                    col += 1
                i += 1
            continue
        if ch == "$":
            col = 0
            i += 1
            continue
        if ch == "-":
            band += 1
            col = 0
            i += 1
            continue
        i += 1  # skip anything else (stray newlines etc.)
    return W, H, palette, raster


# ---------- kitty ----------

orig = open(os.path.join(FIX, "icon.png"), "rb").read()
r = run(["--protocol", "kitty", os.path.join(FIX, "icon.png")])
check("kitty: exit 0", r.returncode == 0, r.stderr.decode()[:80])
out = r.stdout
check("kitty: prefix", out.startswith(b"\x1b_Ga=T,f=100,q=2,"))
check("kitty: ends with ST", out.endswith(b"\x1b\\"))
m = re.match(rb"\x1b_Ga=T,f=100,q=2,m=(\d);", out)
check("kitty: m flag on first chunk", m is not None)
if m is not None:
    check("kitty: PNG passthrough byte-identical",
          base64.b64decode(out[m.end():-2]) == orig)

# multi-chunk: photo.png (~21 KB -> ~28 KB b64 -> several 4096 chunks)
photo = open(os.path.join(FIX, "photo.png"), "rb").read()
r = run(["--protocol", "kitty", os.path.join(FIX, "photo.png")])
out = r.stdout
parts = out.split(b"\x1b\\")
check("kitty multi: ends with ST", parts[-1] == b"")
chunks = parts[:-1]
check("kitty multi: >1 chunk", len(chunks) > 1, f"{len(chunks)}")
c0 = chunks[0]
hdr0, pay0 = c0.split(b";", 1)
check("kitty multi: first carries full codes + m=1",
      hdr0 == b"\x1b_Ga=T,f=100,q=2,m=1" and len(pay0) % 4 == 0)
mids = chunks[1:-1]
# NOTE: parts come from split on ST, so a middle part is
# "\x1b_Gm=1;" (7) + payload — no ST bytes included.
check("kitty multi: middles m=1, payload %4==0",
      all(c.startswith(b"\x1b_Gm=1;") and (len(c) - 7) % 4 == 0
          for c in mids), f"{len(mids)} mids")
hl, pl = chunks[-1].split(b";", 1)
check("kitty multi: last m=0", hl == b"\x1b_Gm=0")
reassembled = pay0 + b"".join(c.split(b";", 1)[1] for c in chunks[1:])
check("kitty multi: roundtrip identical",
      base64.b64decode(reassembled) == photo)

# stdin passthrough
r = run(["--protocol", "kitty", "-"], stdin=orig)
m = re.match(rb"\x1b_Ga=T,f=100,q=2,m=\d;", r.stdout)
check("kitty stdin: passthrough identical",
      m is not None and base64.b64decode(r.stdout[m.end():-2]) == orig)

# ---------- iterm ----------

r = run(["--protocol", "iterm", os.path.join(FIX, "icon.png")])
out = r.stdout
m = re.match(rb"\x1b]1337;File=inline=1;size=(\d+):", out)
check("iterm: header + size", m is not None and int(m.group(1)) == len(orig))
check("iterm: ends with BEL", out.endswith(b"\x07"))
check("iterm: payload identical",
      m is not None and base64.b64decode(out[m.end():-1]) == orig)

# ---------- re-encode path (non-PNG input) ----------

ppm = os.path.join(TMP, "proto_red.ppm")
write_ppm(ppm, 32, 32, (255, 0, 0))
r = run(["--protocol", "kitty", ppm])
m = re.match(rb"\x1b_Ga=T,f=100,q=2,m=\d;", r.stdout)
png = base64.b64decode(r.stdout[m.end():-2]) if m else b""
check("re-encode: output is a PNG", png[:8] == b"\x89PNG\r\n\x1a\n")
# decode it back with stb via asciiify itself: render it to plain text and
# confirm it loads (round-trip through the tool)
rt = os.path.join(TMP, "proto_rt.png")
with open(rt, "wb") as f:
    f.write(png)
r = run(["--plain", "-w", "4", rt])
check("re-encode: PNG loads back", r.returncode == 0, r.stderr.decode()[:80])

# ---------- sixel ----------

red_png = os.path.join(TMP, "proto_red.png")
write_png(red_png, 64, 64, (255, 0, 0))
r = run(["--protocol", "sixel", "-w", "16", red_png])
check("sixel solid: exit 0", r.returncode == 0, r.stderr.decode()[:80])
W, H, pal, ras = decode_sixel(r.stdout)
pens = set(p for row in ras for p in row)
check("sixel solid: dims", (W, H) == (128, 128), f"{W}x{H}")
check("sixel solid: single pen", len(pens) == 1, str(pens))
pen = next(iter(pens)) if len(pens) == 1 else None
check("sixel solid: pen is red",
      pen is not None and pal.get(pen) == (255, 0, 0),
      str(pal.get(pen) if pen is not None else None))
check("sixel solid: no None pixels",
      not any(p is None for row in ras for p in row))

r = run(["--protocol", "sixel", "-w", "32", os.path.join(FIX, "icon.png")])
W, H, pal, ras = decode_sixel(r.stdout)
check("sixel icon: decodable", (W, H) == (256, 256), f"{W}x{H}")
check("sixel icon: all pixels have a pen",
      not any(p is None for row in ras for p in row))
check("sixel icon: pens all in palette",
      all(p in pal for row in ras for p in row))
# palette entries match the xterm-256 cube formula. decode_sixel already
# converts the percent defs back to 0-255; cube levels round-trip exactly,
# the 8+10k gray ramp carries +/-1 LSB from percent rounding.
ok_pal = True
for p, (rr, gg, bb) in pal.items():
    if 16 <= p < 232:
        v = p - 16
        lv = [0, 95, 135, 175, 215, 255]
        exp = (lv[v // 36], lv[(v // 6) % 6], lv[v % 6])
        if any(abs(a - b) > 1 for a, b in zip((rr, gg, bb), exp)):
            ok_pal = False
    elif p >= 232:
        g = 8 + 10 * (p - 232)
        if any(abs(a - b) > 1 for a, b in zip((rr, gg, bb), (g, g, g))):
            ok_pal = False
check("sixel icon: palette matches xterm-256 formula", ok_pal)

# raster guard
r = run(["--protocol", "sixel", "-w", "4096", os.path.join(FIX, "icon.png")])
check("sixel: oversized raster rejected", r.returncode != 0
      and b"too large" in r.stderr)

# ---------- auto detection ----------

clean = {k: v for k, v in os.environ.items()
         if k not in ("KITTY_WINDOW_ID", "TERM_PROGRAM", "LC_TERMINAL",
                      "TERM", "COLORTERM")}
r = run(["--protocol", "auto", "-w", "20", os.path.join(FIX, "icon.png")],
        env=clean)
check("auto: falls back to symbols", b"\x1b_G" not in r.stdout
      and b"\x1b]1337" not in r.stdout and b"\x1bP" not in r.stdout)
check("auto: notes fallback on stderr",
      b"no graphics protocol detected" in r.stderr)

env = dict(clean, KITTY_WINDOW_ID="1")
r = run(["--protocol", "auto", os.path.join(FIX, "icon.png")], env=env)
check("auto: KITTY_WINDOW_ID -> kitty",
      r.stdout.startswith(b"\x1b_Ga=T,f=100,q=2,"))

env = dict(clean, TERM="xterm-kitty")
r = run(["--protocol", "auto", os.path.join(FIX, "icon.png")], env=env)
check("auto: TERM=xterm-kitty -> kitty",
      r.stdout.startswith(b"\x1b_Ga=T,f=100,q=2,"))

env = dict(clean, TERM_PROGRAM="iTerm.app")
r = run(["--protocol", "auto", os.path.join(FIX, "icon.png")], env=env)
check("auto: TERM_PROGRAM=iTerm.app -> iterm",
      r.stdout.startswith(b"\x1b]1337;File=inline=1;"))

env = dict(clean, LC_TERMINAL="iTerm.app")
r = run(["--protocol", "auto", os.path.join(FIX, "icon.png")], env=env)
check("auto: LC_TERMINAL=iTerm.app -> iterm",
      r.stdout.startswith(b"\x1b]1337;File=inline=1;"))

# ---------- CLI validation ----------

r = run(["--protocol", "bogus", os.path.join(FIX, "icon.png")])
check("protocol: unknown value rejected", r.returncode != 0)

# protocol bypasses symbol options (kitty output independent of -m/-e)
r1 = run(["--protocol", "kitty", os.path.join(FIX, "icon.png")])
r2 = run(["--protocol", "kitty", "-m", "256", "-e", "200", "--plain",
          os.path.join(FIX, "icon.png")])
check("protocol: symbol options ignored", r1.stdout == r2.stdout)

print("ALL PROTOCOL TESTS PASSED" if not fails
      else f"{fails} PROTOCOL TEST FAILURES")
sys.exit(1 if fails else 0)