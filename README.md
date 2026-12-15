# asciiify

Render any image as colored ASCII in your terminal. Single C file, no runtime
dependencies beyond libc, truecolor output, Scharr edge enhancement, dithering
(Floyd–Steinberg / ordered / blue-noise), braille mode, terminal graphics
protocols (kitty/iTerm2/sixel), built-in QOI + TIFF decoders, and glyph
clarity controls.

![asciiify: input vs output](docs/demo-hero.png)

*Left: the input (a Mandelbrot render). Right: `asciiify -w 110` — every cell
carries the source image's exact averaged color; edges are drawn with
directional block glyphs.*

## Features

- **Color-accurate by construction.** Each output cell's color is the box
  average of every source pixel inside it — no nearest-neighbor chroma loss.
  The test suite verifies the emitted colors match the source averages
  bit-for-bit. An optional median extractor (`--color-extractor median`)
  trades that guarantee for outlier-robust sampling.
- **Concrete edges.** Full-resolution Scharr gradients (rotationally
  symmetric), pooled per cell behind a 90th-percentile agreement gate floored
  at 4 pixels — lone hot pixels can't trigger false edges, yet thin real edges
  survive — rendered as directional eighth-block glyphs: vertical, horizontal,
  and diagonal, scaled by edge strength. Structure reads as ink instead of mush.
- **Glyph clarity controls.** `--sharpen N` unsharp-masks cell luma to boost
  contrast at region boundaries; `--perceptual` indexes the ramp by CIE L*
  instead of Rec.709 so dark midtones and shadows separate evenly. Both change
  only glyph selection — emitted colors stay bit-exact.
- **Floyd–Steinberg and Bayer dithering.** `--dither` diffuses quantization
  error across the cell grid; `--dither=bayer` uses ordered 8×8 thresholding
  for a finer, screen-door texture; `--dither=blue` uses a best-candidate
  blue-noise matrix for organic grain without Bayer's regular pattern.
  Emitted colors stay exact either way. `--dither-intensity N` (0–100)
  scales the diffusion/ordered offsets (0 = plain quantization), and
  `--grain N` (0–100) adds deterministic film grain to glyph luma —
  neither ever touches the emitted colors.
- **Preprocessing.** `--brightness`, `--contrast`, `--saturation` adjust the
  image before sampling; `--bg R,G,B` composites alpha transparency onto a
  background color instead of ignoring it.
- **Minimal resources.** One `.c` file, ~120 KB binary, no libraries beyond
  libc + libm, single pass over the image. A 4K frame renders in ~0.3 s.
- **Aspect-correct geometry.** Accounts for terminal glyphs being ~2:1
  (tunable with `--aspect`).
- **Six output modes** — truecolor, background-fill, xterm-256, luma,
  two-color half-block (`▀` with independent fg/bg per cell), and braille
  (U+2800 dots, 2×4 sub-cell thresholding).
- **Terminal graphics protocols.** `--protocol kitty|iterm|sixel|auto`
  emits the image itself over the terminal's graphics protocol — pixel-exact
  rendering, no glyph approximation. PNGs pass through byte-identical (kitty);
  anything else is re-encoded. `auto` detects the terminal from the
  environment and falls back to symbol rendering everywhere else.
- **Terminal color policy.** `--color auto|always|never` decouples color
  emission from mode: `auto` probes the terminal (TTY, `NO_COLOR`, `TERM`,
  `COLORTERM`) and downgrades truecolor → xterm-256 → plain text as needed;
  omitting the flag keeps the historical always-SGR behavior for scripts.
