# asciiify benchmark

Date: 2026-12-14 19:25 PST  |  cols: 80, reps: 5 (min elapsed, 1.0 ms spawn overhead subtracted)

## Tool versions

- **asciiify**: asciiify 1.2.0 (git 1f76d26)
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
| asciiify default | 6.7 | 15156 | 26602 | `./asciiify -w 80 test/bench/fixtures/gradient.png` |
| asciiify -m 256 | 8.2 | 14984 | 4469 | `./asciiify -w 80 -m 256 test/bench/fixtures/gradient.png` |
| asciiify --preset small | 7.3 | 15024 | 26602 | `./asciiify -w 80 --preset small test/bench/fixtures/gradient.png` |
| asciiify -m halfblock | 3.5 | 15024 | 55779 | `./asciiify -w 80 -m halfblock test/bench/fixtures/gradient.png` |
| chafa -c full | 18.6 | 21260 | 51491 | `/usr/bin/chafa -c full -f symbols -s 80x30 test/bench/fixtures/gradient.png` |
| chafa -c 256 | 18.3 | 20920 | 6580 | `/usr/bin/chafa -c 256 -f symbols -s 80x30 test/bench/fixtures/gradient.png` |

Preview: `test/bench/previews/gradient.png` (source + each mode, same font and palette)

## icon (icon.png, 80x40 cells)

| tool/mode | elapsed (ms) | peak RSS (KB) | bytes | command |
|---|---|---|---|---|
| asciiify default | 2.6 | 15148 | 9990 | `./asciiify -w 80 test/bench/fixtures/icon.png` |
| asciiify -m 256 | 4.5 | 15032 | 6664 | `./asciiify -w 80 -m 256 test/bench/fixtures/icon.png` |
| asciiify --preset small | 2.8 | 14952 | 10692 | `./asciiify -w 80 --preset small test/bench/fixtures/icon.png` |
| asciiify -m halfblock | 1.4 | 15004 | 20485 | `./asciiify -w 80 -m halfblock test/bench/fixtures/icon.png` |
| chafa -c full | 17.0 | 19088 | 14142 | `/usr/bin/chafa -c full -f symbols -s 80x40 test/bench/fixtures/icon.png` |
| chafa -c 256 | 17.0 | 19048 | 8187 | `/usr/bin/chafa -c 256 -f symbols -s 80x40 test/bench/fixtures/icon.png` |

Preview: `test/bench/previews/icon.png` (source + each mode, same font and palette)

## lineart (lineart.png, 80x30 cells)

| tool/mode | elapsed (ms) | peak RSS (KB) | bytes | command |
|---|---|---|---|---|
| asciiify default | 7.7 | 14912 | 37470 | `./asciiify -w 80 test/bench/fixtures/lineart.png` |
| asciiify -m 256 | 9.1 | 15156 | 22478 | `./asciiify -w 80 -m 256 test/bench/fixtures/lineart.png` |
| asciiify --preset small | 8.3 | 14952 | 37728 | `./asciiify -w 80 --preset small test/bench/fixtures/lineart.png` |
| asciiify -m halfblock | 4.0 | 15028 | 59958 | `./asciiify -w 80 -m halfblock test/bench/fixtures/lineart.png` |
| chafa -c full | 18.7 | 21064 | 58498 | `/usr/bin/chafa -c full -f symbols -s 80x30 test/bench/fixtures/lineart.png` |
| chafa -c 256 | 18.7 | 20976 | 32955 | `/usr/bin/chafa -c 256 -f symbols -s 80x30 test/bench/fixtures/lineart.png` |

Preview: `test/bench/previews/lineart.png` (source + each mode, same font and palette)

## photo (photo.png, 80x27 cells)

| tool/mode | elapsed (ms) | peak RSS (KB) | bytes | command |
|---|---|---|---|---|
| asciiify default | 21.8 | 15032 | 13656 | `./asciiify -w 80 test/bench/fixtures/photo.png` |
| asciiify -m 256 | 23.4 | 15156 | 4489 | `./asciiify -w 80 -m 256 test/bench/fixtures/photo.png` |
| asciiify --preset small | 23.4 | 15156 | 14256 | `./asciiify -w 80 --preset small test/bench/fixtures/photo.png` |
| asciiify -m halfblock | 11.1 | 15136 | 23473 | `./asciiify -w 80 -m halfblock test/bench/fixtures/photo.png` |
| chafa -c full | 30.7 | 23692 | 25645 | `/usr/bin/chafa -c full -f symbols -s 80x27 test/bench/fixtures/photo.png` |
| chafa -c 256 | 31.2 | 23480 | 9114 | `/usr/bin/chafa -c 256 -f symbols -s 80x27 test/bench/fixtures/photo.png` |

Preview: `test/bench/previews/photo.png` (source + each mode, same font and palette)

## Findings

- **gradient**: fastest — asciiify -m halfblock (3.5 ms); smallest output — asciiify -m 256 (4469 bytes).
- **icon**: fastest — asciiify -m halfblock (1.4 ms); smallest output — asciiify -m 256 (6664 bytes).
- **lineart**: fastest — asciiify -m halfblock (4.0 ms); smallest output — asciiify -m 256 (22478 bytes).
- **photo**: fastest — asciiify -m halfblock (11.1 ms); smallest output — asciiify -m 256 (4489 bytes).

- **Speed**: asciiify is faster on every fixture at matched dimensions (default 1.4–6.5×, halfblock 2.8–11.8× vs chafa -c full); peak RSS 14 MB vs chafa 18–23 MB.
- **Output size**: most compact on every fixture — asciiify -m 256 (gradient, icon, lineart, photo). asciiify's diff-tracked truecolor SGR is also smaller than chafa -c full on every fixture.
- **Output bytes**: largest output, per fixture — asciiify -m halfblock (gradient, icon, lineart); chafa -c full (photo).
- **Profile verdict** (gprof, 4K 3840×2160 → 200 cols): ~54% of time is PNG decode (stbi__create_png_image_raw + inflate + alpha expand), ~46% the render pipeline (Scharr edges, cell averaging, SGR emission). Neither dominates; asciiify already leads chafa on every fixture, so no hot-loop changes were made (profile-before-changing rule).
- **Where chafa still leads**: graphics protocols (Kitty/Sixel/iTerm2 render real images instead of character art), denser symbol classes (braille/sextant/quad) for per-cell detail, GIF animation, and broader input formats in typical builds — none of which asciiify's single-file, no-dependency scope covers yet. Visual quality: compare `test/bench/previews/*.png` — same font and terminal palette, source beside every mode.
