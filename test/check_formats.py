#!/usr/bin/env python3
"""check_formats.py — QOI + baseline TIFF input support (asciiify v1.4.0).

chafa reads QOI and TIFF; asciiify (stb_image) reads neither. This suite
validates the new dependency-free decoders two ways:

  1. chafa acceptance — chafa -f symbols must exit 0 on every generated
     file (the format is real and well-formed by chafa's own standard).
  2. render identity — asciiify must produce byte-identical output for a
     QOI/TIFF file and the equivalent PNG (same pixels, same pipeline),
     which proves the decoders reconstruct pixels exactly.

Negative tests check clean errors: truncated QOI, bad TIFF magic, and
Deflate-compressed TIFF (unsupported, must say so).
"""
import os
import random
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ASCIIIFY = os.environ.get("ASCIIIFY", os.path.join(ROOT, "asciiify"))
CHAFA = os.environ.get("CHAFA", "chafa")

PASS = 0
FAIL = 0
SKIP = 0


def check(name, cond, detail=""):
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"  ok   {name}")
    else:
        FAIL += 1
        print(f"  FAIL {name}" + (f" — {detail}" if detail else ""))


def skip(name):
    global SKIP
    SKIP += 1
    print(f"  skip {name}")


# ----------------------------------------------------------------------
# minimal PNG writer (reference input for identity comparisons)
# ----------------------------------------------------------------------

def write_png(path, w, h, pixels):
    """pixels: w*h (r,g,b,a) tuples, row-major."""
    raw = b"".join(
        b"\x00" + b"".join(bytes(px) for px in pixels[y * w:(y + 1) * w])
        for y in range(h)
    )

    def chunk(typ, data):
        c = struct.pack(">I", len(data)) + typ + data
        return c + struct.pack(">I", zlib.crc32(typ + data) & 0xFFFFFFFF)

    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(raw))
           + chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


# ----------------------------------------------------------------------
# QOI encoder (spec-anchored, qoiformat.org)
# ----------------------------------------------------------------------

def qoi_encode(w, h, pixels, channels=4):
    """pixels: w*h (r,g,b[,a]) tuples. Returns a valid QOI stream."""
    out = bytearray(b"qoif")
    out += struct.pack(">II", w, h)
    out += bytes([channels, 0])
    idx = [None] * 64
    state = {"run": 0}
    prev = None

    def hsh(pr, pg, pb, pa):
        return (pr * 3 + pg * 5 + pb * 7 + pa * 11) % 64

    def flush_run():
        while state["run"] > 0:
            n = min(state["run"], 62)
            out.append(0xC0 | (n - 1))
            state["run"] -= n

    for px in pixels:
        pr, pg, pb = px[0], px[1], px[2]
        pa = px[3] if (channels == 4 and len(px) > 3) else 255
        if channels == 3:
            pa = 255
        if prev is not None and (pr, pg, pb, pa) == prev and state["run"] < 62:
            state["run"] += 1
            continue
        flush_run()
        hh = hsh(pr, pg, pb, pa)
        if idx[hh] == (pr, pg, pb, pa):
            out.append(hh)  # QOI_OP_INDEX
        elif prev is not None:
            dr, dg, db = pr - prev[0], pg - prev[1], pb - prev[2]
            if -2 <= dr <= 1 and -2 <= dg <= 1 and -2 <= db <= 1:
                out.append(0x40 | ((dr + 2) << 4) | ((dg + 2) << 2)
                           | (db + 2))  # QOI_OP_DIFF
            elif -32 <= dg <= 31:
                drg, dbb = dr - dg, db - dg
                if -8 <= drg <= 7 and -8 <= dbb <= 7:
                    out.append(0x80 | (dg + 32))  # QOI_OP_LUMA
                    out.append(((drg + 8) << 4) | (dbb + 8))
                else:
                    out.append(0xFE if channels == 3 else 0xFF)
                    out += bytes([pr, pg, pb] + ([pa] if channels == 4 else []))
            else:
                out.append(0xFE if channels == 3 else 0xFF)
                out += bytes([pr, pg, pb] + ([pa] if channels == 4 else []))
        else:
            out.append(0xFE if channels == 3 else 0xFF)
            out += bytes([pr, pg, pb] + ([pa] if channels == 4 else []))
        idx[hh] = (pr, pg, pb, pa)
        prev = (pr, pg, pb, pa)
    flush_run()
    out += b"\x00" * 7 + b"\x01"  # end marker
    return bytes(out)