- **Small-output preset.** `--preset small` scales the edge threshold per
  cell with local contrast (Weber's law), keeping structure readable at
  40–80 columns — glyphs change, emitted colors stay bit-exact.
- **Five glyph ramps** — classic, blocks, simple, progressive-braille `dots`,
  or any custom string.
- **Built-in QOI and TIFF decoders.** QOI and baseline TIFF decode
  in-process with no library: uncompressed, PackBits, and LZW compression;
  1/8/16-bit samples; grayscale, RGB, RGBA, and palettized images; both byte
  orders; multi-strip and planar layouts; EXIF orientation. Corrupt or
  truncated files fail with a clean error instead of garbage output.
- **Works on anything stb_image decodes**: PNG, JPEG, BMP, TGA, GIF, PSD,
  HDR, and more — plus stdin, for piping video frames. JPEG EXIF orientation
  tags (phone/camera rotation) are applied automatically, so photos render
  upright.

## Demos

Edges on vs. off (Mandelbrot, 90 columns):

![edge comparison](docs/demo-edges.png)

Background-fill mode (`--mode bgfill`), which paints each cell's averaged
color as a solid block with a contrasting glyph on top:

![bgfill mode](docs/demo-bgfill.png)

Floyd–Steinberg dithering (`--dither`, luma mode, edges off) — error
diffusion turns flat ramp banding into smooth tonal gradation:

![dither comparison](docs/demo-dither.png)

The full pipeline on a landscape scene — input beside `asciiify -w 110`
(truecolor, Scharr edges on):

![landscape demo](docs/demo-landscape.png)

Nature and sky render especially well in ASCII — both procedurally
generated scenes and real photographs.

A generated night sky — navy gradient, scattered stars, and a full moon
(`scripts/generate_scenes.py`; truecolor, edges on):

![generated night sky](docs/demo-night.png)

A generated daytime mountain scene — clouds, snow-capped peaks, a lake:

![generated daytime mountains](docs/demo-day.png)

A real night sky: the Milky Way photographed from the ISS (NASA ISS044,
public domain — NASA Johnson Space Center). Star fields and dust lanes
survive terminal resolution remarkably well:

![NASA Milky Way](docs/demo-milkyway.png)

A real sunrise over Haleakalā, Maui (CC0 via Wikimedia Commons; photo by
Alice Donovan Rouse / Unsplash) — sky gradient, sun, and terrain detail.
Rendered in `bgfill` mode so the bright sky and sun keep their brightness
instead of fading to black (edges on):

![sunrise photograph](docs/demo-sunrise.png)

The Roman Space Telescope's first images (released 2026-12-07; NASA —
public domain) translate to ASCII remarkably well. The Orion Nebula —
glowing gas, dark dust lanes, and its bright core (truecolor, 100
columns):

![Roman Space Telescope — Orion Nebula](docs/demo-roman-orion.png)

The Roman Galactic Center — a dense star cloud the release describes as
holding roughly 300 million stars (truecolor, 100 columns):

![Roman Space Telescope — Galactic Center](docs/demo-roman-galactic-center.png)

How output quality changes with ASCII resolution: the same image (the
Orion Nebula) at 40, 90, 150, and 220 columns. Coarse settings collapse
it to a soft glow; more columns resolve individual stars and nebula
structure (`scripts/render_size_comparison.py`, truecolor):

![ASCII size comparison](docs/demo-size-comparison.png)

All four output modes on SMPTE bars (`--mode`, edges off):

![output modes](docs/demo-modes.png)

Glyph ramps (`--ramp`, luma mode) — the same scene in four texture
vocabularies:

![ramp comparison](docs/demo-ramps.png)

Preprocessing (`--saturation`, `--contrast`, `--brightness`) applied
before sampling:

![preprocessing](docs/demo-preprocess.png)

Plain text output — the same program, no color, in a code fence
(`asciiify -w 80`, Mandelbrot, ANSI stripped):

