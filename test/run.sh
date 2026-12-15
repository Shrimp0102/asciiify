#!/bin/sh
# Smoke tests for asciiify. Requires ffmpeg to generate test images
# (skipped gracefully if absent); color-accuracy check needs python3+PIL.
set -eu
cd "$(dirname "$0")/.."
BIN="${BIN:-./asciiify}"
CHAFA="${CHAFA:-chafa}"
export BIN CHAFA
# Run a python check with output captured; dump it to stderr on failure so
# CI logs carry real diagnostics (e.g. sanitizer reports) instead of just
# the verdict.
run_py() {
    _log=$(mktemp)
    _rc=0
    "$@" >"$_log" 2>&1 || _rc=$?
    if [ "$_rc" -ne 0 ]; then
        echo "----- output of: $* -----" >&2
        cat "$_log" >&2
    fi
    rm -f "$_log"
    return "$_rc"
}
GEN=test/gen
OUT=test/out
mkdir -p "$GEN" "$OUT"

fail() { echo "FAIL: $1" >&2; exit 1; }
pass() { echo "ok: $1"; }

[ -x "$BIN" ] || fail "binary missing (run make first)"

# --- CLI behavior ---
$BIN --help >/dev/null || fail "--help exit code"
pass "--help"
$BIN --version >/dev/null || fail "--version"
pass "--version"
$BIN nonexistent.png >/dev/null 2>&1 && fail "missing file should fail"
pass "missing file rejected"
$BIN >/dev/null 2>&1 && fail "no args should fail"
pass "no-args rejected"
$BIN -w -5 test/gen/testsrc.png >/dev/null 2>&1 && fail "negative cols should fail"
pass "negative cols rejected"
$BIN -m bogus test/gen/testsrc.png >/dev/null 2>&1 && fail "bad mode should fail"
pass "bad mode rejected"

if command -v ffmpeg >/dev/null 2>&1; then
    [ -f "$GEN/testsrc.png" ] || ffmpeg -v error -f lavfi -i "testsrc2=size=640x480:rate=1" -frames:v 1 "$GEN/testsrc.png" -y
    [ -f "$GEN/bars.png" ] || ffmpeg -v error -f lavfi -i "smptebars=size=640x480" -frames:v 1 "$GEN/bars.png" -y
    [ -f "$GEN/mandelbrot.png" ] || ffmpeg -v error -f lavfi -i "mandelbrot=size=960x640" -frames:v 1 "$GEN/mandelbrot.png" -y
    [ -f "$GEN/diagA.png" ] || ffmpeg -v error -f lavfi -i "color=c=black:s=640x480,format=gray,geq=lum='if(gt(X+Y,560),255,0)'" -frames:v 1 "$GEN/diagA.png" -y
    [ -f "$GEN/diagB.png" ] || ffmpeg -v error -f lavfi -i "color=c=black:s=640x480,format=gray,geq=lum='if(gt(4*Y,3*X),255,0)'" -frames:v 1 "$GEN/diagB.png" -y
fi