# ----------------------------------------------------------------------
# TIFF writer: encoders + IFD builder
# ----------------------------------------------------------------------

def _pack_row(vals, bps, be):
    fmt = ">" if be else "<"
    if bps == 8:
        return bytes(vals)
    if bps == 16:
        return struct.pack(fmt + "H" * len(vals), *vals)
    out = bytearray()  # MSB-first bit packing
    acc = 0
    nbits = 0
    for v in vals:
        acc = (acc << bps) | v
        nbits += bps
        while nbits >= 8:
            out.append((acc >> (nbits - 8)) & 0xFF)
            nbits -= 8
    if nbits:
        out.append((acc << (8 - nbits)) & 0xFF)
    return bytes(out)


def _rev8(b):
    return int(format(b, "08b")[::-1], 2)


def packbits_encode(data):
    out = bytearray()
    lit = bytearray()
    i = 0
    n = len(data)

    def flush_lit():
        if lit:
            out.append(len(lit) - 1)
            out.extend(lit)
            lit.clear()

    while i < n:
        r = 1
        while i + r < n and data[i + r] == data[i] and r < 128:
            r += 1
        if r >= 3:
            flush_lit()
            out.append(257 - r)  # signed (1 - r)
            out.append(data[i])
            i += r
        else:
            lit.append(data[i])
            i += 1
            if len(lit) == 128:
                flush_lit()
    flush_lit()
    return bytes(out)


def lzw_encode(data):
    """TIFF LZW: MSB-first codes, CLEAR=256, EOI=257. The encoder table
    expands one entry LATER than the decoder's rule (after storing entry
    (1<<nbits)-1, i.e. next >= 1<<nbits) so code widths stay in sync
    across the decoder's one-code lag — the Aldus off-by-one pairing."""
    table = {bytes([i]): i for i in range(256)}
    nxt = 258
    nbits = 9
    emit = []  # (code, width) pairs
    w = b""
    for byte in data:
        wl = w + bytes([byte])
        if wl in table:
            w = wl
        else:
            emit.append((table[w], nbits))
            if nxt < 4096:
                table[wl] = nxt
                nxt += 1
                if nxt == 4094:  # libtiff clears when the table fills
                    emit.append((256, nbits))
                    table = {bytes([i]): i for i in range(256)}
                    nxt = 258
                    nbits = 9
                elif nbits < 12 and nxt >= (1 << nbits):
                    nbits += 1
            w = bytes([byte])
    if w:
        emit.append((table[w], nbits))
    emit.append((257, nbits))  # EOI
    out = bytearray()
    acc = 0
    nacc = 0
    for code, width in emit:
        acc = (acc << width) | code
        nacc += width
        while nacc >= 8:
            out.append((acc >> (nacc - 8)) & 0xFF)
            nacc -= 8
    if nacc:
        out.append((acc << (8 - nacc)) & 0xFF)
    return bytes(out)