```text
xxxxxrrrrjjjjffffftttt/////\\\\\\||||||((((((((((((((((((||||\\\\\\////tttffffjjj
xxxxrrrjjjjfffffttt/////\\\\\\\\||||(((((((()))))))))))))((((((|||\\\\////tttffffj
xxrrrrjjjfffffttt////\\\\\\\||||((((((()))))))))))))))))))))))((((|||\\\\\///ttffff
xrrrjjjjffffttt////\\\\||||(((((())))))))))((((|\\\\|((())))))((((|||\\\\\///tttff
rrrjjjffffttt////\\\\|||(((((()))))))))((((|\/tjuuvvxjt\|(()))))((((||\\\\\///tttf
rrjjjfffftt////\\\\|||(((()))))))))((((||\/tfrnzUufnuzvrt\|(()))))(((|||\\\\\///tt
rjjjfffttt///\\\\||((((()))))))))(((|\\/tfrxucYUvjt▁tuUzurf/\(()))))(((||\\\\\///t
jjjfffttt///\\\|||((()))))))((((||\\/tfrnvzYUUYrf▁{▁▁fuUYzvnj/\(())))(((||\\\\\\\//t
jjfffttt//\\\|||((())))))((((|\/\/tfjrnucYYnrrjt/▁▁▁▁▁▁/fnccnzuf\(())))(((||\\\\///
jfffftt//\\||((())))))(((|\/fjxnnuvcXYUUnt▁▁▁▁▁▁WWM*▁▂▂▏▁▁▁xYnt\(())))((||\\\\\//
jffftt///\\||((()))))((|\/tjnzcXYUUUUJUzf\▁▏▁akoWWWMMMW##▏▂/nUcj/|())))(((||\\\\\/
ffftt///\\||((())))((|\/tjxvYUjfrrjjrjf\t▁▏bbaaa#MMMWWMMM#▁▏▏xYnt\(())))((||\\\\\/
ffftt//\\\|((()))((\/tjxucXUUc/j▁▂}▏▁(fr▁QCJL0mpk*#MWWM#oaa▏▏vYnf\(())))(((||\\\\/
ffftt//\\||(()))(\trnczYUUYxjtj▁]<>>?)/tzYUCLQOZwdh#WMadwZw▏fUznf\|())))(((||\\\\/
ffftt//\\||(())(|xccvrxxxjff▁▁▁ft|1▁uXUUCCCLLLQQQ0Omq▁zunxutzUcxf\|())))(((||\\\\
ffftt//\\||(()))(txcXzzXzznfj/\▁cCq##kp▎▏O0QLCJUXcn/[><_?[-{nUzxf\|())))(((||\\\\
ffftt//\\\|(()))((\/frnvzYUYvjt▁▁▁▁*▂▁▎▎xOOQLJYcnt)}-<iii>>▏▏zXnf\|())))(((||\\\\
ffftt///\\||(())))((|\/fjnvXUYfj//f///t/▁zzzurf({}]-+>>>ii▏▏nYnf\(())))(((||\\\\\/
jffftt//\\||(()))))((|\/tjxcYnuXXccXXcx/\▁n(\t/[[[]]?<>>~_▏fczxt\(()))(((||\\\\\/
jffftt///\\||((()))))((|\\tfxuvcczXYUUUcff\▎jt|--?[{{~+_}▏▏nUuf\|())))(((||\\\\//
jjffftt///\\||((())))))(((|\\/tfjrxnvzYUcf▁▂t▁▏|}-)\(▏▏frjfuzr/|())))(((||\\\\\//
jjjffftt///\\|||((()))))))(((||\\/tfjxncXYXXzu/f||▏▏ffcUUYcuj/|())))(((||\\\\\\\//
jjjfffftt///\\\\|||(((()))))))((((||\//fjxnvzYUcjt▏▂▏jXYcurf/\(())))(((||\\\\\\\///t
rjjjjfffttt///\\\\|||(((())))))))))(((|\\/tjrncYUnfftzXujt/|(()))))(((||\\\\\\\///tt
rrjjjjfffttt////\\\\|||((((()))))))))((((||\/tjnXunXzurt\|(()))))((((||\\\\\\\///ttf
rrrrjjjffffttt////\\\\||||((((())))))))))((((|\/fjjf/\|((()))))((((||\\\\\\\\///ttff
xxrrrjjjjffffttt////\\\\\\\||||(((((()))))))))))(((((((()))))))((((|||\\\\\///tttfff
```