if [ -f "$GEN/testsrc.png" ]; then
    IMG="$GEN/testsrc.png"

    # grid geometry: 640x480, 80 cols, aspect 2 -> 30 rows
    ROWS=$($BIN -w 80 "$IMG" | wc -l)
    [ "$ROWS" -eq 30 ] || fail "expected 30 rows, got $ROWS"
    pass "grid geometry (80 cols -> 30 rows)"

    # truecolor emits SGR sequences (ESC built portably: dash lacks $'...')
    ESC=$(printf '\033')
    $BIN -w 40 "$IMG" | grep -q "${ESC}\[38;2;" || fail "no truecolor SGR found"
    pass "truecolor SGR present"

    # stdin pipe
    cat "$GEN/bars.png" | $BIN -w 40 - >/dev/null || fail "stdin pipe failed"
    pass "stdin pipe"

    # all modes run
    for m in truecolor bgfill 256 luma halfblock; do
        $BIN -w 40 -m "$m" "$IMG" >/dev/null || fail "mode $m failed"
    done
    pass "all output modes"

    # custom ramp + invert + edges off
    $BIN -w 40 -r blocks -i -e 0 "$IMG" >/dev/null || fail "ramp/invert/edges flags failed"
    pass "ramp/invert/edges flags"

    # new ramps (dots = progressive braille)
    $BIN -w 40 -r dots -e 0 "$IMG" >/dev/null || fail "dots ramp failed"
    pass "dots ramp"

    # v0.2 features: dithering, preprocessing, alpha bg, median extractor
    $BIN -w 40 -d -e 0 "$IMG" >/dev/null || fail "--dither failed"
    $BIN -w 40 -d -i -e 0 "$IMG" >/dev/null || fail "--dither --invert failed"
    $BIN -w 40 --brightness 40 "$IMG" >/dev/null || fail "--brightness failed"
    $BIN -w 40 --contrast 180 "$IMG" >/dev/null || fail "--contrast failed"
    $BIN -w 40 --saturation 0 "$IMG" >/dev/null || fail "--saturation failed"
    $BIN -w 40 --bg 255,255,255 "$IMG" >/dev/null || fail "--bg failed"
    $BIN -w 40 --color-extractor median "$IMG" >/dev/null || fail "--color-extractor median failed"
    $BIN -w 40 --color-extractor average "$IMG" >/dev/null || fail "--color-extractor average failed"
    pass "v0.2 flags (dither/preprocess/bg/median)"

    # dithering must actually change the glyph texture
    $BIN -w 80 -m luma -e 0 "$IMG" > "$OUT/nodither.txt"
    $BIN -w 80 -m luma -e 0 -d "$IMG" > "$OUT/dither.txt"
    cmp -s "$OUT/nodither.txt" "$OUT/dither.txt" && fail "dither produced identical output"
    pass "dither changes texture"

    # v0.3: Bayer ordered dithering
    $BIN -w 80 -m luma -e 0 --dither=bayer "$IMG" > "$OUT/bayer.txt" || fail "--dither=bayer failed"
    cmp -s "$OUT/bayer.txt" "$OUT/dither.txt" && fail "bayer identical to fs"
    $BIN -w 80 -m luma -e 0 --dither=fs "$IMG" | cmp -s - "$OUT/dither.txt" || fail "--dither=fs differs from -d"
    $BIN --dither=nope "$IMG" >/dev/null 2>&1 && fail "bad dither method should fail"
    pass "bayer dither (texture, fs equivalence, validation)"

    # v0.3.1: blue-noise dither + bgfill interaction
    $BIN -w 80 -m luma -e 0 --dither=blue "$IMG" > "$OUT/blue.txt" || fail "--dither=blue failed"
    cmp -s "$OUT/blue.txt" "$OUT/bayer.txt" && fail "blue identical to bayer"
    cmp -s "$OUT/blue.txt" "$OUT/dither.txt" && fail "blue identical to fs"
    # --bg only sets the alpha-compositing color: both renders need
    # -m bgfill, and each command's success must be checked before the
    # glyph comparison so a renderer failure can't satisfy the difference.
    $BIN -w 60 -m bgfill --bg 30,30,40 "$IMG" > "$OUT/bg_plain.txt" || fail "bgfill render failed"
    $BIN -w 60 -m bgfill --bg 30,30,40 --dither=blue "$IMG" > "$OUT/bg_dither.txt" || fail "bgfill dither render failed"
    cmp -s "$OUT/bg_plain.txt" "$OUT/bg_dither.txt" && fail "dither should affect bgfill glyphs"
    pass "blue-noise dither (distinct from fs/bayer, affects bgfill glyphs)"

    # v0.3: --plain glyph stream equals ANSI-stripped truecolor output
    $BIN -w 60 "$IMG" | awk '{gsub(/\033\[[0-9;]*m/,""); print}' > "$OUT/tc_glyphs.txt"
    $BIN -w 60 --plain "$IMG" > "$OUT/plain60.txt"
    cmp -s "$OUT/tc_glyphs.txt" "$OUT/plain60.txt" || fail "--plain glyphs differ from truecolor"
    pass "plain glyph equivalence"

    # v0.3: EXIF orientation + CIE76 quantizer (need python3 + PIL)
    if command -v python3 >/dev/null 2>&1 && python3 -c "import PIL" >/dev/null 2>&1; then
        run_py python3 test/test_exif.py || fail "EXIF orientation test"
        pass "EXIF orientation"
        run_py python3 test/test_quantize.py || fail "CIE76 quantizer test"
        pass "CIE76 256 quantizer"
    else
        echo "skip: EXIF/quantizer tests (need python3 + PIL)"
    fi

    # preprocessing must change the output
    $BIN -w 80 -m luma -e 0 "$IMG" > "$OUT/plain.txt"
    $BIN -w 80 -m luma -e 0 --brightness 60 "$IMG" > "$OUT/bright.txt"
    cmp -s "$OUT/plain.txt" "$OUT/bright.txt" && fail "--brightness had no effect"
    pass "preprocessing changes output"

    # invalid v0.2 arguments rejected
    $BIN --brightness 500 "$IMG" >/dev/null 2>&1 && fail "--brightness 500 should fail"
    $BIN --contrast 999 "$IMG" >/dev/null 2>&1 && fail "--contrast 999 should fail"
    $BIN --bg 300,0,0 "$IMG" >/dev/null 2>&1 && fail "--bg out of range should fail"
    $BIN --bg abc "$IMG" >/dev/null 2>&1 && fail "--bg malformed should fail"
    $BIN --color-extractor bogus "$IMG" >/dev/null 2>&1 && fail "bad extractor should fail"
    pass "v0.2 arg validation"

    # v0.3 quick wins: --plain, --gamma, huge-image guard, bgfill ink
    $BIN -w 40 --plain "$IMG" > "$OUT/plain_mode.txt" || fail "--plain failed"
    grep -q "$ESC" "$OUT/plain_mode.txt" && fail "--plain emitted ANSI"
    PLAIN_LINES=$(wc -l < "$OUT/plain_mode.txt")
    [ "$PLAIN_LINES" -eq 15 ] || fail "--plain geometry changed ($PLAIN_LINES lines)"
    pass "--plain (no ANSI, geometry intact)"

    $BIN -w 80 -m luma -e 0 "$IMG" > "$OUT/nogamma.txt"
    $BIN -w 80 -m luma -e 0 --gamma 2.2 "$IMG" > "$OUT/gamma.txt"
    cmp -s "$OUT/nogamma.txt" "$OUT/gamma.txt" && fail "--gamma had no effect"
    $BIN --gamma 0.1 "$IMG" >/dev/null 2>&1 && fail "--gamma 0.1 should fail"
    $BIN --gamma 99 "$IMG" >/dev/null 2>&1 && fail "--gamma 99 should fail"
    pass "--gamma (texture change + validation)"

    $BIN -w 40 -m bgfill "$IMG" > "$OUT/bgfill.txt"
    grep -q '38;2;230' "$OUT/bgfill.txt" && fail "bgfill still uses legacy gray ink"
    grep -q '38;2;30;30;30' "$OUT/bgfill.txt" && fail "bgfill still uses legacy gray ink"
    grep -q '38;2;255;255;255' "$OUT/bgfill.txt" || fail "bgfill white ink missing"
    pass "bgfill WCAG ink"

    # fixture: valid PNG header declaring 9000x9000 (81 MP, over the cap)
    $BIN -w 10 test/fixtures/huge_ihdr.png >/dev/null 2>&1 && fail "huge image should be rejected"
    pass "huge-image guard"

    # color accuracy (needs python3 + PIL; skip if absent)
    if command -v python3 >/dev/null 2>&1 && python3 -c "import PIL" >/dev/null 2>&1; then
        run_py python3 test/check_colors.py "$IMG" 100 --edges-off || fail "color accuracy check"
        run_py python3 test/check_colors.py "$GEN/mandelbrot.png" 120 || fail "color accuracy check (mandelbrot)"
        pass "color accuracy (exact cell averages)"
    else
        echo "skip: color accuracy check (python3/PIL unavailable)"
    fi

    # v0.4: --sharpen luma unsharp mask (texture change, color invariance, range validation)
    $BIN -w 80 -m luma -e 0 "$IMG" > "$OUT/sharp_base.txt"
    $BIN -w 80 -m luma -e 0 --sharpen 0.8 "$IMG" > "$OUT/sharp_on.txt"
    cmp -s "$OUT/sharp_base.txt" "$OUT/sharp_on.txt" && fail "--sharpen did not change glyph texture"
    $BIN -w 60 "$IMG" | grep -oE '38;2;[0-9]+;[0-9]+;[0-9]+' > "$OUT/sharp_sgr_base.txt"
    $BIN -w 60 --sharpen 0.8 "$IMG" | grep -oE '38;2;[0-9]+;[0-9]+;[0-9]+' > "$OUT/sharp_sgr_on.txt"
    cmp -s "$OUT/sharp_sgr_base.txt" "$OUT/sharp_sgr_on.txt" || fail "--sharpen altered truecolor SGR colors"
    $BIN --sharpen 2.5 "$IMG" >/dev/null 2>&1 && fail "--sharpen accepted 2.5 (>2.0)"
    $BIN --sharpen -0.5 "$IMG" >/dev/null 2>&1 && fail "--sharpen accepted -0.5 (<0)"
    $BIN --sharpen 2.0 "$IMG" >/dev/null 2>&1 || fail "--sharpen rejected boundary 2.0"
    pass "--sharpen (texture change + color invariance + range validation)"

    # v0.4: --perceptual CIE L* ramp indexing (texture change, color invariance)
    $BIN -w 80 -m luma -e 0 --perceptual "$IMG" > "$OUT/perc.txt"
    cmp -s "$OUT/sharp_base.txt" "$OUT/perc.txt" && fail "--perceptual did not change glyph texture"
    $BIN -w 60 --perceptual "$IMG" | grep -oE '38;2;[0-9]+;[0-9]+;[0-9]+' > "$OUT/perc_sgr.txt"
    cmp -s "$OUT/sharp_sgr_base.txt" "$OUT/perc_sgr.txt" || fail "--perceptual altered truecolor SGR colors"
    pass "--perceptual (texture change + color invariance)"

    # v0.4: 4-way edge orientation (diagonal glyphs classified by gradient angle)
    if [ -f "$GEN/diagA.png" ] && [ -f "$GEN/diagB.png" ]; then
        $BIN -w 120 -e 64 "$GEN/diagA.png" > "$OUT/diagA.txt"
        $BIN -w 120 -e 64 "$GEN/diagB.png" > "$OUT/diagB.txt"
        NA=$(grep -o '╱' "$OUT/diagA.txt" | wc -l)
        NB=$(grep -o '╱' "$OUT/diagB.txt" | wc -l)
        CA=$(grep -o '╲' "$OUT/diagA.txt" | wc -l)
        CB=$(grep -o '╲' "$OUT/diagB.txt" | wc -l)
        [ "$NA" -gt 0 ] || fail "anti-diagonal edge produced no slash glyph"
        [ "$CA" -eq 0 ] || fail "backslash glyph leaked onto anti-diagonal edge"
        [ "$CB" -gt 0 ] || fail "main-diagonal edge produced no backslash glyph"
        [ "$NB" -eq 0 ] || fail "slash glyph leaked onto main-diagonal edge"
        pass "4-way edges (slash/backslash orientation selectivity)"
    fi

    # v1.1.1 regression guard: the percentile agreement gate must not
    # suppress natural-image edges at the default threshold (a too-strict
    # gate once rendered zero edge glyphs on this photo-fraction fixture).
    if [ -f "$GEN/mandelbrot.png" ]; then
        $BIN -w 90 "$GEN/mandelbrot.png" > "$OUT/mandel_edge.txt"
        NE=$(grep -o '[╱╲▁▂▃▄▅▆▇█▉▊▋▌▍▎▏]' "$OUT/mandel_edge.txt" | wc -l)
        [ "$NE" -gt 30 ] || fail "edge sensitivity regression: only $NE edge glyphs at default threshold (want > 30)"
        pass "edge sensitivity at default threshold (mandelbrot fixture)"
    fi