def tiff_write(w, h, samples, *, comp=1, be=False, photo=2, bps=8, spp=3,
               planar=1, fillorder=1, rps=None, cmap=None):
    """Baseline TIFF bytes. `samples` is a flat list of w*h*spp values:
    interleaved row-major for planar=1, plane-major for planar=2.
    Returns the file; asserts test-size constraints (SHORT tags fit)."""
    if rps is None or rps < 1:
        rps = h
    fmt = ">" if be else "<"

    # strip raw bytes
    strips = []
    if planar == 1:
        nrows = len(samples) // (w * spp)
        for i in range(0, nrows, rps):
            ns = min(rps, nrows - i)
            rowb = b""
            for y in range(ns):
                base = (i + y) * w * spp
                rowb += _pack_row(samples[base:base + w * spp], bps, be)
            strips.append(rowb)
    else:
        for s in range(spp):
            plane = samples[s * w * h:(s + 1) * w * h]
            for i in range(0, h, rps):
                ns = min(rps, h - i)
                rowb = b""
                for y in range(ns):
                    base = i * w + y * w
                    rowb += _pack_row(plane[base:base + w], bps, be)
                strips.append(rowb)

    if fillorder == 2:
        strips = [bytes(_rev8(b) for b in sb) for sb in strips]
    if comp == 32773:
        strips = [packbits_encode(sb) for sb in strips]
    elif comp == 5:
        strips = [lzw_encode(sb) for sb in strips]

    nstrips = len(strips)
    maxoff_guess = 8 + 2 + 12 * 12 + 4 + 4096 + sum(len(s) for s in strips)
    assert maxoff_guess < 65536 and nstrips < 65536

    # tag entries (ascending order)
    entries = []

    def short(tag, vals):
        vals = list(vals) if isinstance(vals, (list, tuple)) else [vals]
        entries.append((tag, 3, len(vals),
                        struct.pack(fmt + "H" * len(vals), *vals)))

    short(256, w)
    short(257, h)
    short(258, [bps] * spp)
    short(259, comp)
    short(262, photo)
    short(266, fillorder)
    short(273, [0] * nstrips)  # placeholder, fixed below
    short(277, spp)
    short(278, rps)
    short(279, [len(s) for s in strips])
    short(284, planar)
    if cmap is not None:
        short(320, cmap)
    entries.sort(key=lambda e: e[0])

    # layout: IFD at 8, external data, then strips
    ifd_size = 2 + 12 * len(entries) + 4
    cur = 8 + ifd_size
    ext_off = []
    for (tag, ty, cnt, vb) in entries:
        tsz = {1: 1, 3: 2, 4: 4}[ty]
        if cnt * tsz <= 4:
            ext_off.append(None)
        else:
            ext_off.append(cur)
            cur += len(vb)
    strip_off = []
    for sb in strips:
        strip_off.append(cur)
        cur += len(sb)

    # patch StripOffsets
    for i, (tag, ty, cnt, vb) in enumerate(entries):
        if tag == 273:
            entries[i] = (tag, ty, cnt,
                          struct.pack(fmt + "H" * nstrips, *strip_off))

    hdr = ((b"MM" if be else b"II") + struct.pack(fmt + "H", 42)
           + struct.pack(fmt + "I", 8))
    ifd = struct.pack(fmt + "H", len(entries))
    for i, (tag, ty, cnt, vb) in enumerate(entries):
        if ext_off[i] is None:
            val = vb + b"\x00" * (4 - len(vb))
        else:
            val = struct.pack(fmt + "I", ext_off[i])
        ifd += struct.pack(fmt + "HHI", tag, ty, cnt) + val
    ifd += struct.pack(fmt + "I", 0)
    body = b"".join(vb for i, (tag, ty, cnt, vb) in enumerate(entries)
                    if ext_off[i] is not None)
    return hdr + ifd + body + b"".join(strips)


# ----------------------------------------------------------------------
# test images
# ----------------------------------------------------------------------

