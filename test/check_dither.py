#!/usr/bin/env python3
"""asciiify v1.5.0 dither-control checks: --dither-intensity and --grain.

Self-contained: builds a gradient fixture, runs the binary (BIN env,
default ./asciiify), and verifies:

  * defaults are byte-identical to omitting the flags (regression guard:
    --dither-intensity 100 == --dither, --grain 0 == no grain)
  * intensity actually rescales the dither texture (fs / bayer / blue)
  * grain changes glyph selection, is deterministic run-to-run, and never
    touches emitted SGR colors (fidelity guarantee)
  * grain is ignored in halfblock/braille mode (no ramp to perturb)
  * both flags validate their 0-100 range
  * grain composes with --sharpen, --dither, and stdin input

Exit code: 0 if all pass, 1 otherwise.
"""
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib

BIN = os.environ.get("BIN", "./asciiify")
PASS = 0
FAIL = 0


def check(name, cond, detail=""):
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"  ok   {name}")
    else:
        FAIL += 1
        print(f"  FAIL {name}" + (f" — {detail}" if detail else ""))


def run(args, path=None, stdin_data=None):
    r = subprocess.run([BIN, *args] + ([path] if path and path != "-" else []),
                       capture_output=True,
                       input=stdin_data if stdin_data is not None else None)
    return r


def make_png(w, h, px):
    def chunk(t, d):
        c = t + d
        return struct.pack(">I", len(d)) + c + struct.pack(">I", zlib.crc32(c))
    raw = b"".join(
        b"\x00" + b"".join(bytes(v for v in px[y][x]) for x in range(w))
        for y in range(h))
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def sgr_stream(buf):
    return re.findall(rb"\x1b\[[0-9;]*m", buf)


def main():
    tmp = tempfile.mkdtemp(prefix="asciiify_dctl_")
    path = os.path.join(tmp, "grad.png")
    # smooth gradient: dither banding/diffusion is clearly visible, and a
    # small luma change flips glyphs (good grain detector)
    w, h = 96, 48
    px = [[[x * 255 // (w - 1), x * 255 // (w - 1), x * 255 // (w - 1)]
           for x in range(w)] for y in range(h)]
    with open(path, "wb") as f:
        f.write(make_png(w, h, px))

    def A(*args):
        r = run(["-w", "40", *args], path)
        assert r.returncode == 0, r.stderr.decode()[:200]
        return r.stdout

    base = A()

    # --- defaults unchanged (regression guard) ---
    for meth in ("fs", "bayer", "blue"):
        check(f"--dither={meth} --dither-intensity 100 == default",
              A("--dither=" + meth, "--dither-intensity", "100")
              == A("--dither=" + meth))
    check("--grain 0 == default", A("--grain", "0") == base)
    check("--dither --grain 0 == --dither",
          A("--dither", "--grain", "0") == A("--dither"))

    # --- intensity rescales the texture ---
    for meth in ("fs", "bayer", "blue"):
        check(f"--dither={meth} intensity 30 changes texture",
              A("--dither=" + meth, "--dither-intensity", "30")
              != A("--dither=" + meth))
        check(f"--dither={meth} intensity 0 changes texture",
              A("--dither=" + meth, "--dither-intensity", "0")
              != A("--dither=" + meth))
        check(f"--dither={meth} intensity 0 != intensity 100",
              A("--dither=" + meth, "--dither-intensity", "0")
              != A("--dither=" + meth, "--dither-intensity", "100"))
        check(f"--dither={meth} intensity keeps SGR identical",
              sgr_stream(A("--dither=" + meth, "--dither-intensity", "17"))
              == sgr_stream(A("--dither=" + meth)))

    # --- grain ---
    g50 = A("--grain", "50")
    check("--grain 50 changes glyph selection", g50 != base)
    check("--grain 50 is deterministic", g50 == A("--grain", "50"))
    check("--grain 100 != --grain 50",
          A("--grain", "100") != g50)
    check("--grain keeps SGR identical", sgr_stream(A("--grain", "90"))
          == sgr_stream(base))
    # grain actually moved glyphs (count differing cells via glyph stream)
    def glyphs(buf):
        return re.findall(rb"[^\x1b]*", buf)
    check("--grain 50 moves > 0 cells",
          sum(1 for a, b in zip(glyphs(base), glyphs(g50)) if a != b) > 0)

    # --- grain ignored where there is no ramp ---
    for mode in ("halfblock", "braille"):
        check(f"--grain ignored in {mode}",
              A("-m", mode, "--grain", "90") == A("-m", mode))
        check(f"--dither-intensity ignored in {mode}",
              A("-m", mode, "--dither-intensity", "10") == A("-m", mode))

    # --- grain composes ---
    check("--grain + --sharpen works",
          A("--sharpen", "0.5", "--grain", "50")
          != A("--sharpen", "0.5"))
    check("--grain + --dither works",
          A("--dither", "--grain", "40") != A("--dither"))
    check("--grain deterministic across stdin == file",
          run(["-w", "40", "--grain", "50", "-"], stdin_data=open(path, "rb").read()).stdout
          == g50)

    # --- validation ---
    for bad in ("101", "-1"):
        for flag in ("--dither-intensity", "--grain"):
            r = run([flag, bad], path)
            check(f"{flag} {bad} rejected", r.returncode == 1)
    for ok in ("0", "100"):
        for flag in ("--dither-intensity", "--grain"):
            r = run([flag, ok], path)
            check(f"{flag} {ok} accepted", r.returncode == 0)

    print(f"\n{PASS} passed, {FAIL} failed")
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())