fi

# --- regression fixes (fixtures are committed; no ffmpeg needed) ---

# sharpen overshoot outside [0,255] must be clamped before gamma: the
# dithered path used to feed pow() a negative base (NaN) and cast the
# result to int (UB, UBSan float-cast-overflow). Two-pixel black|white
# image, two-glyph ramp, edges off: luma 0 -> ' ', luma 255 -> '#',
# in both polarities, for every dither method.
[ -f test/fixtures/px2.png ] || fail "px2 fixture missing"
for d in fs bayer blue; do
    OUT_S=$($BIN -w 2 --plain -e 0 -r ' #' --sharpen 2 --gamma 2.2 --dither=$d test/fixtures/px2.png) || fail "sharpen+gamma+dither $d render failed"
    [ "$OUT_S" = " #" ] || fail "sharpen+gamma+dither $d glyphs: got [$OUT_S], want [ #]"
    OUT_S=$($BIN -w 2 --plain -e 0 -i -r ' #' --sharpen 2 --gamma 2.2 --dither=$d test/fixtures/px2.png) || fail "sharpen+gamma+dither $d (invert) render failed"
    [ "$OUT_S" = "# " ] || fail "sharpen+gamma+dither $d (invert) glyphs: got [$OUT_S], want [# ]"
done
pass "sharpen+gamma+dither clamp regression (fs/bayer/blue, both polarities)"