def img_gradient(w, h):
    return [((x * 255) // max(w - 1, 1),
             (y * 255) // max(h - 1, 1),
             ((x + y) * 255) // max(w + h - 2, 1), 255)
            for y in range(h) for x in range(w)]


def img_noise(w, h, seed=7):
    rnd = random.Random(seed)
    return [(rnd.randrange(256), rnd.randrange(256), rnd.randrange(256), 255)
            for _ in range(w * h)]


def img_solid(w, h, rgb=(200, 30, 90)):
    return [(*rgb, 255)] * (w * h)


def img_alpha(w, h):
    return [((x * 255) // max(w - 1, 1), (y * 255) // max(h - 1, 1),
             128, (x * 255) // max(w - 1, 1))
            for y in range(h) for x in range(w)]


def render(path, extra=()):
    r = subprocess.run([ASCIIIFY, *extra, path], capture_output=True)
    return r.returncode, r.stdout, r.stderr


def chafa_ok(path):
    try:
        r = subprocess.run([CHAFA, "-f", "symbols", "-s", "40x20", path],
                           capture_output=True)
    except FileNotFoundError:
        return None, "chafa not installed"
    return r.returncode == 0, r.stderr.decode(errors="replace")


def chafa_check(name, path):
    """Acceptance check; skipped (not failed) when chafa is absent."""
    ok, err = chafa_ok(path)
    if ok is None:
        skip(f"chafa accepts {name} (chafa not installed)")
    else:
        check(f"chafa accepts {name}", ok, err[:120])


def main():
    if not os.path.exists(ASCIIIFY):
        print(f"binary not found: {ASCIIIFY}")
        return 1
    tmp = tempfile.mkdtemp(prefix="asciiify-formats-")
    W, H = 24, 16

    # ---------- QOI ----------
    print("QOI:")
    cases = {
        "gradient": img_gradient(W, H),
        "noise": img_noise(W, H),
        "solid": img_solid(W, H),
        "alpha": img_alpha(W, H),
    }
    for name, pixels in cases.items():
        qpath = os.path.join(tmp, f"qoi_{name}.qoi")
        ppath = os.path.join(tmp, f"qoi_{name}.png")
        with open(qpath, "wb") as f:
            f.write(qoi_encode(W, H, pixels, channels=4))
        write_png(ppath, W, H, pixels)
        chafa_check(f"qoi {name}", qpath)
        rc1, out1, err1 = render(qpath)
        rc2, out2, _ = render(ppath)
        check(f"qoi {name} renders (rc=0)", rc1 == 0, err1.decode()[:120])
        check(f"qoi {name} render == png render", out1 == out2 and rc1 == rc2,
              f"rc {rc1}/{rc2}, {len(out1)}/{len(out2)} bytes")

    # QOI RGB (3-channel): alpha forced to 255
    pix3 = [(r, g, b) for (r, g, b, a) in img_gradient(W, H)]
    qpath = os.path.join(tmp, "qoi_rgb3.qoi")
    ppath = os.path.join(tmp, "qoi_rgb3.png")
    with open(qpath, "wb") as f:
        f.write(qoi_encode(W, H, pix3, channels=3))
    write_png(ppath, W, H, [(r, g, b, 255) for (r, g, b) in pix3])
    chafa_check("qoi rgb (3ch)", qpath)
    rc1, out1, err1 = render(qpath)
    rc2, out2, _ = render(ppath)
    check("qoi rgb3 render == png render", out1 == out2 and rc1 == 0,
          err1.decode()[:120])

    # QOI 1x1
    qpath = os.path.join(tmp, "qoi_1x1.qoi")
    ppath = os.path.join(tmp, "qoi_1x1.png")
    with open(qpath, "wb") as f:
        f.write(qoi_encode(1, 1, [(9, 200, 40, 255)]))
    write_png(ppath, 1, 1, [(9, 200, 40, 255)])
    rc1, out1, err1 = render(qpath)
    rc2, out2, _ = render(ppath)
    check("qoi 1x1 render == png render", out1 == out2 and rc1 == 0,
          err1.decode()[:120])

    # truncated QOI -> clean error
    qpath = os.path.join(tmp, "qoi_trunc.qoi")
    full = qoi_encode(W, H, img_gradient(W, H))
    with open(qpath, "wb") as f:
        f.write(full[: len(full) // 2])
    rc, out, err = render(qpath)
    check("truncated qoi fails cleanly", rc != 0 and b"bad QOI" in err,
          f"rc={rc} err={err.decode()[:80]!r}")

    # bad magic
    qpath = os.path.join(tmp, "qoi_bad.qoi")
    with open(qpath, "wb") as f:
        f.write(b"NOPE" + full[4:])
    rc, out, err = render(qpath)
    check("qoi bad magic fails cleanly", rc != 0 and b"cannot load" in err,
          f"rc={rc} err={err.decode()[:80]!r}")

    # stdin path
    qpath = os.path.join(tmp, "qoi_stdin.qoi")
    with open(qpath, "wb") as f:
        f.write(qoi_encode(W, H, img_solid(W, H)))
    r = subprocess.run([ASCIIIFY, "-"], input=open(qpath, "rb").read(),
                       capture_output=True)
    rc_file, out_file, _ = render(qpath)
    check("qoi via stdin == via file", r.returncode == 0 and r.stdout == out_file,
          f"rc={r.returncode}")

    # ---------- TIFF: byte order, photometric, compression ----------
    print("TIFF:")

    def tiff_case(name, samples, png_pixels, _w=W, _h=H, **kw):
        tpath = os.path.join(tmp, f"tiff_{name}.tiff")
        ppath = os.path.join(tmp, f"tiff_{name}.png")
        with open(tpath, "wb") as f:
            f.write(tiff_write(_w, _h, samples, **kw))
        write_png(ppath, _w, _h, png_pixels)
        chafa_check(f"tiff {name}", tpath)
        rc1, out1, err1 = render(tpath)
        rc2, out2, _ = render(ppath)
        check(f"tiff {name} render == png render",
              out1 == out2 and rc1 == 0, err1.decode()[:140])

    # RGB 8-bit, little endian
    grad = img_gradient(W, H)
    tiff_case("rgb8_le", [c for px in grad for c in px[:3]], grad,
              _w=W, _h=H, be=False, photo=2, bps=8, spp=3)
    # RGB 8-bit, big endian
    tiff_case("rgb8_be", [c for px in grad for c in px[:3]], grad,
              _w=W, _h=H, be=True, photo=2, bps=8, spp=3)
    # grayscale 8-bit (photo 1)
    gray = [(v, v, v, 255) for (v, _, _, _) in
            [((x * 255) // max(W - 1, 1), 0, 0, 0) for y in range(H) for x in range(W)]]
    gray_samples = [v for (v, _, _, _) in gray]
    tiff_case("gray8", gray_samples, gray,
              _w=W, _h=H, photo=1, bps=8, spp=1)
    # WhiteIsZero (photo 0): samples stored inverted (0=white), decoder
    # inverts to get v — reference PNG is the un-inverted gray
    wiz_samples = [255 - v for (v, _, _, _) in gray]
    tiff_case("whiteiszero", wiz_samples, gray,
              _w=W, _h=H, photo=0, bps=8, spp=1)
    # RGB 16-bit: samples = v*257 so >>8 round-trips exactly
    s16 = []
    for (r, g, b, a) in grad:
        s16 += [r * 257, g * 257, b * 257]
    tiff_case("rgb16", s16, grad, _w=W, _h=H, photo=2, bps=16, spp=3)
    # palette 8-bit (cmap is PLANAR per TIFF 6.0: all reds, then greens,
    # then blues — verified against chafa's actual rendering)
    cmap = ([(i * 7) % 256 for i in range(256)]
            + [(i * 13) % 256 for i in range(256)]
            + [(i * 29) % 256 for i in range(256)])
    pal_idx = [((x * 15) // max(W - 1, 1) * 16 + (y % 8) * 2) % 256
               for y in range(H) for x in range(W)]
    pal_px = [(cmap[i], cmap[256 + i], cmap[512 + i], 255)
              for i in pal_idx]
    tiff_case("palette8", pal_idx, pal_px, _w=W, _h=H, photo=3, bps=8,
              spp=1, cmap=cmap)
    # palette 4-bit (bit-packed, planar cmap)
    cmap4 = []
    for ch in range(3):
        for i in range(16):
            cmap4.append((i * (37 + ch * 53)) % 256)
    pal4_idx = [((x + y) * 7) % 16 for y in range(H) for x in range(W)]
    pal4_px = [(cmap4[i], cmap4[16 + i], cmap4[32 + i], 255)
               for i in pal4_idx]
    tiff_case("palette4", pal4_idx, pal4_px, _w=W, _h=H, photo=3, bps=4,
              spp=1, cmap=cmap4)
    # multi-strip (rps=3 over h=16 -> strips 3,3,3,3,3,1)
    tiff_case("multistrip", [c for px in grad for c in px[:3]], grad,
              _w=W, _h=H, photo=2, bps=8, spp=3, rps=3)
    # PackBits (solid-ish data compresses)
    solid = img_solid(W, H, (10, 200, 60))
    tiff_case("packbits", [c for px in solid for c in px[:3]], solid,
              _w=W, _h=H, photo=2, bps=8, spp=3, comp=32773)
    # LZW gradient
    tiff_case("lzw", [c for px in grad for c in px[:3]], grad,
              _w=W, _h=H, photo=2, bps=8, spp=3, comp=5)
    # LZW noise (little dictionary reuse)
    noise = img_noise(W, H, seed=11)
    tiff_case("lzw_noise", [c for px in noise for c in px[:3]], noise,
              _w=W, _h=H, photo=2, bps=8, spp=3, comp=5)
    # LZW large + repetitive alphabet: forces table growth and CLEAR
    rnd = random.Random(3)
    LW, LH = 100, 200
    big = [((rnd.randrange(4) * 85) % 256, (rnd.randrange(4) * 85) % 256,
            (rnd.randrange(4) * 85) % 256, 255) for _ in range(LW * LH)]
    tiff_case("lzw_big_clear", [c for px in big for c in px[:3]], big,
              _w=LW, _h=LH, photo=2, bps=8, spp=3, comp=5, rps=25)
    # planar RGB
    planar_samples = []
    for ch in range(3):
        planar_samples += [px[ch] for px in grad]
    tiff_case("planar", planar_samples, grad, _w=W, _h=H, photo=2, bps=8,
              spp=3, planar=2)
    # FillOrder 2 (LSB-first bytes)
    tiff_case("fillorder2", gray_samples, gray, _w=W, _h=H, photo=1, bps=8,
              spp=1, fillorder=2)
    # planar + LZW + multistrip combo
    tiff_case("planar_lzw", planar_samples, grad, _w=W, _h=H, photo=2,
              bps=8, spp=3, planar=2, comp=5, rps=5)

    # Deflate -> clean unsupported error
    tpath = os.path.join(tmp, "tiff_deflate.tiff")
    with open(tpath, "wb") as f:
        f.write(tiff_write(W, H, [c for px in grad for c in px[:3]], comp=32946,
                           photo=2, bps=8, spp=3))
    rc, out, err = render(tpath)
    check("deflate tiff fails cleanly", rc != 0 and b"Deflate" in err,
          f"rc={rc} err={err.decode()[:100]!r}")

    # bad TIFF magic
    tpath = os.path.join(tmp, "tiff_bad.tiff")
    with open(tpath, "wb") as f:
        f.write(b"II\x2b\x00" + b"\x00" * 20)
    rc, out, err = render(tpath)
    check("tiff bad magic fails cleanly", rc != 0 and b"cannot load" in err,
          f"rc={rc} err={err.decode()[:80]!r}")

    # TIFF via stdin
    tpath = os.path.join(tmp, "tiff_stdin.tiff")
    with open(tpath, "wb") as f:
        f.write(tiff_write(W, H, [c for px in grad for c in px[:3]], photo=2,
                           bps=8, spp=3))
    r = subprocess.run([ASCIIIFY, "-"], input=open(tpath, "rb").read(),
                       capture_output=True)
    rc_file, out_file, _ = render(tpath)
    check("tiff via stdin == via file", r.returncode == 0 and r.stdout == out_file,
          f"rc={r.returncode}")

    print(f"\n{PASS} passed, {FAIL} failed"
          + (f", {SKIP} skipped" if SKIP else ""))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())