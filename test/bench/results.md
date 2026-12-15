# asciiify benchmark

Date: 2026-12-14 20:49  |  cols: 80, reps: 5 (min elapsed, 1.5 ms spawn overhead subtracted)

## Tool versions

- **asciiify**: asciiify 1.4.0 (git a2617c0)
- **chafa**: Chafa version 1.18.3
- **jp2a**: not installed

## Method

- Fixtures: `test/bench/fixtures/*.png` (scripts/gen_bench_fixtures.py — photo, line art, low-contrast gradient, transparent icon).
- Dimensions matched: chafa gets `-s <cols>x<rows>` where rows is asciiify's grid height for the same fixture/width; depth matched via `-c full|256`.
- Timing: each run inside its own measured child (min of reps, wrapper spawn overhead subtracted); peak RSS from `getrusage(RUSAGE_CHILDREN)`.
- Competitor tools are optional; absent tools are reported as `not installed` and skipped.

## gradient (gradient.png, 80x30 cells)

| tool/mode | elapsed (ms) | peak RSS (KB) | bytes | command |
|---|---|---|---|---|
| asciiify default | 7.3 | 15156 | 26602 | `./asciiify -w 80 test/bench/fixtures/gradient.png` |
| asciiify -m 256 | 8.9 | 15028 | 4469 | `./asciiify -w 80 -m 256 test/bench/fixtures/gradient.png` |
| asciiify --preset small | 7.6 | 15092 | 26602 | `./asciiify -w 80 --preset small test/bench/fixtures/gradient.png` |
| asciiify -m halfblock | 3.6 | 15080 | 55779 | `./asciiify -w 80 -m halfblock test/bench/fixtures/gradient.png` |
| chafa -c full | 23.6 | 21272 | 51491 | `/usr/bin/chafa -c full -f symbols -s 80x30 test/bench/fixtures/gradient.png` |
| chafa -c 256 | 24.6 | 20992 | 6580 | `/usr/bin/chafa -c 256 -f symbols -s 80x30 test/bench/fixtures/gradient.png` |

Preview: `test/bench/previews/gradient.png` (source + each mode, same font and palette)

## icon (icon.png, 80x40 cells)

| tool/mode | elapsed (ms) | peak RSS (KB) | bytes | command |
|---|---|---|---|---|
| asciiify default | 2.6 | 15036 | 9990 | `./asciiify -w 80 test/bench/fixtures/icon.png` |
| asciiify -m 256 | 4.6 | 15028 | 6664 | `./asciiify -w 80 -m 256 test/bench/fixtures/icon.png` |
| asciiify --preset small | 3.0 | 15036 | 10692 | `./asciiify -w 80 --preset small test/bench/fixtures/icon.png` |
| asciiify -m halfblock | 1.6 | 14976 | 20485 | `./asciiify -w 80 -m halfblock test/bench/fixtures/icon.png` |
| chafa -c full | 22.4 | 19416 | 14142 | `/usr/bin/chafa -c full -f symbols -s 80x40 test/bench/fixtures/icon.png` |
| chafa -c 256 | 23.0 | 19184 | 8187 | `/usr/bin/chafa -c 256 -f symbols -s 80x40 test/bench/fixtures/icon.png` |

Preview: `test/bench/previews/icon.png` (source + each mode, same font and palette)

## lineart (lineart.png, 80x30 cells)

| tool/mode | elapsed (ms) | peak RSS (KB) | bytes | command |
|---|---|---|---|---|
| asciiify default | 8.0 | 15028 | 37470 | `./asciiify -w 80 test/bench/fixtures/lineart.png` |
| asciiify -m 256 | 9.6 | 14948 | 22478 | `./asciiify -w 80 -m 256 test/bench/fixtures/lineart.png` |
| asciiify --preset small | 8.3 | 14964 | 37728 | `./asciiify -w 80 --preset small test/bench/fixtures/lineart.png` |
| asciiify -m halfblock | 4.4 | 15104 | 59958 | `./asciiify -w 80 -m halfblock test/bench/fixtures/lineart.png` |
| chafa -c full | 24.1 | 21148 | 58498 | `/usr/bin/chafa -c full -f symbols -s 80x30 test/bench/fixtures/lineart.png` |
| chafa -c 256 | 24.5 | 21056 | 32955 | `/usr/bin/chafa -c 256 -f symbols -s 80x30 test/bench/fixtures/lineart.png` |

Preview: `test/bench/previews/lineart.png` (source + each mode, same font and palette)

## photo (photo.png, 80x27 cells)

| tool/mode | elapsed (ms) | peak RSS (KB) | bytes | command |
|---|---|---|---|---|
| asciiify default | 24.0 | 15028 | 13656 | `./asciiify -w 80 test/bench/fixtures/photo.png` |
| asciiify -m 256 | 24.8 | 15156 | 4489 | `./asciiify -w 80 -m 256 test/bench/fixtures/photo.png` |
| asciiify --preset small | 25.1 | 15028 | 14256 | `./asciiify -w 80 --preset small test/bench/fixtures/photo.png` |
| asciiify -m halfblock | 12.6 | 15156 | 23473 | `./asciiify -w 80 -m halfblock test/bench/fixtures/photo.png` |
| chafa -c full | 37.5 | 23532 | 25645 | `/usr/bin/chafa -c full -f symbols -s 80x27 test/bench/fixtures/photo.png` |
| chafa -c 256 | 37.8 | 23464 | 9114 | `/usr/bin/chafa -c 256 -f symbols -s 80x27 test/bench/fixtures/photo.png` |

Preview: `test/bench/previews/photo.png` (source + each mode, same font and palette)

## Findings

- **gradient**: fastest — asciiify -m halfblock (3.6 ms); smallest output — asciiify -m 256 (4469 bytes).
- **icon**: fastest — asciiify -m halfblock (1.6 ms); smallest output — asciiify -m 256 (6664 bytes).
- **lineart**: fastest — asciiify -m halfblock (4.4 ms); smallest output — asciiify -m 256 (22478 bytes).
- **photo**: fastest — asciiify -m halfblock (12.6 ms); smallest output — asciiify -m 256 (4489 bytes).

- **Speed**: asciiify is faster on every fixture at matched dimensions (default 1.6–8.5×, halfblock 3.0–13.8× vs chafa -c full); peak RSS 14 MB vs chafa 18–22 MB.
- **Output size**: most compact on every fixture — asciiify -m 256 (gradient, icon, lineart, photo). asciiify's diff-tracked truecolor SGR is also smaller than chafa -c full on every fixture.
- **Output bytes**: largest output, per fixture — asciiify -m halfblock (gradient, icon, lineart); chafa -c full (photo).
- **Profile verdict** (gprof, 4K 3840×2160 → 200 cols): ~54% of time is PNG decode (stbi__create_png_image_raw + inflate + alpha expand), ~46% the render pipeline (Scharr edges, cell averaging, SGR emission). Neither dominates; asciiify already leads chafa on every fixture, so no hot-loop changes were made (profile-before-changing rule).
- **Where chafa still leads**: AVIF/WebP/SVG/XWD input formats in typical builds, GIF animation, and denser symbol classes (sextant/quad) for per-cell detail. asciiify v1.4.0 covers the rest of the old gap list: graphics protocols (Kitty/iTerm2/Sixel render real images instead of character art), braille mode, and built-in QOI + baseline TIFF decoders. Visual quality: compare `test/bench/previews/*.png` — same font and terminal palette, source beside every mode.