# -m luma emits Rec.709 gray regardless of --perceptual (which retargets
# glyph selection only): solid red is gray 54 with and without it.
[ -f test/fixtures/red.png ] || fail "red fixture missing"
RED_GRAY=$(printf '\033[38;2;54;54;54m')
$BIN -w 4 -m luma -e 0 test/fixtures/red.png > "$OUT/red_luma.txt" || fail "luma render failed"
grep -qF "$RED_GRAY" "$OUT/red_luma.txt" || fail "luma mode must emit gray 54 for solid red"
$BIN -w 4 -m luma -e 0 --perceptual test/fixtures/red.png > "$OUT/red_perc.txt" || fail "perceptual luma render failed"
grep -qF "$RED_GRAY" "$OUT/red_perc.txt" || fail "--perceptual must not change the luma SGR (still gray 54)"
cmp -s "$OUT/red_luma.txt" "$OUT/red_perc.txt" && fail "--perceptual should still change glyph selection"
pass "perceptual is glyph-only in -m luma (red -> gray 54 both ways)"

# oversized grids must be clean errors, not truncated casts or impractical
# allocations; -w 0 (auto width) and the one-row minimum stay intact.
$BIN -w 40000000 test/fixtures/px2.png >/dev/null 2>&1 && fail "oversized cols should be rejected"
$BIN -w 20000000 -a 0.0001 test/fixtures/px2.png >/dev/null 2>&1 && fail "oversized row count should be rejected"
$BIN -w 20000000 test/fixtures/px2.png >/dev/null 2>&1 && fail "oversized grid should be rejected"
$BIN -w 0 -e 0 test/fixtures/px2.png >/dev/null || fail "-w 0 (auto width) should still work"
pass "grid validation (cols/rows/cells bounds, -w 0 preserved)"

