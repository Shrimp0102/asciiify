# asciiify

Render any image as colored ASCII in your terminal. Single C file, no runtime
dependencies beyond libc, truecolor output, Scharr edge enhancement, dithering
(Floyd–Steinberg / ordered / blue-noise), and glyph clarity controls.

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
  Emitted colors stay exact either way.
- **Preprocessing.** `--brightness`, `--contrast`, `--saturation` adjust the
  image before sampling; `--bg R,G,B` composites alpha transparency onto a
  background color instead of ignoring it.
- **Minimal resources.** One `.c` file, ~96 KB binary, no libraries beyond
  libc + libm, single pass over the image. A 4K frame renders in ~0.3 s.
- **Aspect-correct geometry.** Accounts for terminal glyphs being ~2:1
  (tunable with `--aspect`).
- **Four output modes** — truecolor, background-fill, xterm-256, luma.
- **Five glyph ramps** — classic, blocks, simple, progressive-braille `dots`,
  or any custom string.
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
program is two source files. Works on Linux, macOS, and WSL.

**Quick install with curl** — download the latest release source, build, and
install to `/usr/local/bin`:

```sh
curl -fsSL https://github.com/Shrimp0102/asciiify/archive/refs/tags/v1.1.1.tar.gz | tar xz
cd asciiify-1.1.1
make
sudo make install
```

No `sudo`? Install into your home directory instead (no root needed):

```sh
make install PREFIX="$HOME/.local"    # -> ~/.local/bin/asciiify
```

**Try it without cloning** — fetch the two source files straight from the
repo and compile in place:

```sh
mkdir asciiify && cd asciiify
curl -fsSLO https://raw.githubusercontent.com/Shrimp0102/asciiify/v1.1.1/asciiify.c
curl -fsSLO https://raw.githubusercontent.com/Shrimp0102/asciiify/v1.1.1/stb_image.h
cc -O2 -std=c11 -o asciiify asciiify.c -lm
./asciiify photo.jpg
```

To install a different version, swap `v1.1.1` for any tag
(`git ls-remote --tags https://github.com/Shrimp0102/asciiify.git` lists
them). The binary is ~96 KB with no runtime dependencies — copy it anywhere.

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
| `-m, --mode MODE` | `truecolor` \| `bgfill` \| `256` \| `luma` | `truecolor` |
| `-r, --ramp RAMP` | `classic` \| `blocks` \| `simple` \| `dots` \| custom string | `classic` |
| `-d, --dither[=fs\|bayer\|blue]` | dithering: Floyd–Steinberg (default), Bayer ordered, or blue noise | off |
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

Examples:

```sh
asciiify photo.jpg
asciiify -w 120 -e 96 photo.jpg
asciiify -m bgfill -r blocks photo.png
asciiify -d -m luma gradient.png        # dithered grayscale
asciiify --dither=bayer -m luma gradient.png  # ordered dither
asciiify --dither=blue -m luma gradient.png   # blue-noise grain
asciiify --contrast 140 --brightness 20 dark-photo.jpg
asciiify --bg 255,255,255 logo.png      # flatten transparency onto white
asciiify --gamma 1.8 dark-photo.jpg    # lift shadows in the glyph texture
asciiify --sharpen 0.6 photo.jpg       # boost glyph contrast at region edges
asciiify --perceptual photo.jpg        # CIE L* ramp indexing, even dark midtones
asciiify --plain -w 200 photo.jpg > ascii.txt   # no ANSI, safe for pipes/diffs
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

## How it works

1. **Decode** to RGBA8 via stb_image.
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

## Tests

`make test` runs:

- CLI behavior (help, version, argument validation, exit codes)
- grid geometry (cols/rows/aspect math)
- SGR emission and stdin piping
- all four output modes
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
- **color accuracy**: `test/check_colors.py` re-implements the cell geometry
  and rounding in Python, parses the emitted ANSI stream, and asserts every
  cell matches the source image's box average (currently exact, delta 0).

CI builds and runs the suite on every push (GitHub Actions, ubuntu-latest),
including a sanitized build with AddressSanitizer, UndefinedBehaviorSanitizer,
and float-cast-overflow checking.

## License

MIT — see [LICENSE](LICENSE). `stb_image.h` is vendored and public domain.