## Install

Requires a C11 compiler (`cc`, `gcc`, or `clang`) and libc + libm — nothing
else. Image decoding is vendored
([stb_image](https://github.com/nothings/stb), public domain), so the whole
program is three source files. Works on Linux, macOS, and WSL.

**Quick install with curl** — download the latest release source, build, and
install to `/usr/local/bin`:

```sh
curl -fsSL https://github.com/Shrimp0102/asciiify/archive/refs/tags/v1.5.0.tar.gz | tar xz
cd asciiify-1.5.0
make
sudo make install
```

No `sudo`? Install into your home directory instead (no root needed):

```sh
make install PREFIX="$HOME/.local"    # -> ~/.local/bin/asciiify
```

**Try it without cloning** — fetch the three source files straight from the
repo and compile in place:

```sh
mkdir asciiify && cd asciiify
curl -fsSLO https://raw.githubusercontent.com/Shrimp0102/asciiify/v1.5.0/asciiify.c
curl -fsSLO https://raw.githubusercontent.com/Shrimp0102/asciiify/v1.5.0/stb_image.h
curl -fsSLO https://raw.githubusercontent.com/Shrimp0102/asciiify/v1.5.0/stb_image_write.h
cc -O2 -std=c11 -o asciiify asciiify.c -lm
./asciiify photo.jpg
```

To install a different version, swap `v1.5.0` for any tag
(`git ls-remote --tags https://github.com/Shrimp0102/asciiify.git` lists
them). The binary is ~120 KB with no runtime dependencies — copy it anywhere.

## Build from source

For development, clone the repo (test suite and demo scripts included):

```sh
git clone https://github.com/Shrimp0102/asciiify.git
cd asciiify
make            # builds ./asciiify
make test       # smoke tests + color-accuracy verification
sudo make install   # optional: /usr/local/bin
```

`make test` needs `ffmpeg` and `python3` + PIL for the full suite; those
checks skip gracefully when absent. Or a one-liner, no Makefile:

```sh
cc -O2 -std=c11 -o asciiify asciiify.c -lm
```

## Usage

```
asciiify [options] <image>
asciiify [options] -          # read image from stdin
```

| Flag | Description | Default |
| --- | --- | --- |
| `-w, --cols N` | output width in columns | terminal width (100 if piped) |
| `-a, --aspect R` | cell height : width ratio | `2.0` |
| `-e, --edges N` | edge threshold, 0–255 (0 disables) | `64` |
| `-m, --mode MODE` | `truecolor` \| `bgfill` \| `256` \| `luma` \| `halfblock` \| `braille` | `truecolor` |
| `-r, --ramp RAMP` | `classic` \| `blocks` \| `simple` \| `dots` \| custom string | `classic` |
| `-d, --dither[=fs\|bayer\|blue]` | dithering: Floyd–Steinberg (default), Bayer ordered, or blue noise | off |
| `--dither-intensity N` | dither strength 0–100; scales FS diffusion / ordered offsets | `100` |
| `--grain N` | film grain 0–100; deterministic noise on glyph luma | `0` |
| `-i, --invert` | invert the luminance mapping | off |
| `--brightness N` | brightness offset, −100…100 | `0` |
| `--contrast N` | contrast percent, 0…300 | `100` |
| `--saturation N` | saturation percent, 0…300 | `100` |
| `--bg R,G,B` | composite image alpha onto this color | alpha ignored |
| `--color-extractor E` | `average` \| `median` | `average` |
| `--gamma N` | midtone curve for glyph mapping, 0.2–5.0 (>1 lifts shadows) | `1.0` |
| `--sharpen N` | luma unsharp mask for glyph contrast, 0.0–2.0 | `0.0` |
| `--perceptual` | index the ramp by CIE L* instead of Rec.709 | Rec.709 |
| `--plain` | plain text: glyphs only, no ANSI escapes | off |
| `--color POLICY` | `auto` \| `always` \| `never` — ANSI color policy (see [Terminal color support](#terminal-color-support)) | historical: SGR per `--mode`, even when piped |
| `--preset NAME` | `small` — adaptive edge threshold for 40–80 column output (glyphs only; colors unchanged) | off |
| `--protocol P` | `auto` \| `kitty` \| `iterm` \| `sixel` \| `symbols` — terminal graphics protocol (see [Graphics protocols](#graphics-protocols)); bypasses symbol rendering | `symbols` |

Examples:

```sh
asciiify photo.jpg
asciiify -w 120 -e 96 photo.jpg
asciiify -m bgfill -r blocks photo.png
asciiify -d -m luma gradient.png        # dithered grayscale
asciiify --dither=bayer -m luma gradient.png  # ordered dither
asciiify --dither=blue -m luma gradient.png   # blue-noise grain
asciiify -d --dither-intensity 40 gradient.png  # weaker error diffusion
asciiify --grain 60 photo.jpg           # film grain on glyph luma
asciiify --contrast 140 --brightness 20 dark-photo.jpg
asciiify --bg 255,255,255 logo.png      # flatten transparency onto white
asciiify --gamma 1.8 dark-photo.jpg    # lift shadows in the glyph texture
asciiify --sharpen 0.6 photo.jpg       # boost glyph contrast at region edges
asciiify --perceptual photo.jpg        # CIE L* ramp indexing, even dark midtones
asciiify --plain -w 200 photo.jpg > ascii.txt   # no ANSI, safe for pipes/diffs
asciiify --color auto photo.jpg        # adapt color to the terminal
asciiify -m halfblock photo.png        # two colors per cell, max fidelity
asciiify -m braille photo.png         # U+2800 dots, 2x4 sub-cell detail
asciiify --preset small -w 60 icon.png # readable at small sizes
asciiify --protocol auto photo.png    # pixel-exact on kitty/iterm/sixel
asciiify --protocol sixel -w 80 logo.png
ffmpeg -i video.mp4 -frames:v 1 -f image2 - | asciiify -
```

Ramps are ordered dark → light. A custom ramp is any string of glyphs, e.g.
`-r "@%#*+=-:. "` or `-r "■◇○ "`.

## Output modes

- **`truecolor`** (default) — the averaged cell color is the glyph's
  foreground color (24-bit SGR). The ramp glyph supplies texture; the color
  supplies fidelity. Best on any truecolor terminal.
- **`bgfill`** — the averaged color is painted as the cell *background* and
  the glyph is drawn in white or black ink, whichever maximizes the WCAG 2.x
  contrast ratio against that background. Maximum color saturation;
  reads almost like a dithered photo.
- **`256`** — nearest xterm-256 color (6×6×6 cube or grayscale ramp), chosen
  by CIELAB delta-E (CIE76) so saturated hues quantize perceptually, not
  numerically. For
  terminals or pipes without truecolor.
- **`luma`** — grayscale truecolor; luminance only, no chroma.
- **`halfblock`** — every cell is `▀` (U+2580) with the cell's *top-half*
  box average as foreground and *bottom-half* average as background: two
  exact colors per character, the highest color resolution of any mode.
  Unlike `bgfill` (one averaged color painted as the cell background with a
  contrast glyph on top), halfblock samples both halves of the cell
  independently — no glyph texture, no edge pass, dithering and sharpening
  are skipped. Odd cell heights give the extra row to the top half; 1-row
  cells reuse the top color for the background. Under xterm-256 both halves
  quantize independently.
- **`braille`** — every cell is a U+2800 braille glyph: the cell is divided
  into a 2×4 grid of sub-cells, each thresholded against the cell's average
  luma (or inverted with `--invert`), and the eight bits select dots from the
  braille code point. The cell's average color is the glyph foreground. No
  edge pass, dithering, or sharpening — those operate on the symbol grid, so
  they're bypassed; `--plain`, `--color`, and `--invert` all apply. Highest
  spatial resolution of the symbol modes on fonts with braille glyphs.

## Graphics protocols

`--protocol` skips symbol rendering entirely and sends the *image* to the
terminal over its graphics protocol — pixel-exact, no glyph approximation:

| Protocol | Mechanism | Notes |
| --- | --- | --- |
| `kitty` | Kitty graphics protocol (APC `ESC_G`) | PNG sources pass through **byte-identical**; large images are chunked (4096 B base64 per APC, `m=1`/`m=0` flags) |
| `iterm` | iTerm2 inline images (OSC 1337) | single base64 blob, BEL-terminated |
| `sixel` | DEC Sixel | quantized to xterm-256 (delta-E nearest), palette defs emitted per stream; raster capped at 2048 cols / 16 MP |
| `symbols` | normal glyph rendering | explicit fallback |
| `auto` | detect, else `symbols` | `KITTY_WINDOW_ID`/`TERM=xterm-*kitty` → kitty; `TERM_PROGRAM`/`LC_TERMINAL` = iTerm → iterm; `TERM` containing `sixel` → sixel; otherwise symbol rendering with a note on stderr |

Non-PNG inputs (JPEG, BMP, …) are re-encoded to PNG in memory for kitty and
iterm. Protocol output ignores `-m`/`-r`/`-e`/`-d`/`--sharpen` (no symbol
grid exists); `-w` sets the target width for sixel and aspect correction.
Terminals that don't understand the sequence just ignore it — `auto` is the
safe default for scripts and pipes.

## Terminal color support

`--color` decides *whether* and *how richly* output is colored, separately
from `--mode`:

| Policy | Behavior |
| --- | --- |
| omitted | Historical behavior: SGR per `--mode`, even when piped — scripts that parse colored output keep working. |
| `always` | Same as omitted (force SGR on). |
| `never` | Glyphs only, identical to `--plain`, under any mode. |
| `auto` | Probe the environment, in order: stdout is a TTY (pipes/redirects → plain text, so scripts never receive stray SGR); `NO_COLOR` set → plain; `TERM=dumb` → plain; `COLORTERM=truecolor`/`24bit` → 24-bit SGR; `TERM=*256color` → xterm-256 SGR; otherwise plain. |

Under `auto` on a 256-color terminal, color modes downgrade to xterm-256
SGR (nearest palette entry, delta-E chosen); an explicit `-m 256` is never
upgraded to truecolor. `--plain` wins over every policy — it stays
glyphs-only.

## Choosing a mode

- **Default look, exact colors** → `truecolor` (default). Glyph texture +
  per-cell averaged color.
- **Photo-like saturation** → `bgfill`. Color as background, high-contrast
  glyph ink on top.
- **Maximum color fidelity per character** → `halfblock`. Two exact colors
  per cell; best for photos/icons on truecolor terminals, largest output.
- **Maximum detail per character** → `braille`. Eight thresholded sub-cells
  per glyph; best structure readability on braille-capable fonts.
- **Pixel-exact, no approximation** → `--protocol auto` on a kitty/iTerm2/
  sixel terminal; symbol rendering everywhere else.
- **No truecolor terminal** → `-m 256`, or `--color auto` from any mode.
- **Pipes, files, diffs** → `--color auto` (plain when piped) or `--plain`.
- **Small output (40–80 cols) where structure matters** → add
  `--preset small`; adaptive per-cell edge thresholds keep lines and
  boundaries readable without changing any emitted color.

Measured comparison against chafa (speed, memory, output size, previews):
[`test/bench/results.md`](test/bench/results.md) — reproduce with
`python3 scripts/benchmark.py`.

## How it works

1. **Decode** to RGBA8 — built-in decoders handle QOI and baseline TIFF;
   everything else goes through stb_image.
2. **Preprocess** (optional): composite alpha onto `--bg`, then apply
   contrast → brightness → saturation, clamped to 0–255.
3. **Grid**: split the image into `cols × rows` cells. Rows are scaled by the
   aspect ratio because terminal glyphs are about twice as tall as they are
   wide.
4. **Color**: each cell's RGB is the box average (or median) of all source
   pixels inside it. This is the color-correctness guarantee — downscaling by
   averaging preserves the mean color exactly, where nearest-neighbor sampling
   would pick one arbitrary pixel's color.
5. **Texture**: Rec.709 luma of the averaged color — or CIE L* with
   `--perceptual`, which spreads dark midtones more evenly — indexes a glyph
   ramp (dark → light), giving every cell a character weighted by brightness.
   `--sharpen N` can unsharp-mask that luma to boost contrast at region
   boundaries. With `--dither`, Floyd–Steinberg error diffusion (or Bayer ordered
   thresholding with `--dither=bayer`) runs across the cell grid
   first — only the glyph channel is dithered; emitted colors stay exact.
6. **Edges**: a 3×3 blur denoises luma, Scharr runs at *full resolution*,
   and each cell takes the **90th-percentile** gradient magnitude plus a 4-way
   direction. A cell fires when its percentile magnitude clears the threshold
   and enough pixels agree: at least 10% of the cell, capped at an absolute
   4-pixel floor so a thin edge crossing a large cell still fires while lone
   hot pixels don't. Cells above the threshold get a directional eighth-block
   glyph — `▏▎▍▌▋▊▉█` vertical, `▁▂▃▄▅▆▇█` horizontal, fixed-stroke `╱` `╲`
   diagonals — with fill level scaled by edge strength. Percentile pooling
   matters because edges are thin: averaging dilutes them, but a raw per-pixel
   max lets noise through.
7. **Emit**: ANSI SGR sequences are diff-tracked — a color code is only
   written when it changes — so output size scales with color transitions,
   not cell count.

## Performance

Measured with `gcc -O2`, single core, PNG decode included:

| Source | Output | Time | Peak memory |
| --- | --- | --- | --- |
| 640×480 | 200 cols | 0.013 s | 4 MB |
| 960×640 | 200 cols | 0.030 s | 6 MB |
| 3840×2160 | 200 cols | 0.29 s | 57 MB |

The binary is ~96 KB and has no runtime dependencies.

## Fonts

Edge glyphs use the Unicode Block Elements range (`▁▂▃▄▅▆▇█`, `▏▎▍▌▋▊▉█`)
and the Box Drawing diagonals `╱` `╲` (U+2571–U+2572), which most modern
monospace fonts include (Fira Code, JetBrains Mono, Iosevka, Cascadia, …).
The `dots` ramp uses Braille patterns (U+2800–U+28FF), also widely covered.
If you see tofu boxes, switch to a font with Block Elements / Braille coverage.

## Comparison

[chafa](https://github.com/hpjansson/chafa) and [jp2a](https://github.com/cacatoes/jp2a)
are excellent, feature-rich renderers. asciiify's niche is different: a
single-file C program with an edge-first rendering model and a test suite
that *proves* color fidelity — small enough to audit, embed, or vendor.

A reproducible head-to-head (same fixtures, matched dimensions and color
depth; versions, commands, elapsed time, peak memory, output bytes, and
side-by-side previews) lives in
[`test/bench/results.md`](test/bench/results.md). Reproduce with:

```sh
python3 scripts/gen_bench_fixtures.py   # deterministic fixtures
python3 scripts/benchmark.py            # chafa/jp2a optional; skipped if absent
```

Headline (80 columns, 5 reps, min elapsed): asciiify renders 1.6–8.5× faster
than chafa at matched grids with 14 MB peak RSS vs chafa's 18–22 MB, and its
diff-tracked SGR output is smaller than chafa's full-color output on every
fixture. chafa leads on AVIF/WebP/SVG input and 256-color compactness;
asciiify matches or leads on speed, color fidelity guarantees, footprint,
graphics protocols (kitty/iTerm2/sixel), braille output, and QOI/TIFF input.

## Tests

`make test` runs:

- CLI behavior (help, version, argument validation, exit codes)
- grid geometry (cols/rows/aspect math)
- SGR emission and stdin piping
- all output modes
- dithering (`fs`/`bayer`/`blue` — verifies the texture actually changes),
  preprocessing (brightness/contrast/saturation), alpha compositing (`--bg`),
  median extractor, braille `dots` ramp
- `--sharpen` and `--perceptual`: glyph texture changes while emitted truecolor
  SGR colors stay bit-identical; out-of-range `--sharpen` values are rejected
- sharpen + gamma + dither regression: overshoot outside 0–255 is clamped
  before gamma (no NaN float-to-int casts) under fs/bayer/blue dithering,
  run with UBSan `float-cast-overflow` in CI
- `-m luma` emits Rec.709 gray regardless of `--perceptual` (glyph-only),
  oversized grids are rejected cleanly, and stdout write failures
  (`/dev/full`) exit nonzero
- 4-way edge orientation: synthetic diagonal fixtures verify `╱`/`╲` are
  classified by gradient angle with no cross-talk
- edge sensitivity at the default threshold: photo-fraction fixtures must
  still produce directional edge glyphs (guards the percentile agreement gate)
- `--color` policy: `never` == `--plain`, `always` == default piped output,
  `auto` plain when piped; on a real pty, `auto` honors `COLORTERM`
  (truecolor), `TERM=*256color` (xterm-256), `TERM=dumb`/`NO_COLOR` (plain),
  and never upgrades `-m 256`
- `--preset small`: glyph texture changes at 60 columns while the emitted
  SGR color sequence stays byte-identical; edge sensitivity preserved on
  detailed art
- `halfblock`: hand-checkable 2×2 fixture verifies fg=red/bg=blue U+2580
  exactly; odd heights, 1×1 inputs, `--bg` compositing, xterm-256 downgrade,
  and the glyphs-only `--color never` fallback
- `braille`: every glyph in U+2800..U+28FF, gradient dot-density ordering,
  `--invert` polarity flip, `--color never` keeps glyphs while stripping
  ANSI, and `-e`/`-d`/`--sharpen` provably bypassed (byte-identical output)
- graphics protocols: kitty PNG passthrough byte-identical + multi-chunk
  framing (4096 B, `m` flags, base64 round-trip), iTerm2 size header +
  payload, sixel decoded end-to-end by an independent DEC SCS decoder
  (solid-color pens, xterm-256 palette formula), `auto` detection matrix
  (kitty/iTerm env vars, symbol fallback + stderr note), sixel raster cap,
  and symbol-option bypass
- QOI + TIFF input (`test/check_formats.py`): Python encoders emit spec-
  conforming fixtures — QOI (all six op codes, 3/4-channel) and baseline
  TIFF (both byte orders, uncompressed/PackBits/LZW incl. the Aldus
  off-by-one table expansion and KwKwK, 1/8/16-bit, gray/RGB/RGBA/palette,
  multi-strip, planar, FillOrder 2, WhiteIsZero) — each cross-checked for
  render identity against the equivalent PNG (byte-identical output), plus
  chafa acceptance checks (skipped when chafa is absent), stdin equality,
  and clean-failure checks for corrupt/truncated/unsupported files
- dither controls (`test/check_dither.py`): defaults byte-identical to
  omitting the flags, intensity rescales each dither method's texture,
  grain is deterministic and never changes emitted SGR colors, grain is
  ignored in halfblock/braille mode, range validation, stdin equality
- **color accuracy**: `test/check_colors.py` re-implements the cell geometry
  and rounding in Python, parses the emitted ANSI stream, and asserts every
  cell matches the source image's box average (currently exact, delta 0).

CI builds and runs the suite on every push (GitHub Actions, ubuntu-latest),
including a sanitized build with AddressSanitizer, UndefinedBehaviorSanitizer,
and float-cast-overflow checking.

## License

MIT — see [LICENSE](LICENSE). `stb_image.h` is vendored and public domain.