# stdout write failures must be reported with a nonzero status. A small
# render stays inside the stdio buffer, so /dev/full only surfaces at the
# final flush; a larger render fails during fwrite itself.
if [ -c /dev/full ]; then
    $BIN -w 2 --plain -e 0 test/fixtures/px2.png >/dev/full 2>"$OUT/full_err.txt" && fail "small render to /dev/full should fail"
    grep -q "asciiify:" "$OUT/full_err.txt" || fail "no error message for /dev/full (small render)"
    if [ -f "$GEN/testsrc.png" ]; then
        $BIN -w 100 "$GEN/testsrc.png" >/dev/full 2>"$OUT/full_err_big.txt" && fail "large render to /dev/full should fail"
        grep -q "asciiify:" "$OUT/full_err_big.txt" || fail "no error message for /dev/full (large render)"
    fi
    pass "stdout failure reporting (/dev/full)"
else
    echo "skip: /dev/full unavailable"
fi

# --- v1.2: --color policy (auto|always|never) ---
ESC=$(printf '\033')
$BIN --color bogus test/fixtures/px2.png >/dev/null 2>&1 && fail "--color should reject bad values"
pass "--color validation"

if [ -f "$GEN/testsrc.png" ]; then
    IMG="$GEN/testsrc.png"

    # --color never: glyphs only under any mode, identical to --plain
    $BIN -w 40 --color never "$IMG" > "$OUT/color_never.txt" || fail "--color never failed"
    grep -q "$ESC" "$OUT/color_never.txt" && fail "--color never emitted ANSI"
    $BIN -w 40 --plain "$IMG" | cmp -s - "$OUT/color_never.txt" || fail "--color never should equal --plain output"
    pass "--color never (glyphs only, == --plain)"

    # omitted flag keeps the historical behavior: SGR even when piped
    $BIN -w 40 "$IMG" > "$OUT/color_default.txt" || fail "default render failed"
    grep -q "$ESC" "$OUT/color_default.txt" || fail "default output lost its SGR"
    $BIN -w 40 --color always "$IMG" | cmp -s - "$OUT/color_default.txt" || fail "--color always should equal default output"
    $BIN -w 40 --plain --color always "$IMG" | grep -q "$ESC" && fail "--plain should win over --color always"
    pass "--color always == default piped; --plain wins"

    # --color auto piped (no TTY in the test env): plain text, == --plain
    $BIN -w 40 --color auto "$IMG" > "$OUT/color_auto_pipe.txt" || fail "--color auto failed"
    grep -q "$ESC" "$OUT/color_auto_pipe.txt" && fail "--color auto should be plain when piped"
    $BIN -w 40 --plain "$IMG" | cmp -s - "$OUT/color_auto_pipe.txt" || fail "auto-piped should equal --plain"
    pass "--color auto (plain when piped)"

    # auto on a real TTY: COLORTERM -> truecolor, *256color -> xterm-256,
    # dumb/NO_COLOR -> plain; -m 256 never upgrades. Runs the command with
    # stdout attached to a pty: script(1) when present, else python3's pty
    # (python3 is already a test dependency via check_colors.py).
    run_pty() {
        if command -v script >/dev/null 2>&1; then
            script -qec "$1" /dev/null > "$2" 2>/dev/null
        else
            python3 - "$1" > "$2" 2>/dev/null <<'PYEOF'
import pty, sys
sys.exit(pty.spawn(["/bin/sh", "-c", sys.argv[1]]))
PYEOF
        fi
    }
    if command -v script >/dev/null 2>&1 || command -v python3 >/dev/null 2>&1; then
        run_pty "env TERM=xterm-256color COLORTERM=truecolor $BIN -w 40 --color auto $IMG" "$OUT/tty_true.txt" || fail "pty run failed"
        grep -q "38;2;" "$OUT/tty_true.txt" || fail "auto on truecolor TTY should emit 38;2"
        run_pty "env -u COLORTERM TERM=xterm-256color $BIN -w 40 --color auto $IMG" "$OUT/tty_256.txt" || fail "pty run failed"
        grep -q "38;5;" "$OUT/tty_256.txt" || fail "auto on 256color TTY should emit 38;5"
        grep -q "38;2;" "$OUT/tty_256.txt" && fail "auto on 256color TTY should not emit truecolor"
        run_pty "env TERM=dumb COLORTERM=truecolor $BIN -w 40 --color auto $IMG" "$OUT/tty_dumb.txt" || fail "pty run failed"
        grep -q "$ESC" "$OUT/tty_dumb.txt" && fail "auto on dumb TERM should be plain"
        run_pty "env TERM=xterm-256color COLORTERM=truecolor NO_COLOR=1 $BIN -w 40 --color auto $IMG" "$OUT/tty_nc.txt" || fail "pty run failed"
        grep -q "$ESC" "$OUT/tty_nc.txt" && fail "NO_COLOR should disable color"
        run_pty "env TERM=xterm-256color COLORTERM=truecolor $BIN -w 40 -m 256 --color auto $IMG" "$OUT/tty_m256.txt" || fail "pty run failed"
        grep -q "38;5;" "$OUT/tty_m256.txt" || fail "-m 256 should emit 38;5"
        grep -q "38;2;" "$OUT/tty_m256.txt" && fail "-m 256 should never upgrade to truecolor"
        # halfblock under a 256-color TTY: both halves quantized
        run_pty "env -u COLORTERM TERM=xterm-256color $BIN -w 20 -m halfblock --color auto $IMG" "$OUT/hb_pty256.txt" || fail "pty run failed"
        grep -q "38;5;" "$OUT/hb_pty256.txt" || fail "halfblock on 256 TTY should emit 38;5"
        grep -q "38;2;" "$OUT/hb_pty256.txt" && fail "halfblock on 256 TTY should not emit truecolor"
        pass "--color auto TTY hints (truecolor/256/dumb/NO_COLOR; -m 256 + halfblock)"
    else
        echo "skip: pty tests (no script(1) or python3)"
    fi
fi

# --- v1.2: --preset small (adaptive edge gate) ---
$BIN --preset bogus test/fixtures/px2.png >/dev/null 2>&1 && fail "--preset should reject bad values"
pass "--preset validation"

if [ -f "$GEN/testsrc.png" ]; then
    # at 60 cols the preset changes glyph texture but every SGR value
    # and its order stay identical (the preset only retargets glyphs)
    $BIN -w 60 "$GEN/testsrc.png" > "$OUT/preset_off.txt" || fail "render failed"
    $BIN -w 60 --preset small "$GEN/testsrc.png" > "$OUT/preset_on.txt" || fail "preset render failed"
    cmp -s "$OUT/preset_off.txt" "$OUT/preset_on.txt" && fail "--preset small did not change glyphs at 60 cols"
    grep -oE '38;2;[0-9]+;[0-9]+;[0-9]+' "$OUT/preset_off.txt" > "$OUT/preset_sgr_off.txt"
    grep -oE '38;2;[0-9]+;[0-9]+;[0-9]+' "$OUT/preset_on.txt" > "$OUT/preset_sgr_on.txt"
    cmp -s "$OUT/preset_sgr_off.txt" "$OUT/preset_sgr_on.txt" || fail "--preset small changed SGR values"
    pass "--preset small (glyph texture changes, SGR sequence identical)"

    # edge sensitivity must not regress on detailed art
    if [ -f "$GEN/mandelbrot.png" ]; then
        $BIN -w 90 --preset small "$GEN/mandelbrot.png" > "$OUT/preset_mandel.txt" || fail "preset mandelbrot failed"
        NE=$(grep -o '[╱╲▁▂▃▄▅▆▇█▉▊▋▌▍▎▏]' "$OUT/preset_mandel.txt" | wc -l)
        [ "$NE" -gt 30 ] || fail "--preset small lost edge glyphs on mandelbrot ($NE)"
        pass "--preset small (edge sensitivity preserved)"
    fi
fi

# --- v1.2: halfblock mode (two-color U+2580) ---
# hand-checkable committed fixtures: 1x1 green, 2x2 red-over-blue,
# 2x3 red,red,blue (odd cell height)
$BIN -w 1 -m halfblock test/fixtures/hb2.png > "$OUT/hb2.out" || fail "halfblock render failed"
printf '\033[38;2;255;0;0m\033[48;2;0;0;255m\342\226\200\033[0m\n' > "$OUT/hb2.expect"
cmp -s "$OUT/hb2.out" "$OUT/hb2.expect" || fail "hb2: expected fg=red(255,0,0) bg=blue(0,0,255) U+2580 reset"
pass "halfblock 2x2 (fg=red top half, bg=blue bottom half)"

# odd cell height: the top half takes the extra row (red,red | blue)
$BIN -w 1 -m halfblock test/fixtures/hb3.png | cmp -s - "$OUT/hb2.expect" || fail "hb3 odd-height mismatch"
pass "halfblock odd height (top half gets extra row)"

# 1x1: the bottom half is empty, so bg reuses the top color
$BIN -w 1 -m halfblock test/fixtures/hb1.png > "$OUT/hb1.out" || fail "1x1 halfblock failed"
printf '\033[38;2;0;255;0m\033[48;2;0;255;0m\342\226\200\033[0m\n' > "$OUT/hb1.expect"
cmp -s "$OUT/hb1.out" "$OUT/hb1.expect" || fail "hb1 1x1 mismatch"
pass "halfblock 1x1 (bg reuses top color)"

if [ -f "$GEN/testsrc.png" ]; then
    $BIN -w 20 -m halfblock "$GEN/testsrc.png" > "$OUT/hb_tc.txt" || fail "halfblock render failed"
    grep -q "38;2;" "$OUT/hb_tc.txt" || fail "halfblock should emit fg truecolor"
    grep -q "48;2;" "$OUT/hb_tc.txt" || fail "halfblock should emit bg truecolor"
    $BIN -w 20 -m bgfill "$GEN/testsrc.png" > "$OUT/hb_bgfill.txt" || fail "bgfill render failed"
    cmp -s "$OUT/hb_tc.txt" "$OUT/hb_bgfill.txt" && fail "halfblock should differ from bgfill"
    pass "halfblock emits independent fg+bg; differs from bgfill"

    # --bg compositing applies before the half sampling
    if [ -f "$GEN/alpha.png" ]; then
        $BIN -w 30 -m halfblock "$GEN/alpha.png" > "$OUT/hb_alpha0.txt" || fail "halfblock alpha failed"
        $BIN -w 30 -m halfblock --bg 255,0,255 "$GEN/alpha.png" > "$OUT/hb_alpha1.txt" || fail "halfblock --bg failed"
        cmp -s "$OUT/hb_alpha0.txt" "$OUT/hb_alpha1.txt" && fail "--bg should change halfblock output"
        pass "halfblock respects --bg compositing"
    fi

    # glyph-only fallback: every line is U+2580, no ANSI at all
    $BIN -w 20 -m halfblock --color never "$GEN/testsrc.png" > "$OUT/hb_never.txt" || fail "halfblock never failed"
    grep -q "$ESC" "$OUT/hb_never.txt" && fail "halfblock --color never emitted ANSI"
    LC_ALL=C tr -d '\n\342\226\200' < "$OUT/hb_never.txt" | grep -q . && fail "halfblock plain stream should be all U+2580"
    pass "halfblock --color never (all U+2580, no ANSI)"
fi

# --- v1.3: braille mode + graphics protocols (need python3) ---
if command -v python3 >/dev/null 2>&1; then
    run_py python3 test/check_braille.py || fail "braille checks failed"
    pass "braille mode (U+2800 sub-cell glyphs, bypasses, color policy)"
    run_py python3 test/check_protocol.py || fail "protocol checks failed"
    pass "graphics protocols (kitty/iterm/sixel/auto)"
else
    echo "skip: braille/protocol checks (need python3)"
fi

# --- v1.4: QOI + baseline TIFF input (need python3; chafa optional) ---
if command -v python3 >/dev/null 2>&1; then
    run_py python3 test/check_formats.py \
        && pass "QOI + TIFF input formats (chafa acceptance + render identity)" \
        || fail "format checks failed"
else
    echo "skip: format checks (need python3)"
fi

# --- v1.5: dither controls (need python3) ---
if command -v python3 >/dev/null 2>&1; then
    run_py python3 test/check_dither.py \
        && pass "dither controls (--dither-intensity, --grain)" \
        || fail "dither control checks failed"
else
    echo "skip: dither control checks (need python3)"
fi

echo "ALL TESTS PASSED"