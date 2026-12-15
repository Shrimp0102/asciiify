/*
 * asciiify — render images as colored ASCII text in the terminal.
 *
 * Single-file C11. No dependencies beyond libc; image decoding via the
 * vendored, public-domain stb_image.
 *
 * Pipeline
 *   1. decode image to RGBA8 (stb_image)
 *   2. optional preprocessing: alpha composite (--bg), contrast,
 *      brightness, saturation — applied in place before sampling
 *   3. split the image into a cols x rows cell grid (aspect-corrected:
 *      terminal glyphs are ~2x taller than wide)
 *   4. per cell: box-average (or median) the pixel colors — this is what
 *      makes the color output faithful (the test suite verifies it is
 *      bit-exact against the source averages; no nearest-neighbor loss)
 *   5. per cell: Rec.709 luma of the averaged color picks a glyph from
 *      the luminance ramp; optional unsharp mask (--sharpen) boosts the
 *      local contrast of that glyph luma; optional dithering
 *      (Floyd-Steinberg or Bayer) across cells improves tonal gradation
 *      in low-color modes
 *   6. edges: 3x3 blur -> full-resolution Scharr -> per-cell pooling with
 *      a p90-equivalent agreement gate (isolated hot pixels can't fire).
 *      Cells with real structure above threshold get directional glyphs
 *      -- vertical/horizontal eighths scaled by edge strength, diagonals
 *      as fixed U+2571/U+2572 strokes -- so structure reads as concrete
 *      ink instead of mush.
 *   7. emit ANSI SGR sequences with diff tracking (a color code is only
 *      written when it changes) to keep output small.
 *
 * Build:  cc -O2 -std=c11 -o asciiify asciiify.c -lm
 */

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wreturn-local-addr"
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* stb_image_write — PNG re-encode for --protocol kitty/iterm when the
 * input is not already a PNG (stb_image_write.h v1.19, public domain). */
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wreturn-local-addr"
#endif
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define VERSION "1.5.1"

/* Refuse to decode images larger than this: stb allocates ~4 bytes per
 * pixel (plus slack) and we allocate more buffers on top, so absurd
 * dimensions (e.g. 16K x 16K) would otherwise OOM the machine. 64 MP
 * covers every consumer camera/phone sensor. */
#define MAX_PIXELS 64000000

/* Output-grid limits. cols comes from -w (any int) and rows follows from
 * the image aspect; both feed allocations and the int row-buffer byte
 * counter, so an oversized grid must be a clean error instead of an
 * out-of-range double->int cast, a truncated rows*cols product, or an
 * impractical allocation:
 *  MAX_GRID_COLS: keeps rowcap = cols*64 + 128 (row-buffer capacity and
 *                 the per-row int counter n) representable as int.
 *  MAX_GRID_CELLS: bounds the total grid (the four int cell arrays plus
 *                 the optional double sharpen/dither grids). */
#define MAX_GRID_COLS ((INT_MAX - 128) / 64)
#define MAX_GRID_CELLS (1u << 24)

#define CLAMP(v) ((v) < 0 ? 0 : (v) > 255 ? 255 : (v))

/* ------------------------------------------------------------------ */
/* Ramps. Each is ordered dark -> light; index 0 is the darkest glyph. */
/* ------------------------------------------------------------------ */

static const char *RAMP_CLASSIC =
    "$@B%8&WM#*oahkbdpqwmZO0QLCJUYXzcvunxrjft/\\|()1{}[]?-_+~<>i!lI;:,\"^`'. ";
static const char *RAMP_SIMPLE = "@%#*+=-:. ";
static const char *RAMP_BLOCKS = "\xe2\x96\x88\xe2\x96\x93\xe2\x96\x92"
                                 "\xe2\x96\x91 "; /* █▓▒░ + space */
/* Progressive braille fill: every glyph is a superset of the next
 * (U+28FF .. U+2800), so density steps are monotonic. */
static const char *RAMP_DOTS = "\xe2\xa3\xbf\xe2\xa3\xaf\xe2\xa3\x87"
                               "\xe2\xa2\x83\xe2\xa0\xa3\xe2\xa0\x8b"
                               "\xe2\xa0\x81\xe2\xa0\x80";

/* Edge glyphs, weakest -> strongest.
 * Vertical: left-anchored eighths U+258F..U+2588  (▏▎▍▌▊▉█)
 * Horizontal: bottom-anchored eighths U+2581..U+2588 (▁▂▃▄▅▆▇█) */
static const char *EDGE_V =
    "\xe2\x96\x8f\xe2\x96\x8e\xe2\x96\x8d\xe2\x96\x8c"
    "\xe2\x96\x8b\xe2\x96\x8a\xe2\x96\x89\xe2\x96\x88";
static const char *EDGE_H =
    "\xe2\x96\x81\xe2\x96\x82\xe2\x96\x83\xe2\x96\x84"
    "\xe2\x96\x85\xe2\x96\x86\xe2\x96\x87\xe2\x96\x88";
/* Diagonals for 4-way orientation: fixed-stroke box-drawing diagonals
 * (no graded diagonal set exists, so the eighth-block strength ramp
 * above applies to the axis-aligned pair only). */
static const char *EDGE_SLASH = "\xe2\x95\xb1"; /* U+2571 */
static const char *EDGE_BACK = "\xe2\x95\xb2";  /* U+2572 */

/* ------------------------------------------------------------------ */
/* Options                                                             */
/* ------------------------------------------------------------------ */

enum { MODE_TRUECOLOR = 0, MODE_BGFILL, MODE_256, MODE_LUMA, MODE_PLAIN,
       MODE_HALF, MODE_BRAILLE };
/* --protocol targets. PROTO_AUTO detects kitty/iterm from the
 * environment and falls back to symbol rendering; sixel is
 * explicit-only (no reliable terminfo signal for it on modern
 * terminals — foot/kitty do not advertise it in terminfo). */
enum { PROTO_NONE = 0, PROTO_AUTO, PROTO_KITTY, PROTO_ITERM, PROTO_SIXEL };
enum { OPT_BRIGHTNESS = 256, OPT_CONTRAST, OPT_SATURATION, OPT_BG,
       OPT_EXTRACTOR, OPT_PLAIN, OPT_SHARPEN, OPT_PERCEPTUAL, OPT_COLOR,
       OPT_PRESET, OPT_PROTOCOL, OPT_DITHER_INTENSITY, OPT_GRAIN };

/* --color policy. COLOR_UNSET (flag omitted) keeps the historical
 * behavior: SGR is emitted per --mode regardless of TTY/NO_COLOR, so
 * scripts that parse the colored output keep working. */
enum { COLOR_UNSET = -1, COLOR_AUTO, COLOR_ALWAYS, COLOR_NEVER };
/* resolved emission depth used by the render loop */
enum { DEPTH_NONE = 0, DEPTH_256, DEPTH_TRUE };

typedef struct {
    int cols;         /* output width in columns; 0 = auto (terminal) */
    double aspect;    /* cell height : cell width ratio               */
    int edge_thresh;  /* 0..255; 0 disables edge overlay              */
    int mode;         /* MODE_*                                       */
    int protocol;     /* PROTO_* — graphics protocol output; bypasses  */
                      /* the symbol pipeline (see render_protocol)     */
    const char *ramp; /* UTF-8 ramp string, dark -> light            */
    int invert;       /* invert the luminance -> glyph mapping        */
    int dither;      /* 0=off, 1=FS, 2=Bayer, 3=blue noise */
    int dither_intensity; /* 0..100; scales dither perturbation; 100=full */
    int grain;       /* 0..100; deterministic film-grain noise on glyph luma */
    int brightness;   /* -100..100 added to every channel             */
    int contrast;     /* percent around mid-gray; 100 = off           */
    int saturation;   /* percent; 100 = off                           */
    int extractor;    /* 0 = box average, 1 = median                  */
    int bg_set;       /* composite alpha onto --bg color              */
    int bg_r, bg_g, bg_b;
    double gamma;     /* midtone curve for glyph mapping; 1.0 = off   */
    double sharpen;   /* luma unsharp mask 0.0-2.0; glyph channel only */
    int perceptual;   /* 1 = CIE L* ramp-index luma; 0 = Rec.709 */
    int color;        /* COLOR_* policy; COLOR_UNSET = historical behavior */
    int adaptive_edge; /* 1 = Weber-scaled edge gate + strong-edge bypass */
} Options;

static void usage(FILE *out)
{
    fprintf(out,
        "asciiify %s — render images as colored ASCII text\n"
        "\n"
        "Usage: asciiify [options] <image>\n"
        "       asciiify [options] -        (read image from stdin)\n"
        "\n"
        "Options:\n"
        "  -w, --cols N       output width in columns\n"
        "                     (0 = auto; default: terminal width, or 100 if piped)\n"
        "  -a, --aspect R     cell height:width ratio (default: 2.0)\n"
        "  -e, --edges N      edge threshold 0-255, 0 disables\n"
        "                     (default: 64)\n"
        "  -m, --mode MODE    truecolor (default) | bgfill | 256 | luma |\n"
        "                     halfblock | braille\n"
        "  -r, --ramp RAMP    glyph ramp, dark to light:\n"
        "                     classic (default) | blocks | simple | dots |\n"
        "                     <string>\n"
        "  -d, --dither[=fs|bayer|blue]  dither glyphs: floyd-steinberg (default),\n"
        "                                bayer ordered, or blue noise\n"
        "      --dither-intensity N  dither strength 0-100 (default: 100)\n"
        "                            scales FS error diffusion and ordered\n"
        "                            offsets; 0 = plain quantization\n"
        "      --grain N             film grain 0-100 (default: 0)\n"
        "                            deterministic noise added to glyph\n"
        "                            luma before mapping (colors untouched)\n"
        "  -i, --invert       invert luminance mapping\n"
        "      --brightness N brightness offset -100..100 (default: 0)\n"
        "      --contrast N   contrast percent 0..300 (default: 100)\n"
        "      --saturation N saturation percent 0..300 (default: 100)\n"
        "      --bg R,G,B     composite image alpha onto this color\n"
        "                     (default: alpha ignored)\n"
        "      --gamma N        midtone curve for glyph mapping\n"
        "                     (0.2-5.0, default 1.0; >1 lifts shadows)\n"
        "      --sharpen N      luma unsharp mask for glyphs\n"
        "                     (0.0-2.0, default 0.0; boosts edge contrast)\n"
        "      --perceptual     index ramp by CIE L* lightness\n"
        "                     (default: Rec.709; evens out dark midtones)\n"
        "      --color-extractor E   average (default) | median\n"
        "      --color auto|always|never\n"
        "                     color policy (default: emit SGR per --mode,\n"
        "                     the historical behavior, even when piped)\n"
        "                     auto: stdout TTY + NO_COLOR + TERM/COLORTERM\n"
        "                     hints -> truecolor, xterm-256, or plain text\n"
        "                     never: glyphs only (same output as --plain)\n"
        "      --preset small quality preset for 40-80 column output:\n"
        "                     adaptive edge gate (Weber-scaled threshold +\n"
        "                     strong-edge bypass) keeps thin lines and faint\n"
        "                     structure visible; colors are untouched\n"
        "      --plain          plain text: glyphs only, no ANSI\n"
        "      --protocol P     render with a terminal graphics protocol\n"
        "                     instead of symbols (bypasses the symbol\n"
        "                     pipeline; symbol options are ignored):\n"
        "                       kitty | iterm | sixel | auto\n"
        "                     kitty/iterm send the image as PNG data\n"
        "                     (input PNGs pass through byte-identical;\n"
        "                     others are re-encoded); sixel renders a\n"
        "                     quantized 8x16-px-per-cell raster with the\n"
        "                     xterm-256 palette. auto: detect kitty/iterm\n"
        "                     from the environment (KITTY_WINDOW_ID,\n"
        "                     TERM, TERM_PROGRAM/LC_TERMINAL), else fall\n"
        "                     back to symbols; sixel is explicit-only.\n"
        "  -h, --help         show this help\n"
        "  -V, --version      show version\n",
        VERSION);
}

/* ------------------------------------------------------------------ */
/* UTF-8 helpers (ramps may contain multi-byte glyphs)                */
/* ------------------------------------------------------------------ */

static int utf8_count(const char *s)
{
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int l = (*p < 0xC0) ? 1 : (*p < 0xE0) ? 2 : (*p < 0xF0) ? 3 : 4;
        p += l;
        n++;
    }
    return n;
}

/* Return a pointer to the idx-th codepoint (0-based); *len gets its byte
 * length. Out of range returns an empty string. */
static const char *utf8_nth(const char *s, int idx, int *len)
{
    int i = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int l = (*p < 0xC0) ? 1 : (*p < 0xE0) ? 2 : (*p < 0xF0) ? 3 : 4;
        if (i == idx) {
            *len = l;
            return (const char *)p;
        }
        p += l;
        i++;
    }
    *len = 0;
    return (const char *)p;
}

/* Strict UTF-8 validity: well-formed lead bytes, correct continuation
 * bytes, no truncation, no overlong encodings, no surrogates, nothing
 * above U+10FFFF. Custom ramps must fail cleanly instead of letting
 * utf8_count/utf8_nth walk off the end of a malformed string. */
static int utf8_valid(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        unsigned b = *p;
        int need; /* continuation bytes required */
        unsigned top;
        if (b < 0x80) {
            p++;
            continue;
        } else if (b < 0xC2) {
            return 0; /* 0xC0/0xC1 overlong; 0x80-0xBF bare continuation */
        } else if (b < 0xE0) {
            need = 1;
            top = b & 0x1F;
        } else if (b < 0xF0) {
            need = 2;
            top = b & 0x0F;
        } else if (b <= 0xF4) {
            need = 3;
            top = b & 0x07;
        } else {
            return 0; /* 0xF5-0xFF: above U+10FFFF */
        }
        for (int k = 1; k <= need; k++)
            if ((p[k] & 0xC0) != 0x80)
                return 0; /* also catches truncation at the NUL */
        if (need == 2) {
            if (top == 0x00 && (p[1] & 0xE0) == 0x80)
                return 0; /* overlong 3-byte (< U+0800) */
            if (top == 0x0D && (p[1] & 0xE0) == 0xA0)
                return 0; /* surrogate U+D800..U+DFFF */
        } else if (need == 3) {
            if (top == 0x00 && p[1] < 0x90)
                return 0; /* overlong 4-byte (< U+10000) */
            if (top == 0x04 && p[1] > 0x8F)
                return 0; /* above U+10FFFF */
        }
        p += need + 1;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Image helpers                                                       */
/* ------------------------------------------------------------------ */

/* 3x3 blur [1,2,1;2,4,2;1,2,1]/16 — denoises luma before Scharr so edge
 * detection fires on structure, not sensor noise. Borders are clamped. */
static void blur3x3(const unsigned char *src, unsigned char *dst, int w, int h)
{
    for (int y = 0; y < h; y++) {
        int ym = y > 0 ? y - 1 : 0;
        int yp = y < h - 1 ? y + 1 : h - 1;
        for (int x = 0; x < w; x++) {
            int xm = x > 0 ? x - 1 : 0;
            int xp = x < w - 1 ? x + 1 : w - 1;
            unsigned s =
                src[(size_t)ym * w + xm] + 2u * src[(size_t)ym * w + x] +
                src[(size_t)ym * w + xp] +
                2u * src[(size_t)y * w + xm] + 4u * src[(size_t)y * w + x] +
                2u * src[(size_t)y * w + xp] +
                src[(size_t)yp * w + xm] + 2u * src[(size_t)yp * w + x] +
                src[(size_t)yp * w + xp];
            dst[(size_t)y * w + x] = (unsigned char)(s >> 4);
        }
    }
}

/* Scharr derivative kernels, [3,10,3] weights: better rotational symmetry
 * than Sobel [1,2,1] (the center row carries 10/16 of the response).
 * Sign convention unchanged: gx > 0 where luma rises to the right,
 * gy > 0 where it rises downward. Max |g| = 16*255 = 4080. */
static inline int sobel_gx(const unsigned char *b, int w, int h, int x, int y)
{
    int xm = x > 0 ? x - 1 : 0, xp = x < w - 1 ? x + 1 : w - 1;
    int ym = y > 0 ? y - 1 : 0, yp = y < h - 1 ? y + 1 : h - 1;
    const unsigned char *r0 = b + (size_t)ym * w, *r1 = b + (size_t)y * w,
                      *r2 = b + (size_t)yp * w;
    return (3 * r0[xp] + 10 * r1[xp] + 3 * r2[xp]) -
           (3 * r0[xm] + 10 * r1[xm] + 3 * r2[xm]);
}

static inline int sobel_gy(const unsigned char *b, int w, int h, int x, int y)
{
    int xm = x > 0 ? x - 1 : 0, xp = x < w - 1 ? x + 1 : w - 1;
    int ym = y > 0 ? y - 1 : 0, yp = y < h - 1 ? y + 1 : h - 1;
    const unsigned char *r0 = b + (size_t)ym * w, *r2 = b + (size_t)yp * w;
    return (3 * r2[xm] + 10 * r2[x] + 3 * r2[xp]) -
           (3 * r0[xm] + 10 * r0[x] + 3 * r0[xp]);
}

/* ------------------------------------------------------------------ */
/* Color helpers                                                       */
/* ------------------------------------------------------------------ */

/* sRGB channel (0..255) -> linear light (IEC 61966-2-1) */
static double srgb_lin(int v)
{
    double s = v / 255.0;
    return s <= 0.04045 ? s / 12.92 : pow((s + 0.055) / 1.055, 2.4);
}

/* bgfill ink: white or black, whichever maximizes the WCAG 2.x
 * contrast ratio against the cell color. The two ratios
 * (L+0.05)/0.05 and 1.05/(L+0.05) cross at relative luminance
 * L = 0.179 — the old fixed 128 threshold mis-inked saturated
 * midtones; this never does. */
static int bgfill_ink(int r, int g, int b)
{
    double L = 0.2126 * srgb_lin(r) + 0.7152 * srgb_lin(g) +
               0.0722 * srgb_lin(b);
    double rw = 1.05 / (L + 0.05); /* contrast against white ink */
    double rb = (L + 0.05) / 0.05; /* contrast against black ink */
    return rw >= rb ? 255 : 0;
}

/* 8x8 Bayer matrix (values 0..63) for ordered dithering. */
static const unsigned char BAYER8[8][8] = {
    { 0, 32,  8, 40,  2, 34, 10, 42 },
    {48, 16, 56, 24, 50, 18, 58, 26 },
    {12, 44,  4, 36, 14, 46,  6, 38 },
    {60, 28, 52, 20, 62, 30, 54, 22 },
    { 3, 35, 11, 43,  1, 33,  9, 41 },
    {51, 19, 59, 27, 49, 17, 57, 25 },
    {15, 47,  7, 39, 13, 45,  5, 37 },
    {63, 31, 55, 23, 61, 29, 53, 21 }
};

/* Best-candidate 8x8 blue-noise threshold matrix (values 0..63):
 * generated offline by minimizing low-frequency DFT energy (permutation
 * + incremental hill-climb; ~850x less low-frequency energy than Bayer),
 * so ordered dithering with it avoids Bayer's regular screen-door look
 * and reads as organic grain. */
static const unsigned char BLUE8[8][8] = {
    { 31, 45, 30, 61, 22, 43, 24,  7 },
    { 42, 14, 53, 20, 47, 34, 36, 25 },
    { 62,  4, 35,  1, 19,  3, 54, 21 },
    { 38, 27, 49, 59, 60, 51, 32, 10 },
    { 11, 56, 16,  9, 15,  5, 33, 41 },
    { 46, 13, 28, 26, 63, 18, 57, 37 },
    { 23, 52, 44, 55, 17, 48, 12,  0 },
    { 50,  8,  6, 29,  2, 40, 39, 58 }
};

/* sRGB -> CIELAB (D65 white), per IEC 61966-2-1 / CIE 15. */
static void rgb_to_lab(int r, int g, int b, double out[3])
{
    double R = srgb_lin(r), G = srgb_lin(g), B = srgb_lin(b);
    double X = 0.4124564 * R + 0.3575761 * G + 0.1804375 * B;
    double Y = 0.2126729 * R + 0.7151522 * G + 0.0721750 * B;
    double Z = 0.0193339 * R + 0.1191920 * G + 0.9503041 * B;
    const double Xn = 0.95047, Yn = 1.00000, Zn = 1.08883;
    const double e = 216.0 / 24389.0; /* (6/29)^3 */
    const double k = 24389.0 / 27.0;  /* (29/3)^3 */
    double xr = X / Xn, yr = Y / Yn, zr = Z / Zn;
    double fx = xr > e ? cbrt(xr) : (k * xr + 16.0) / 116.0;
    double fy = yr > e ? cbrt(yr) : (k * yr + 16.0) / 116.0;
    double fz = zr > e ? cbrt(zr) : (k * zr + 16.0) / 116.0;
    out[0] = 116.0 * fy - 16.0;
    out[1] = 500.0 * (fx - fy);
    out[2] = 200.0 * (fy - fz);
}

/* Nearest xterm-256 color: 6x6x6 cube (16..231) or grayscale ramp
 * (232..255), chosen by CIELAB delta-E (CIE76). Perceptually uniform,
 * unlike RGB euclidean distance which over-weights bright channels and
 * mis-picks saturated hues. Palette Lab values are computed once. */
static int xterm256_quantize(int r, int g, int b)
{
    static double pal_lab[256][3];
    static int pal_ready = 0;
    if (!pal_ready) {
        static const int levels[6] = { 0, 95, 135, 175, 215, 255 };
        int idx = 16;
        for (int ri = 0; ri < 6; ri++)
            for (int gi = 0; gi < 6; gi++)
                for (int bi = 0; bi < 6; bi++, idx++)
                    rgb_to_lab(levels[ri], levels[gi], levels[bi],
                               pal_lab[idx]);
        for (int i = 0; i < 24; i++) {
            int v = 8 + 10 * i;
            rgb_to_lab(v, v, v, pal_lab[232 + i]);
        }
        pal_ready = 1;
    }
    double cl[3];
    rgb_to_lab(r, g, b, cl);
    int best = 16;
    double bestd = 1e30;
    for (int i = 16; i <= 255; i++) {
        double dL = cl[0] - pal_lab[i][0];
        double da = cl[1] - pal_lab[i][1];
        double db = cl[2] - pal_lab[i][2];
        double d = dL * dL + da * da + db * db;
        if (d < bestd) {
            bestd = d;
            best = i;
        }
    }
    return best;
}

/* Inverse of the xterm256_quantize palette: the RGB of an xterm-256
 * index (16..231 = 6x6x6 cube levels, 232..255 = grayscale ramp). Used
 * by the sixel encoder to emit palette definitions. The quantizer
 * never returns 0..15 (it starts at 16), so those map to black. */
static void xterm256_rgb(int idx, int *r, int *g, int *b)
{
    static const int levels[6] = { 0, 95, 135, 175, 215, 255 };
    if (idx < 16) {
        *r = *g = *b = 0;
    } else if (idx < 232) {
        int v = idx - 16;
        *r = levels[v / 36];
        *g = levels[(v / 6) % 6];
        *b = levels[v % 6];
    } else {
        int v = 8 + 10 * (idx - 232);
        *r = *g = *b = v;
    }
}

/* Lower median of a 256-bin histogram: the first value whose cumulative
 * count exceeds half the samples. */
static int hist_median(const int *hist, int half)
{
    int acc = 0;
    for (int v = 0; v < 256; v++) {
        acc += hist[v];
        if (acc > half)
            return v;
    }
    return 255;
}

/* ------------------------------------------------------------------ */
/* JPEG EXIF orientation (minimal, self-contained)                    */
/* ------------------------------------------------------------------ */

static int tiff_u16(const unsigned char *p, int be)
{
    return be ? (p[0] << 8) | p[1] : (p[1] << 8) | p[0];
}

static uint32_t tiff_u32(const unsigned char *p, int be)
{
    if (be)
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
               ((uint32_t)p[2] << 8) | p[3];
    return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[1] << 8) | p[0];
}

/* Scan JPEG markers for an APP1/Exif segment and return the IFD0
 * Orientation tag (1-8), or 0 if absent/unparsable. Only IFD0 is read;
 * every access is bounds-checked against the buffer. */
static int jpeg_exif_orientation(const unsigned char *buf, size_t len)
{
    if (len < 4 || buf[0] != 0xFF || buf[1] != 0xD8)
        return 0;
    size_t p = 2;
    while (p + 4 <= len) {
        if (buf[p] != 0xFF)
            return 0; /* lost marker sync */
        unsigned char marker = buf[p + 1];
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {
            p += 2; /* standalone marker, no length field */
            continue;
        }
        if (marker == 0xDA || marker == 0xD9)
            return 0; /* SOS/EOD: metadata is done */
        size_t seglen = ((size_t)buf[p + 2] << 8) | buf[p + 3];
        if (seglen < 2 || p + 2 + seglen > len)
            return 0;
        if (marker == 0xE1 && seglen >= 10 &&
            !memcmp(buf + p + 4, "Exif\0\0", 6)) {
            const unsigned char *tiff = buf + p + 10;
            size_t tlen = seglen - 8; /* payload minus "Exif\0\0" */
            int be;
            if (tlen < 8)
                return 0;
            if (tiff[0] == 'I' && tiff[1] == 'I')
                be = 0;
            else if (tiff[0] == 'M' && tiff[1] == 'M')
                be = 1;
            else
                return 0;
            if (tiff_u16(tiff + 2, be) != 42)
                return 0; /* not a TIFF header */
            uint32_t ifd = tiff_u32(tiff + 4, be);
            /* size_t arithmetic: ifd + 2 must not wrap uint32_t. A crafted
             * EXIF can carry ifd = 0xFFFFFFFE, which passes a uint32 check
             * (wraps to 0) and then reads ~4 GiB outside the TIFF block. */
            if ((size_t)ifd + 2 > tlen)
                return 0;
            unsigned n = tiff_u16(tiff + ifd, be);
            for (unsigned e = 0; e < n; e++) {
                size_t base = ifd + 2 + (size_t)e * 12;
                if (base + 12 > tlen)
                    break;
                if (tiff_u16(tiff + base, be) == 0x0112) {
                    /* Orientation is type 3 (SHORT): value stored inline
                     * in the first 2 bytes of the 4-byte field. */
                    if (tiff_u16(tiff + base + 2, be) != 3)
                        return 0;
                    int o = tiff_u16(tiff + base + 8, be);
                    return (o >= 1 && o <= 8) ? o : 0;
                }
            }
            return 0;
        }
        p += 2 + seglen;
    }
    return 0;
}

/* Apply an EXIF orientation (2-8) to a w*h RGBA buffer: frees src and
 * updates the width/height pointers. Returns NULL on allocation failure. */
static unsigned char *apply_exif_orientation(unsigned char *src, int *pw,
                                             int *ph, int o)
{
    int w = *pw, h = *ph;
    int swap = o >= 5; /* orientations 5-8 transpose the dimensions */
    int nw = swap ? h : w, nh = swap ? w : h;
    unsigned char *dst = malloc((size_t)nw * (size_t)nh * 4);
    if (!dst)
        return NULL;
    for (int y = 0; y < nh; y++) {
        for (int x = 0; x < nw; x++) {
            int sx, sy;
            switch (o) {
            case 2: sx = w - 1 - x; sy = y; break;          /* flip H */
            case 3: sx = w - 1 - x; sy = h - 1 - y; break;  /* rot 180 */
            case 4: sx = x; sy = h - 1 - y; break;          /* flip V */
            case 5: sx = y; sy = x; break;                  /* transpose */
            case 6: sx = y; sy = h - 1 - x; break;          /* rot 90 CW */
            case 7: sx = h - 1 - y; sy = w - 1 - x; break;  /* transverse */
            case 8: sx = w - 1 - y; sy = x; break;          /* rot 270 CW */
            default: sx = x; sy = y; break;
            }
            size_t from = ((size_t)sy * w + sx) * 4;
            size_t to = ((size_t)y * nw + x) * 4;
            dst[to] = src[from];
            dst[to + 1] = src[from + 1];
            dst[to + 2] = src[from + 2];
            dst[to + 3] = src[from + 3];
        }
    }
    free(src);
    *pw = nw;
    *ph = nh;
    return dst;
}

/* ------------------------------------------------------------------ */
/* QOI + baseline TIFF input decoders (stb_image covers neither)      */
/* ------------------------------------------------------------------ */

/* QOI ("Quite Ok Image", spec at qoiformat.org): "qoif" magic, then
 * width/height (4-byte BE), channels (3=RGB, 4=RGBA), colorspace.
 * The pixel stream is byte-aligned opcodes over a 64-entry index cache
 * and runs of the previous pixel; DIFF/LUMA deltas wrap modulo 256.
 * The 8-byte end marker (7x 0x00 + 0x01) is ignored — the image is
 * complete once w*h pixels are covered. Alpha is non-premultiplied,
 * matching stb's PNG output, so renders stay comparable. */
static unsigned char *qoi_decode(const unsigned char *p, size_t len,
                                 int *ow, int *oh)
{
    if (len < 14 || memcmp(p, "qoif", 4) != 0)
        return NULL;
    uint32_t w = ((uint32_t)p[4] << 24) | ((uint32_t)p[5] << 16) |
                 ((uint32_t)p[6] << 8) | (uint32_t)p[7];
    uint32_t h = ((uint32_t)p[8] << 24) | ((uint32_t)p[9] << 16) |
                 ((uint32_t)p[10] << 8) | (uint32_t)p[11];
    int channels = p[12];
    if (w == 0 || h == 0 || (channels != 3 && channels != 4))
        return NULL;
    if ((double)w * h > (double)MAX_PIXELS)
        return NULL;
    unsigned char *rgba = malloc((size_t)w * h * 4);
    if (!rgba)
        return NULL;
    unsigned r = 0, g = 0, b = 0, a = 255; /* spec's initial pixel */
    uint32_t idx[64] = {0};
    size_t pos = 14, i = 0, npix = (size_t)w * h;
    while (i < npix) {
        if (pos >= len) {
            free(rgba);
            return NULL;
        }
        unsigned tag = p[pos++];
        size_t run = 1;
        if (tag == 0xFE) { /* QOI_OP_RGB */
            if (pos + 2 >= len) {
                free(rgba);
                return NULL;
            }
            r = p[pos]; g = p[pos + 1]; b = p[pos + 2];
            pos += 3;
        } else if (tag == 0xFF) { /* QOI_OP_RGBA */
            if (pos + 3 >= len) {
                free(rgba);
                return NULL;
            }
            r = p[pos]; g = p[pos + 1]; b = p[pos + 2]; a = p[pos + 3];
            pos += 4;
        } else if ((tag & 0xC0) == 0x00) { /* QOI_OP_INDEX */
            uint32_t v = idx[tag & 0x3F];
            r = v >> 24; g = v >> 16; b = v >> 8; a = v;
        } else if ((tag & 0xC0) == 0x40) { /* QOI_OP_DIFF: 2-bit each, -2..1 */
            r = (unsigned)((int)r + (int)((tag >> 4) & 3) - 2) & 255u;
            g = (unsigned)((int)g + (int)((tag >> 2) & 3) - 2) & 255u;
            b = (unsigned)((int)b + (int)(tag & 3) - 2) & 255u;
        } else if ((tag & 0xC0) == 0x80) { /* QOI_OP_LUMA: 6-bit green delta */
            if (pos >= len) {
                free(rgba);
                return NULL;
            }
            unsigned b1 = p[pos++];
            int dg = (int)(tag & 0x3F) - 32;
            int dr = dg + (int)((b1 >> 4) & 0xF) - 8;
            int db = dg + (int)(b1 & 0xF) - 8;
            r = (unsigned)((int)r + dr) & 255u;
            g = (unsigned)((int)g + dg) & 255u;
            b = (unsigned)((int)b + db) & 255u;
        } else { /* QOI_OP_RUN: 0xC0 | (run-1), run 1..62 */
            run = (size_t)(tag & 0x3F) + 1;
        }
        uint32_t hp = (r * 3u + g * 5u + b * 7u + a * 11u) % 64u;
        idx[hp] = (r << 24) | (g << 16) | (b << 8) | a;
        for (size_t k = 0; k < run && i < npix; k++) {
            rgba[i * 4] = (unsigned char)r;
            rgba[i * 4 + 1] = (unsigned char)g;
            rgba[i * 4 + 2] = (unsigned char)b;
            rgba[i * 4 + 3] = (unsigned char)a;
            i++;
        }
    }
    *ow = (int)w;
    *oh = (int)h;
    return rgba;
}

static unsigned char *tiff_fail(const char *why)
{
    fprintf(stderr, "asciiify: tiff: %s\n", why);
    return NULL;
}

/* TIFF type sizes (bytes per element) */
static int ttag_size(int type)
{
    switch (type) {
    case 1: case 2: case 6: case 7: return 1; /* BYTE ASCII SBYTE UNDEF */
    case 3: case 8: return 2;                 /* SHORT SSHORT */
    case 4: case 9: return 4;                 /* LONG SLONG */
    case 5: case 10: return 8;                /* RATIONAL SRATIONAL */
    default: return 0;
    }
}

/* Locate tag `want` in IFD0; returns a pointer to its data (inline in
 * the value field when it fits, else at the stored offset) and sets
 * the type and count outputs. NULL when absent or out of bounds. */
static const unsigned char *
tiff_tag(const unsigned char *buf, size_t len, int be, uint16_t want,
         int *type, uint32_t *count)
{
    if (len < 8)
        return NULL;
    uint32_t ifd = tiff_u32(buf + 4, be);
    if ((uint64_t)ifd + 2 > len)
        return NULL;
    int n = tiff_u16(buf + ifd, be);
    if (n < 0 || (uint64_t)ifd + 2 + (uint64_t)n * 12 + 4 > len)
        return NULL;
    for (int i = 0; i < n; i++) {
        const unsigned char *e = buf + ifd + 2 + (size_t)i * 12;
        uint16_t tag = (uint16_t)tiff_u16(e, be);
        uint16_t ty = (uint16_t)tiff_u16(e + 2, be);
        uint32_t cnt = tiff_u32(e + 4, be);
        int tsz = ttag_size(ty);
        if (!tsz)
            continue;
        const unsigned char *data;
        if ((uint64_t)cnt * tsz <= 4) {
            data = e + 8; /* inline */
        } else {
            uint32_t off = tiff_u32(e + 8, be);
            if ((uint64_t)off + (uint64_t)cnt * tsz > len)
                continue;
            data = buf + off;
        }
        if (tag == want) {
            if (type)
                *type = ty;
            if (count)
                *count = cnt;
            return data;
        }
    }
    return NULL;
}

/* First element of a numeric tag; `def` when absent/unparsable. */
static long tiff_scalar(const unsigned char *buf, size_t len, int be,
                        uint16_t tag, long def)
{
    int type;
    uint32_t count;
    const unsigned char *d = tiff_tag(buf, len, be, tag, &type, &count);
    if (!d || count < 1)
        return def;
    if (type == 3)
        return tiff_u16(d, be);
    if (type == 4 || type == 9)
        return (long)tiff_u32(d, be);
    if (type == 1 || type == 6 || type == 7)
        return d[0];
    return def;
}

/* ColorMap entry (SHORT/LONG may hold 0..65535; caller shifts as needed) */
static unsigned tiff_cmap_val(const unsigned char *cmap, int type, int be,
                              uint32_t i)
{
    if (type == 3)
        return tiff_u16(cmap + i * 2, be);
    if (type == 4)
        return tiff_u32(cmap + i * 4, be);
    return cmap[i];
}

/* Bit-packed sample (palette modes): MSB-first within each byte. */
static unsigned tiff_getbits(const unsigned char *row, uint32_t x, int bps)
{
    unsigned v = 0;
    for (int i = 0; i < bps; i++) {
        size_t bp = (size_t)x * bps + i;
        v = (v << 1) | ((row[bp / 8] >> (7 - (int)(bp % 8))) & 1);
    }
    return v;
}

static unsigned char tiff_rev8(unsigned char b)
{
    b = (unsigned char)((b & 0xF0) >> 4 | (b & 0x0F) << 4);
    b = (unsigned char)((b & 0xCC) >> 2 | (b & 0x33) << 2);
    b = (unsigned char)((b & 0xAA) >> 1 | (b & 0x55) << 1);
    return b;
}

/* PackBits (compression 32773) into the caller's buffer; short input
 * or output overflow zero-fills the remainder. Returns bytes written. */
static int tiff_packbits(const unsigned char *in, size_t len,
                         unsigned char *out, size_t out_cap)
{
    size_t op = 0, ip = 0;
    while (ip < len && op < out_cap) {
        int n = (int)(signed char)in[ip++];
        if (n >= 0) { /* copy n+1 literals */
            size_t cnt = (size_t)n + 1;
            if (ip + cnt > len)
                break;
            if (op + cnt > out_cap)
                cnt = out_cap - op;
            memcpy(out + op, in + ip, cnt);
            ip += cnt;
            op += cnt;
        } else if (n != -128) { /* repeat next byte 1-n times; -128 = no-op */
            size_t cnt = (size_t)(1 - n);
            if (op + cnt > out_cap)
                cnt = out_cap - op;
            memset(out + op, in[ip], cnt);
            ip++;
            op += cnt;
        }
    }
    while (op < out_cap)
        out[op++] = 0;
    return (int)op;
}

/* TIFF LZW (compression 5), libtiff-compatible: codes are MSB-first
 * within the byte stream, CLEAR=256, EOI=257, first free code 258.
 * Code width runs 9->12 bits and is bumped one entry early (Aldus
 * behaviour libtiff implements: after storing entries 510/1022/2046).
 * Strings are (prefix, first-char, last-char) chains; the KwKwK case
 * (code == next free entry) appends the old string's first char.
 * Strips missing their EOI are tolerated (zero-filled remainder). */
static int tiff_lzw(const unsigned char *in, size_t len,
                    unsigned char *out, size_t out_cap)
{
    enum { ENT = 4096 };
    int prefix[ENT];
    unsigned char firstch[ENT], lastch[ENT];
    for (int i = 0; i < 256; i++) {
        prefix[i] = -1;
        firstch[i] = (unsigned char)i;
        lastch[i] = (unsigned char)i;
    }
    int *stack = malloc(out_cap + 1);
    if (!stack)
        return 0;
    size_t op = 0, bitpos = 0;
    int nbits = 9, next = 258, old = -1;
    size_t total_bits = len * 8;
    while (op < out_cap) {
        if (bitpos + (size_t)nbits > total_bits)
            break; /* ran out of data (strip lacked EOI) */
        int code = 0;
        for (int i = 0; i < nbits; i++) {
            size_t bp = bitpos + (size_t)i;
            code = (code << 1) | ((in[bp / 8] >> (7 - (int)(bp % 8))) & 1);
        }
        bitpos += (size_t)nbits;
        if (code == 256) { /* CLEAR: reset table and width */
            nbits = 9;
            next = 258;
            old = -1;
            if (bitpos + 9 > total_bits)
                break;
            code = 0;
            for (int i = 0; i < 9; i++) {
                size_t bp = bitpos + (size_t)i;
                code = (code << 1) | ((in[bp / 8] >> (7 - (int)(bp % 8))) & 1);
            }
            bitpos += 9;
            if (code == 257)
                break;
            out[op++] = (unsigned char)(code & 0xFF);
            old = code;
            continue;
        }
        if (code == 257)
            break; /* EOI */
        if (code > next || (code >= 256 && old < 0)) {
            free(stack);
            while (op < out_cap)
                out[op++] = 0;
            return (int)op; /* corrupt code: stop, zero-fill */
        }
        /* emit string(code): chain walk, last chars in reverse order.
         * KwKwK (code == next free entry): the entry being created is
         * string(old) + its first char — emit string(old), then it. */
        size_t sp = 0;
        for (int c = (code == next) ? old : code; c >= 0; ) {
            stack[sp++] = c;
            c = prefix[c];
        }
        while (sp > 0 && op < out_cap) {
            int cc = stack[--sp];
            out[op++] = lastch[cc];
        }
        if (code == next && op < out_cap)
            out[op++] = firstch[old]; /* KwKwK tail */
        if (op >= out_cap)
            break;
        /* add entry: string(old) + first char of string(code) */
        if (old >= 0 && next < ENT) {
            prefix[next] = old;
            firstch[next] = firstch[old];
            lastch[next] = (code == next) ? firstch[old] : firstch[code];
            next++;
            if (nbits < 12 && next >= (1 << nbits) - 1)
                nbits++;
        }
        old = code;
    }
    free(stack);
    while (op < out_cap)
        out[op++] = 0;
    return (int)op;
}

/* Baseline TIFF: II/MM byte order, IFD0, strip-organized. Supports
 * compression none/PackBits/LZW; BitsPerSample 1/2/4/8/16 (sub-byte
 * only with a palette); photometric 0/1/2/3; contiguous and planar
 * layouts; FillOrder 1/2. Clean errors (NULL + stderr) for Deflate,
 * horizontal predictor, tiles, and float samples. */
static unsigned char *tiff_decode(const unsigned char *buf, size_t len,
                                  int *ow, int *oh)
{
    if (len < 8)
        return tiff_fail("file too small");
    int be = (buf[0] == 'M');
    if (tiff_u16(buf + 2, be) != 42)
        return tiff_fail("bad magic");
    int type;
    uint32_t count;
    const unsigned char *d;

    d = tiff_tag(buf, len, be, 256, &type, &count); /* ImageWidth */
    if (!d || (type != 3 && type != 4) || count < 1)
        return tiff_fail("missing ImageWidth");
    uint32_t w = type == 3 ? (uint32_t)tiff_u16(d, be) : tiff_u32(d, be);
    d = tiff_tag(buf, len, be, 257, &type, &count); /* ImageLength */
    if (!d || (type != 3 && type != 4) || count < 1)
        return tiff_fail("missing ImageLength");
    uint32_t h = type == 3 ? (uint32_t)tiff_u16(d, be) : tiff_u32(d, be);
    if (!w || !h || (double)w * h > (double)MAX_PIXELS)
        return tiff_fail("dimensions too large");

    d = tiff_tag(buf, len, be, 258, &type, &count); /* BitsPerSample */
    if (!d || count < 1)
        return tiff_fail("missing BitsPerSample");
    uint32_t spp_tags = count;
    int bps0 = -1;
    for (uint32_t i = 0; i < count; i++) {
        int b = type == 3 ? tiff_u16(d + (size_t)i * 2, be)
                : type == 4 ? (int)tiff_u32(d + (size_t)i * 4, be) : -1;
        if (i > 0 && b != bps0)
            return tiff_fail("mixed BitsPerSample unsupported");
        bps0 = b;
        if (b != 1 && b != 2 && b != 4 && b != 8 && b != 16)
            return tiff_fail("BitsPerSample must be 1/2/4/8/16");
    }

    int spp = (int)tiff_scalar(buf, len, be, 277, 1); /* SamplesPerPixel */
    if (spp < 1 || spp > 4)
        return tiff_fail("SamplesPerPixel out of range");
    if (spp_tags >= 1 && (uint32_t)spp != spp_tags)
        return tiff_fail("SamplesPerPixel/BitsPerSample count mismatch");
    int photo = (int)tiff_scalar(buf, len, be, 262, 1);
    if (photo < 0 || photo > 3)
        return tiff_fail("bad PhotometricInterpretation");
    if (photo == 2 && spp != 3)
        return tiff_fail("RGB photometric needs SamplesPerPixel 3");
    if ((photo == 0 || photo == 1) && spp != 1 && spp != 3)
        return tiff_fail("grayscale photometric needs SamplesPerPixel 1/3");
    int comp = (int)tiff_scalar(buf, len, be, 259, 1);
    if (comp != 1 && comp != 5 && comp != 32773) {
        if (comp == 32946)
            return tiff_fail("Deflate compression unsupported "
                             "(re-save as none/PackBits/LZW)");
        return tiff_fail("unsupported compression");
    }
    if (tiff_scalar(buf, len, be, 317, 1) != 1)
        return tiff_fail("horizontal predictor unsupported");
    if (tiff_scalar(buf, len, be, 339, 1) != 1)
        return tiff_fail("float/special SampleFormat unsupported");
    int planar = (int)tiff_scalar(buf, len, be, 284, 1);
    if (planar != 1 && planar != 2)
        return tiff_fail("bad PlanarConfiguration");
    int fillorder = (int)tiff_scalar(buf, len, be, 266, 1);
    if (fillorder != 1 && fillorder != 2)
        return tiff_fail("bad FillOrder");

    const unsigned char *cmap = NULL;
    int cmap_type = 0;
    uint32_t cmap_count = 0;
    if (photo == 3) {
        cmap = tiff_tag(buf, len, be, 320, &cmap_type, &cmap_count);
        if (!cmap || cmap_count < 3)
            return tiff_fail("palette without ColorMap");
        if (bps0 > 8)
            return tiff_fail("palette BitsPerSample > 8 unsupported");
    } else if (bps0 < 8) {
        return tiff_fail("sub-byte samples need a palette photometric");
    }

    d = tiff_tag(buf, len, be, 273, &type, &count); /* StripOffsets */
    if (!d) {
        int t2;
        uint32_t c2;
        if (tiff_tag(buf, len, be, 322, &t2, &c2))
            return tiff_fail("tiled TIFF unsupported");
        return tiff_fail("missing StripOffsets");
    }
    uint32_t nstrips = count;
    d = tiff_tag(buf, len, be, 279, &type, &count); /* StripByteCounts */
    if (!d || count != nstrips)
        return tiff_fail("StripByteCounts mismatch");
    int sbc_type = type;
    if (nstrips == 0)
        return tiff_fail("no strips");

    uint32_t *offs = malloc(nstrips * sizeof(uint32_t));
    uint32_t *sbc = malloc(nstrips * sizeof(uint32_t));
    if (!offs || !sbc) {
        free(offs);
        free(sbc);
        return tiff_fail("out of memory");
    }
    {
        int t3;
        uint32_t c3;
        const unsigned char *od =
            tiff_tag(buf, len, be, 273, &t3, &c3);
        for (uint32_t i = 0; i < nstrips; i++)
            offs[i] = t3 == 3 ? (uint32_t)tiff_u16(od + (size_t)i * 2, be)
                              : tiff_u32(od + (size_t)i * 4, be);
    }
    for (uint32_t i = 0; i < nstrips; i++)
        sbc[i] = sbc_type == 3 ? (uint32_t)tiff_u16(d + (size_t)i * 2, be)
                               : tiff_u32(d + (size_t)i * 4, be);

    uint32_t rps = (uint32_t)tiff_scalar(buf, len, be, 278, (long)h);
    if (rps == 0 || rps > h)
        rps = h;
    uint32_t npp = (planar == 2) ? nstrips / (uint32_t)spp : nstrips;
    if (npp == 0) {
        free(offs);
        free(sbc);
        return tiff_fail("no strips per plane");
    }

    /* largest decompressed strip (planar strips carry one plane: w
     * samples per row, not w*spp) */
    size_t maxdec = 0;
    for (uint32_t i = 0; i < nstrips; i++) {
        uint32_t row0 = (i % npp) * rps;
        if (row0 >= h)
            continue;
        uint32_t rows = rps < h - row0 ? rps : h - row0;
        size_t dec = bps0 >= 8
                         ? (size_t)rows * w
                             * (planar == 2 ? 1u : (size_t)spp)
                             * (size_t)(bps0 / 8)
                         : ((size_t)rows * w * (size_t)bps0 + 7) / 8;
        if (dec > maxdec)
            maxdec = dec;
    }
    unsigned char *tmp = malloc(maxdec + 8);
    uint16_t *samples = calloc((size_t)w * h * (size_t)spp, 2);
    unsigned char *rgba = malloc((size_t)w * h * 4);
    if (!tmp || !samples || !rgba) {
        free(tmp);
        free(samples);
        free(rgba);
        free(offs);
        free(sbc);
        return tiff_fail("out of memory");
    }

    for (uint32_t i = 0; i < nstrips; i++) {
        uint32_t plane = (planar == 2) ? i / npp : 0;
        uint32_t row0 = (i % npp) * rps;
        if (row0 >= h)
            continue;
        uint32_t rows = rps < h - row0 ? rps : h - row0;
        size_t rowbytes = bps0 >= 8
                              ? (size_t)w
                                  * (planar == 2 ? 1u : (size_t)spp)
                                  * (size_t)(bps0 / 8)
                              : ((size_t)w * (size_t)bps0 + 7) / 8;
        size_t dec = rowbytes * rows;
        if ((uint64_t)offs[i] + sbc[i] > len) {
            free(tmp);
            free(samples);
            free(rgba);
            free(offs);
            free(sbc);
            return tiff_fail("strip out of bounds");
        }
        const unsigned char *src = buf + offs[i];
        if (comp == 1) {
            if (sbc[i] < dec) {
                free(tmp);
                free(samples);
                free(rgba);
                free(offs);
                free(sbc);
                return tiff_fail("truncated strip");
            }
            memcpy(tmp, src, dec);
        } else if (comp == 32773) {
            tiff_packbits(src, sbc[i], tmp, dec);
        } else {
            tiff_lzw(src, sbc[i], tmp, dec);
        }
        if (fillorder == 2)
            for (size_t j = 0; j < dec; j++)
                tmp[j] = tiff_rev8(tmp[j]);
        /* scatter samples into the w*h*spp grid (interleaved/planes) */
        for (uint32_t y = 0; y < rows; y++) {
            const unsigned char *sb = tmp + (size_t)y * rowbytes;
            if (bps0 == 8) {
                if (planar == 2) {
                    uint16_t *dst = samples + (size_t)plane * w * h +
                                    (size_t)(row0 + y) * w;
                    for (uint32_t x = 0; x < w; x++)
                        dst[x] = sb[x];
                } else {
                    uint16_t *dst = samples + ((size_t)(row0 + y) * w) * spp;
                    for (size_t x = 0; x < (size_t)w * spp; x++)
                        dst[x] = sb[x];
                }
            } else if (bps0 == 16) {
                if (planar == 2) {
                    uint16_t *dst = samples + (size_t)plane * w * h +
                                    (size_t)(row0 + y) * w;
                    for (uint32_t x = 0; x < w; x++)
                        dst[x] = (uint16_t)tiff_u16(sb + (size_t)x * 2, be);
                } else {
                    for (uint32_t x = 0; x < w; x++)
                        for (int s = 0; s < spp; s++) {
                            uint16_t v = (uint16_t)tiff_u16(
                                sb + ((size_t)x * spp + s) * 2, be);
                            samples[((size_t)(row0 + y) * w + x) * spp + s] =
                                v;
                        }
                }
            } else { /* 1/2/4-bit palette indices */
                for (uint32_t x = 0; x < w; x++)
                    samples[planar == 2
                                ? (size_t)plane * w * h +
                                      (size_t)(row0 + y) * w + x
                                : (size_t)(row0 + y) * w + x] =
                        tiff_getbits(sb, x, bps0);
            }
        }
    }

    /* colormap normalization: SHORT/LONG maps may hold 0..65535 */
    int cmap_shift = 0;
    if (photo == 3) {
        unsigned mx = 0;
        for (uint32_t i = 0; i < cmap_count; i++) {
            unsigned v = tiff_cmap_val(cmap, cmap_type, be, i);
            if (v > mx)
                mx = v;
        }
        cmap_shift = (cmap_type != 1 && mx > 255) ? 8 : 0;
    }

    for (size_t px = 0; px < (size_t)w * h; px++) {
        unsigned v[3] = {0, 0, 0};
        for (int s = 0; s < spp && s < 3; s++) {
            v[s] = planar == 2 ? samples[(size_t)s * w * h + px]
                               : samples[px * (size_t)spp + s];
            if (bps0 == 16)
                v[s] >>= 8;
        }
        if (photo == 0)
            for (int s = 0; s < spp && s < 3; s++)
                v[s] = 255u - v[s];
        unsigned char *dst = rgba + px * 4;
        if (photo == 3) {
            uint32_t nent = cmap_count / 3;
            unsigned idx = v[0];
            if (nent && idx >= nent)
                idx = nent - 1;
            dst[0] = (unsigned char)((tiff_cmap_val(cmap, cmap_type, be, idx)
                                      >> cmap_shift) & 255);
            dst[1] = (unsigned char)(
                (tiff_cmap_val(cmap, cmap_type, be, idx + nent)
                 >> cmap_shift) & 255);
            dst[2] = (unsigned char)(
                (tiff_cmap_val(cmap, cmap_type, be, idx + 2 * nent)
                 >> cmap_shift) & 255);
        } else if (photo == 2) {
            dst[0] = (unsigned char)(v[0] & 255);
            dst[1] = (unsigned char)(v[1] & 255);
            dst[2] = (unsigned char)(v[2] & 255);
        } else { /* photometric 0/1 */
            if (spp == 3) {
                dst[0] = (unsigned char)(v[0] & 255);
                dst[1] = (unsigned char)(v[1] & 255);
                dst[2] = (unsigned char)(v[2] & 255);
            } else {
                dst[0] = dst[1] = dst[2] = (unsigned char)(v[0] & 255);
            }
        }
        dst[3] = 255;
    }

    free(tmp);
    free(samples);
    free(offs);
    free(sbc);
    *ow = (int)w;
    *oh = (int)h;
    return rgba;
}

/* ------------------------------------------------------------------ */
/* Output buffer helpers (hand-rolled: no printf in the hot loop)     */
/* ------------------------------------------------------------------ */

static int ap_str(char *b, const char *s)
{
    size_t l = strlen(s);
    memcpy(b, s, l);
    return (int)l;
}

static int ap_u(char *b, unsigned v)
{
    char t[12];
    int n = 0;
    do {
        t[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    for (int i = 0; i < n; i++)
        b[i] = t[n - 1 - i];
    return n;
}

/* ------------------------------------------------------------------ */
/* stdin slurp (for `ffmpeg ... | asciiify -`)                        */
/* ------------------------------------------------------------------ */

static unsigned char *slurp_stdin(size_t *len_out)
{
    size_t cap = 1u << 20, len = 0;
    unsigned char *buf = malloc(cap);
    if (!buf)
        return NULL;
    for (;;) {
        if (len == cap) {
            /* Guard the doubling: cap * 2 wraps size_t on 32-bit platforms
             * (realloc(buf, 0) is implementation-defined), which would turn
             * the next fread into a heap overflow. 64-bit never gets here
             * (realloc fails first), but the guard makes it explicit. */
            if (cap > SIZE_MAX / 2) {
                free(buf);
                return NULL;
            }
            unsigned char *nb = realloc(buf, cap * 2);
            if (!nb) {
                free(buf);
                return NULL;
            }
            buf = nb;
            cap *= 2;
        }
        size_t r = fread(buf + len, 1, cap - len, stdin);
        if (r == 0)
            break;
        len += r;
    }
    *len_out = len;
    return buf;
}

static int term_cols(void)
{
    struct winsize ws;
    if (isatty(STDOUT_FILENO) && ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 &&
        ws.ws_col > 0)
        return ws.ws_col;
    return 100;
}

/* Resolve the --color auto policy from environment hints, in order:
 * stdout TTY status first (pipes/redirects get clean text so scripts
 * never receive stray SGR), then NO_COLOR (any non-empty value disables
 * color, per no-color.org), then TERM=dumb (no SGR at all, even with
 * COLORTERM set), then COLORTERM (truecolor/24bit -> full RGB), then
 * TERM (*256color -> xterm-256; anything unknown -> conservative
 * plain-text fallback). */
static int detect_color_depth(void)
{
    if (!isatty(STDOUT_FILENO))
        return DEPTH_NONE;
    const char *nc = getenv("NO_COLOR");
    if (nc && *nc)
        return DEPTH_NONE;
    const char *term = getenv("TERM");
    if (term && !strcmp(term, "dumb"))
        return DEPTH_NONE;
    const char *ct = getenv("COLORTERM");
    if (ct && (!strcmp(ct, "truecolor") || !strcmp(ct, "24bit")))
        return DEPTH_TRUE;
    if (term) {
        if (strstr(term, "256color"))
            return DEPTH_256;
    }
    return DEPTH_NONE;
}

/* Pixel bounds of cell (cx, cy) on the cols x rows grid. Shared by the
 * extraction and render loops so the clamping logic exists exactly once
 * (and cannot drift between them). */
static void cell_bounds(int cx, int cy, int cols, int rows, int w, int h,
                        int *px0, int *py0, int *px1, int *py1)
{
    *py0 = (int)((long long)cy * h / rows);
    *py1 = (int)((long long)(cy + 1) * h / rows);
    if (*py1 <= *py0)
        *py1 = *py0 + 1;
    if (*py1 > h) {
        *py0 = h - 1;
        *py1 = h;
    }
    *px0 = (int)((long long)cx * w / cols);
    *px1 = (int)((long long)(cx + 1) * w / cols);
    if (*px1 <= *px0)
        *px1 = *px0 + 1;
    if (*px1 > w) {
        *px0 = w - 1;
        *px1 = w;
    }
}

/* ------------------------------------------------------------------ */
/* Glyph luma mapping (shared by the sharpened and dithered paths)    */
/* ------------------------------------------------------------------ */

/* Map a cell's glyph luma through invert -> clamp -> gamma into the
 * 0..255 space used for ramp indexing. The unsharp mask (--sharpen) can
 * overshoot outside [0,255]: without the clamp, pow() receives a
 * negative base (NaN) and casting NaN to int is undefined behavior
 * (UBSan float-cast-overflow). Shared by the sharpened and dithered
 * glyph paths so both map identically. */
static double glyph_luma(double luma, int invert, double gamma)
{
    double l = invert ? 255.0 - luma : luma;
    if (l < 0.0)
        l = 0.0;
    if (l > 255.0)
        l = 255.0;
    if (gamma != 1.0)
        l = 255.0 * pow(l / 255.0, 1.0 / gamma);
    return l;
}

/* Ramp index for a 0..255 glyph luma: the rounding the dithered and
 * sharpened paths already used, clamped to the ramp. Callers pass finite
 * values (glyph_luma clamps; dither offsets and FS errors stay in double
 * range), so the float-to-int cast is defined. */
static int glyph_idx(double l, int ramp_len)
{
    int idx = (int)(l * (ramp_len - 1) / 255.0 + 0.5);
    if (idx < 0)
        idx = 0;
    if (idx > ramp_len - 1)
        idx = ramp_len - 1;
    return idx;
}

/* Deterministic film grain (--grain): xorshift32 with a fixed seed, so
 * the same image + options always yield the same noise (tests compare
 * outputs byte-for-byte). Returns uniform noise in [-amplitude,
 * +amplitude]. Noise is added to the raw cell luma before the invert/
 * gamma mapping, in every glyph path, so dithered, sharpened, and plain
 * renders see the same grain field. Glyph channel only — emitted colors
 * stay the exact cell averages. */
static int grain_noise(uint32_t *state, int amplitude)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return (int)(x % (uint32_t)(2 * amplitude + 1)) - amplitude;
}

/* Weber-style local-contrast scaling for the --preset small adaptive
 * edge gate: a cell whose luma range is small (flat or low-contrast
 * region) gets a proportionally lower edge threshold so faint structure
 * is not gated out; a range of 160+ keeps the full user threshold. The
 * p90-equivalent agreement gate still suppresses noise at the lowered
 * threshold — only genuine (if faint) structure passes. */
static inline double weber_factor(int range)
{
    double f = range / 160.0;
    if (f < 0.35)
        f = 0.35;
    return f > 1.0 ? 1.0 : f;
}

/* ------------------------------------------------------------------ */
/* Graphics protocols (--protocol) and braille mode                   */
/* ------------------------------------------------------------------ */

/* Environment detection for --protocol auto. Kitty sets
 * KITTY_WINDOW_ID (and TERM=xterm-kitty); iTerm2 sets TERM_PROGRAM
 * (and LC_TERMINAL) to iTerm.app. Sixel has no reliable env/terminfo
 * signal on modern terminals (foot/kitty do not advertise Sn/Rs), so
 * it stays explicit-only. */
static int detect_protocol(void)
{
    const char *ktw = getenv("KITTY_WINDOW_ID");
    if (ktw && *ktw)
        return PROTO_KITTY;
    const char *term = getenv("TERM");
    if (term && !strcmp(term, "xterm-kitty"))
        return PROTO_KITTY;
    const char *tp = getenv("TERM_PROGRAM");
    if (tp && !strcmp(tp, "iTerm.app"))
        return PROTO_ITERM;
    const char *lc = getenv("LC_TERMINAL");
    if (lc && !strcmp(lc, "iTerm.app"))
        return PROTO_ITERM;
    return PROTO_NONE;
}

/* Write n bytes to stdout, reporting a failed destination once. */
static int prot_write(const void *p, size_t n)
{
    if (fwrite(p, 1, n, stdout) != n) {
        fprintf(stderr, "asciiify: cannot write to stdout: %s\n",
                strerror(errno));
        return 1;
    }
    return 0;
}

/* Base64 encode (RFC 4648, padded) into out; returns the length. The
 * caller must allocate 4 * ((len + 2) / 3) + 1 bytes. */
static size_t b64_encode(const unsigned char *in, size_t len, char *out)
{
    static const char T[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0, o = 0;
    while (i + 3 <= len) {
        unsigned v = ((unsigned)in[i] << 16) | ((unsigned)in[i + 1] << 8) |
                     in[i + 2];
        out[o++] = T[(v >> 18) & 63];
        out[o++] = T[(v >> 12) & 63];
        out[o++] = T[(v >> 6) & 63];
        out[o++] = T[v & 63];
        i += 3;
    }
    size_t rem = len - i;
    if (rem == 1) {
        unsigned v = (unsigned)in[i] << 16;
        out[o++] = T[(v >> 18) & 63];
        out[o++] = T[(v >> 12) & 63];
        out[o++] = '=';
        out[o++] = '=';
    } else if (rem == 2) {
        unsigned v = ((unsigned)in[i] << 16) | ((unsigned)in[i + 1] << 8);
        out[o++] = T[(v >> 18) & 63];
        out[o++] = T[(v >> 12) & 63];
        out[o++] = T[(v >> 6) & 63];
        out[o++] = '=';
    }
    out[o] = '\0';
    return o;
}

/* Kitty graphics protocol: transmit + display a PNG. The data is
 * base64'd and chunked at 4096 chars (a multiple of 4, per protocol);
 * only the first escape carries the full control codes — continuations
 * just carry the "more chunks follow" flag (m=1) until the last one
 * (m=0). q=2 keeps the terminal from sending any response. */
static int emit_kitty(const unsigned char *png, size_t len)
{
    size_t b64len = 4 * ((len + 2) / 3);
    char *b64 = malloc(b64len + 1);
    if (!b64) {
        fprintf(stderr, "asciiify: out of memory\n");
        return 1;
    }
    b64_encode(png, len, b64);
    size_t off = 0;
    int first = 1;
    int rc = 0;
    while (off < b64len && !rc) {
        size_t take = b64len - off > 4096 ? 4096 : b64len - off;
        int eof = (off + take >= b64len);
        if (first) {
            rc = prot_write("\x1b_Ga=T,f=100,q=2,", 17);
            first = 0;
        } else {
            /* every chunk is a full APC sequence: ESC _ G ... ST */
            rc = prot_write("\x1b_G", 3);
        }
        char mseq[5] = { 'm', '=', eof ? '0' : '1', ';', '\0' };
        if (!rc)
            rc = prot_write(mseq, 4);
        if (!rc)
            rc = prot_write(b64 + off, take);
        if (!rc)
            rc = prot_write("\x1b\\", 2);
        off += take;
    }
    free(b64);
    return rc;
}

/* iTerm2 inline image protocol: one OSC 1337 escape carrying the whole
 * base64 payload (iTerm2 has no 4 KB chunk limit like kitty). size= is
 * the raw byte count, which lets iTerm2 preallocate. */
static int emit_iterm(const unsigned char *png, size_t len)
{
    size_t b64len = 4 * ((len + 2) / 3);
    char *b64 = malloc(b64len + 1);
    char hdr[64];
    if (!b64) {
        fprintf(stderr, "asciiify: out of memory\n");
        return 1;
    }
    b64_encode(png, len, b64);
    int hn = snprintf(hdr, sizeof hdr,
                      "\x1b]1337;File=inline=1;size=%lu:", (unsigned long)len);
    if (hn < 0 || (size_t)hn >= sizeof hdr) {
        fprintf(stderr, "asciiify: image too large for inline header\n");
        free(b64);
        return 1;
    }
    int rc = prot_write(hdr, (size_t)hn);
    if (!rc)
        rc = prot_write(b64, b64len);
    if (!rc)
        rc = prot_write("\x07", 1);
    free(b64);
    return rc;
}

/* Sixel (DEC SCS raster graphics). The preprocessed image is
 * box-averaged onto an 8x16-px-per-cell raster — matching the
 * terminal's assumed cell size, so the picture lands on exactly the
 * cols x rows grid — quantized with the same xterm-256 quantizer the
 * symbol modes use, then encoded band-major per DEC semantics: six
 * pixel rows per band, one pen pass per color per band, '$' between
 * passes, '-' between bands, '!' run-length for repeated columns.
 * This is the standard stream any sixel-capable terminal decodes. */
static int emit_sixel(const unsigned char *rgba, int w, int h, int cols,
                      int rows)
{
    int W = cols * 8, H = rows * 16;
    int bands = (H + 5) / 6;
    unsigned char *raster = malloc((size_t)W * (size_t)H);
    if (!raster) {
        fprintf(stderr, "asciiify: out of memory\n");
        return 1;
    }
    for (int ty = 0; ty < H; ty++) {
        for (int tx = 0; tx < W; tx++) {
            int px0, py0, px1, py1;
            cell_bounds(tx, ty, W, H, w, h, &px0, &py0, &px1, &py1);
            unsigned long sr = 0, sg = 0, sb = 0;
            for (int y = py0; y < py1; y++) {
                const unsigned char *rp = rgba + (size_t)y * w * 4;
                for (int x = px0; x < px1; x++) {
                    sr += rp[4 * x];
                    sg += rp[4 * x + 1];
                    sb += rp[4 * x + 2];
                }
            }
            unsigned long cnt = (unsigned long)(px1 - px0) *
                                (unsigned long)(py1 - py0);
            raster[(size_t)ty * W + tx] =
                (unsigned char)xterm256_quantize(
                    (int)((sr + cnt / 2) / cnt), (int)((sg + cnt / 2) / cnt),
                    (int)((sb + cnt / 2) / cnt));
        }
    }
    /* Palette: every xterm-256 index used anywhere in the raster. */
    unsigned char used[32] = { 0 };
    for (size_t i = 0; i < (size_t)W * (size_t)H; i++)
        used[raster[i] >> 3] |= (unsigned char)(1 << (raster[i] & 7));
    /* Exact output bound: count the pens used per band up front. One
     * pen pass costs at most W literal chars + a short '#pen' header;
     * the 2W+8 slack also covers '!' run encodings and separators. */
    int *band_pens = calloc((size_t)bands, sizeof(int));
    unsigned char *band_seen = calloc((size_t)bands * 32, 1);
    if (!band_pens || !band_seen) {
        fprintf(stderr, "asciiify: out of memory\n");
        free(raster);
        free(band_pens);
        free(band_seen);
        return 1;
    }
    for (int y = 0; y < H; y++) {
        int b = y / 6;
        for (int x = 0; x < W; x++) {
            unsigned p = raster[(size_t)y * W + x];
            if (!(band_seen[(size_t)b * 32 + (p >> 3)] & (1 << (p & 7)))) {
                band_seen[(size_t)b * 32 + (p >> 3)] |=
                    (unsigned char)(1 << (p & 7));
                band_pens[b]++;
            }
        }
    }
    size_t cap = 4096;
    for (int b = 0; b < bands; b++)
        cap += (size_t)band_pens[b] * ((size_t)W * 2 + 8) + 8;
    char *buf = malloc(cap);
    unsigned char *pattern = malloc((size_t)W);
    if (!buf || !pattern) {
        fprintf(stderr, "asciiify: out of memory\n");
        free(raster);
        free(band_pens);
        free(band_seen);
        free(buf);
        free(pattern);
        return 1;
    }
    size_t n = 0;
    /* Hide cursor, open DCS, sixel raster header "px;py;width;height */
    memcpy(buf + n, "\x1b[?25l\x1bP0;1;0q\"1;1;", 19);
    n += 19;
    n += (size_t)ap_u(buf + n, (unsigned)W);
    buf[n++] = ';';
    n += (size_t)ap_u(buf + n, (unsigned)H);
    for (int pen = 0; pen < 256; pen++) {
        if (!(used[pen >> 3] & (1 << (pen & 7))))
            continue;
        int r, g, b;
        xterm256_rgb(pen, &r, &g, &b);
        buf[n++] = '#';
        n += (size_t)ap_u(buf + n, (unsigned)pen);
        n += (size_t)ap_str(buf + n, ";2;");
        n += (size_t)ap_u(buf + n, (unsigned)((r * 100 + 127) / 255));
        buf[n++] = ';';
        n += (size_t)ap_u(buf + n, (unsigned)((g * 100 + 127) / 255));
        buf[n++] = ';';
        n += (size_t)ap_u(buf + n, (unsigned)((b * 100 + 127) / 255));
    }
    for (int b = 0; b < bands; b++) {
        int y0 = b * 6, y1 = y0 + 6;
        if (y1 > H)
            y1 = H;
        int first_pen = 1;
        for (int pen = 0; pen < 256; pen++) {
            if (!(band_seen[(size_t)b * 32 + (pen >> 3)] & (1 << (pen & 7))))
                continue;
            for (int x = 0; x < W; x++) {
                unsigned char pb = 0;
                for (int y = y0; y < y1; y++)
                    if (raster[(size_t)y * W + x] == (unsigned char)pen)
                        pb |= (unsigned char)(1 << (y - y0));
                pattern[x] = pb;
            }
            if (!first_pen)
                buf[n++] = '$'; /* CR: next pen pass, same band */
            first_pen = 0;
            buf[n++] = '#';
            n += (size_t)ap_u(buf + n, (unsigned)pen);
            int x = 0;
            while (x < W) {
                unsigned char v = pattern[x];
                int total = 1;
                while (x + total < W && pattern[x + total] == v)
                    total++;
                char chr = (char)(0x3F + v);
                if (total < 4) {
                    memset(buf + n, chr, (size_t)total);
                    n += (size_t)total;
                } else {
                    buf[n++] = '!';
                    int rem = total;
                    while (rem > 0) {
                        int cnt = rem > 255 ? 255 : rem;
                        n += (size_t)ap_u(buf + n, (unsigned)cnt);
                        buf[n++] = chr;
                        rem -= cnt;
                    }
                }
                x += total;
            }
        }
        if (b < bands - 1)
            buf[n++] = '-'; /* GNL: advance to the next band */
    }
    /* String terminator, newline, restore cursor. */
    memcpy(buf + n, "\x1b\\\n\x1b[?25h", 9);
    n += 9;
    int rc = prot_write(buf, n);
    free(raster);
    free(band_pens);
    free(band_seen);
    free(buf);
    free(pattern);
    return rc;
}

/* Dispatch --protocol output. kitty/iterm send PNG data: input PNGs
 * pass through byte-identical (png_pass), anything else — or an
 * EXIF-rotated JPEG — is re-encoded from the decoded pixels. sixel
 * renders the preprocessed RGBA onto the cols x rows cell grid.
 * Symbol options are ignored here. */
static int render_protocol(int proto, const unsigned char *rgba, int w,
                           int h, const unsigned char *png_pass,
                           size_t png_pass_len, int cols, int rows)
{
    if (proto == PROTO_KITTY || proto == PROTO_ITERM) {
        const unsigned char *png = png_pass;
        size_t png_len = png_pass_len;
        unsigned char *enc = NULL;
        int enc_len = 0;
        if (!png) {
            png = stbi_write_png_to_mem(rgba, (ptrdiff_t)w * 4, w, h, 4,
                                        &enc_len);
            if (!png) {
                fprintf(stderr, "asciiify: PNG re-encode failed\n");
                return 1;
            }
            enc = (unsigned char *)png; /* stb_image_write malloc'd it */
            png_len = (size_t)enc_len;
        }
        int rc = (proto == PROTO_KITTY) ? emit_kitty(png, png_len)
                                        : emit_iterm(png, png_len);
        free(enc);
        return rc;
    }
    /* sixel: guard the raster size before allocating (cols*8 wide,
     * rows*16 tall; the 16 MP cap keeps the quantize loop and buffers
     * reasonable — reduce -w for more). */
    if (cols > 2048 || (double)cols * 8.0 * (double)rows * 16.0 > 16.0e6) {
        fprintf(stderr,
                "asciiify: sixel raster too large: %d cols x %d rows "
                "(max 2048 cols / 16 MP; reduce -w)\n",
                cols, rows);
        return 1;
    }
    return emit_sixel(rgba, w, h, cols, rows);
}

/* Braille dot bits for one cell: the cell splits into a 2-wide by
 * 4-tall grid of sub-cells, each box-averaged to a Rec.709 luma, run
 * through the same invert/gamma curve as the ramp modes (glyph_luma),
 * and thresholded at mid-gray. Bright sub-cells become dots (light
 * foreground on the terminal's dark background). Dot order per the
 * Unicode braille pattern: left column rows top->bottom = dots 1,2,3,7
 * (bits 0x01, 0x02, 0x04, 0x40), right column = dots 4,5,6,8 (bits
 * 0x08, 0x10, 0x20, 0x80). Sub-cell splits use integer rounding, so
 * tiny cells degrade gracefully (a 1-px cell maps every sub-cell onto
 * that pixel; a 2-row cell doubles the top rows). */
static unsigned braille_bits(const unsigned char *rgba, int w, int px0,
                             int py0, int px1, int py1, int invert,
                             double gamma)
{
    static const unsigned DOTBIT[4][2] = {
        { 0x01, 0x08 }, { 0x02, 0x10 }, { 0x04, 0x20 }, { 0x40, 0x80 }
    };
    int cw = px1 - px0, ch = py1 - py0;
    unsigned bits = 0;
    for (int r = 0; r < 4; r++) {
        int y0 = py0 + (int)((long long)r * ch / 4);
        int y1 = py0 + (int)((long long)(r + 1) * ch / 4);
        if (y1 <= y0)
            y1 = y0 + 1;
        if (y1 > py1)
            y1 = py1;
        for (int c = 0; c < 2; c++) {
            int x0 = px0 + (int)((long long)c * cw / 2);
            int x1 = px0 + (int)((long long)(c + 1) * cw / 2);
            if (x1 <= x0)
                x1 = x0 + 1;
            if (x1 > px1)
                x1 = px1;
            unsigned long s = 0;
            for (int y = y0; y < y1; y++) {
                const unsigned char *rp = rgba + (size_t)y * w * 4;
                for (int x = x0; x < x1; x++)
                    s += (2126u * rp[4 * x] + 7152u * rp[4 * x + 1] +
                          722u * rp[4 * x + 2]) / 10000u;
            }
            unsigned long cnt = (unsigned long)(y1 - y0) *
                                (unsigned long)(x1 - x0);
            int lv = (int)((s + cnt / 2) / cnt);
            if (glyph_luma((double)lv, invert, gamma) >= 128.0)
                bits |= DOTBIT[r][c];
        }
    }
    return bits;
}

/* ------------------------------------------------------------------ */
/* Main                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    Options opt = {
        .cols = 0, .aspect = 2.0, .edge_thresh = 64, .mode = MODE_TRUECOLOR,
        .ramp = NULL, .invert = 0, .dither = 0, .dither_intensity = 100,
        .grain = 0, .brightness = 0,
        .contrast = 100, .saturation = 100, .extractor = 0, .bg_set = 0,
        .bg_r = 0, .bg_g = 0, .bg_b = 0, .gamma = 1.0, .sharpen = 0.0,
        .perceptual = 0, .color = COLOR_UNSET, .adaptive_edge = 0,
        .protocol = PROTO_NONE
    };
    const char *imgpath = NULL;

    static struct option long_opts[] = {
        { "cols", required_argument, 0, 'w' },
        { "aspect", required_argument, 0, 'a' },
        { "edges", required_argument, 0, 'e' },
        { "mode", required_argument, 0, 'm' },
        { "ramp", required_argument, 0, 'r' },
        { "invert", no_argument, 0, 'i' },
        { "dither", optional_argument, 0, 'd' },
        { "dither-intensity", required_argument, 0, OPT_DITHER_INTENSITY },
        { "grain", required_argument, 0, OPT_GRAIN },
        { "brightness", required_argument, 0, OPT_BRIGHTNESS },
        { "contrast", required_argument, 0, OPT_CONTRAST },
        { "saturation", required_argument, 0, OPT_SATURATION },
        { "bg", required_argument, 0, OPT_BG },
        { "color-extractor", required_argument, 0, OPT_EXTRACTOR },
        { "gamma", required_argument, 0, 'Y' },
        { "sharpen", required_argument, 0, OPT_SHARPEN },
        { "perceptual", no_argument, 0, OPT_PERCEPTUAL },
        { "color", required_argument, 0, OPT_COLOR },
        { "preset", required_argument, 0, OPT_PRESET },
        { "protocol", required_argument, 0, OPT_PROTOCOL },
        { "plain", no_argument, 0, OPT_PLAIN },
        { "help", no_argument, 0, 'h' },
        { "version", no_argument, 0, 'V' },
        { 0, 0, 0, 0 }
    };

    int c;
    while ((c = getopt_long(argc, argv, "w:a:e:m:r:Y:d::idhV", long_opts, NULL)) != -1) {
        switch (c) {
        case 'w':
            opt.cols = atoi(optarg);
            if (opt.cols < 0) {
                fprintf(stderr, "asciiify: --cols must be >= 0\n");
                return 1;
            }
            break;
        case 'a':
            opt.aspect = atof(optarg);
            if (!(opt.aspect > 0)) {
                fprintf(stderr, "asciiify: --aspect must be > 0\n");
                return 1;
            }
            break;
        case 'e':
            opt.edge_thresh = atoi(optarg);
            if (opt.edge_thresh < 0 || opt.edge_thresh > 255) {
                fprintf(stderr, "asciiify: --edges must be 0-255\n");
                return 1;
            }
            break;
        case 'm':
            if (!strcmp(optarg, "truecolor"))
                opt.mode = MODE_TRUECOLOR;
            else if (!strcmp(optarg, "bgfill"))
                opt.mode = MODE_BGFILL;
            else if (!strcmp(optarg, "256"))
                opt.mode = MODE_256;
            else if (!strcmp(optarg, "luma"))
                opt.mode = MODE_LUMA;
            else if (!strcmp(optarg, "halfblock"))
                opt.mode = MODE_HALF;
            else if (!strcmp(optarg, "braille"))
                opt.mode = MODE_BRAILLE;
            else {
                fprintf(stderr,
                        "asciiify: unknown mode '%s' "
                        "(truecolor|bgfill|256|luma|halfblock|braille)\n",
                        optarg);
                return 1;
            }
            break;
        case 'r':
            if (!strcmp(optarg, "classic"))
                opt.ramp = RAMP_CLASSIC;
            else if (!strcmp(optarg, "blocks"))
                opt.ramp = RAMP_BLOCKS;
            else if (!strcmp(optarg, "simple"))
                opt.ramp = RAMP_SIMPLE;
            else if (!strcmp(optarg, "dots"))
                opt.ramp = RAMP_DOTS;
            else if (*optarg)
                opt.ramp = optarg;
            else {
                fprintf(stderr, "asciiify: empty ramp\n");
                return 1;
            }
            if (!utf8_valid(opt.ramp)) {
                fprintf(stderr, "asciiify: invalid UTF-8 in ramp\n");
                return 1;
            }
            break;
        case 'i':
            opt.invert = 1;
            break;
        case 'd':
            if (!optarg || !strcmp(optarg, "fs"))
                opt.dither = 1;
            else if (!strcmp(optarg, "bayer"))
                opt.dither = 2;
            else if (!strcmp(optarg, "blue"))
                opt.dither = 3;
            else {
                fprintf(stderr, "asciiify: unknown dither '%s' (fs|bayer|blue)\n",
                        optarg);
                return 1;
            }
            break;
        case OPT_DITHER_INTENSITY:
            opt.dither_intensity = atoi(optarg);
            if (opt.dither_intensity < 0 || opt.dither_intensity > 100) {
                fprintf(stderr,
                        "asciiify: --dither-intensity must be 0-100\n");
                return 1;
            }
            break;
        case OPT_GRAIN:
            opt.grain = atoi(optarg);
            if (opt.grain < 0 || opt.grain > 100) {
                fprintf(stderr, "asciiify: --grain must be 0-100\n");
                return 1;
            }
            break;
        case OPT_BRIGHTNESS:
            opt.brightness = atoi(optarg);
            if (opt.brightness < -100 || opt.brightness > 100) {
                fprintf(stderr, "asciiify: --brightness must be -100..100\n");
                return 1;
            }
            break;
        case OPT_CONTRAST:
            opt.contrast = atoi(optarg);
            if (opt.contrast < 0 || opt.contrast > 300) {
                fprintf(stderr, "asciiify: --contrast must be 0..300\n");
                return 1;
            }
            break;
        case OPT_SATURATION:
            opt.saturation = atoi(optarg);
            if (opt.saturation < 0 || opt.saturation > 300) {
                fprintf(stderr, "asciiify: --saturation must be 0..300\n");
                return 1;
            }
            break;
        case OPT_BG: {
            int r, g, b;
            if (sscanf(optarg, "%d,%d,%d", &r, &g, &b) != 3 || r < 0 ||
                r > 255 || g < 0 || g > 255 || b < 0 || b > 255) {
                fprintf(stderr, "asciiify: --bg needs R,G,B each 0-255\n");
                return 1;
            }
            opt.bg_set = 1;
            opt.bg_r = r;
            opt.bg_g = g;
            opt.bg_b = b;
            break;
        }
        case OPT_EXTRACTOR:
            if (!strcmp(optarg, "average"))
                opt.extractor = 0;
            else if (!strcmp(optarg, "median"))
                opt.extractor = 1;
            else {
                fprintf(stderr,
                        "asciiify: unknown extractor '%s' (average|median)\n",
                        optarg);
                return 1;
            }
            break;
        case 'Y':
            opt.gamma = atof(optarg);
            if (!(opt.gamma >= 0.2 && opt.gamma <= 5.0)) {
                fprintf(stderr, "asciiify: --gamma must be 0.2-5.0\n");
                return 1;
            }
            break;
        case OPT_SHARPEN:
            opt.sharpen = atof(optarg);
            if (!(opt.sharpen >= 0.0 && opt.sharpen <= 2.0)) {
                fprintf(stderr, "asciiify: --sharpen must be 0.0-2.0\n");
                return 1;
            }
            break;
        case OPT_PERCEPTUAL:
            opt.perceptual = 1;
            break;
        case OPT_COLOR:
            if (!strcmp(optarg, "auto"))
                opt.color = COLOR_AUTO;
            else if (!strcmp(optarg, "always"))
                opt.color = COLOR_ALWAYS;
            else if (!strcmp(optarg, "never"))
                opt.color = COLOR_NEVER;
            else {
                fprintf(stderr,
                        "asciiify: unknown --color '%s' (auto|always|never)\n",
                        optarg);
                return 1;
            }
            break;
        case OPT_PRESET:
            if (!strcmp(optarg, "small"))
                opt.adaptive_edge = 1;
            else {
                fprintf(stderr, "asciiify: unknown preset '%s' (small)\n",
                        optarg);
                return 1;
            }
            break;
        case OPT_PROTOCOL:
            if (!strcmp(optarg, "auto"))
                opt.protocol = PROTO_AUTO;
            else if (!strcmp(optarg, "kitty"))
                opt.protocol = PROTO_KITTY;
            else if (!strcmp(optarg, "iterm"))
                opt.protocol = PROTO_ITERM;
            else if (!strcmp(optarg, "sixel"))
                opt.protocol = PROTO_SIXEL;
            else {
                fprintf(stderr,
                        "asciiify: unknown --protocol '%s' "
                        "(kitty|iterm|sixel|auto)\n",
                        optarg);
                return 1;
            }
            break;
        case OPT_PLAIN:
            opt.mode = MODE_PLAIN;
            break;
        case 'h':
            usage(stdout);
            return 0;
        case 'V':
            printf("asciiify %s\n", VERSION);
            return 0;
        default:
            usage(stderr);
            return 1;
        }
    }

    if (optind < argc)
        imgpath = argv[optind++];
    if (optind != argc || !imgpath) {
        fprintf(stderr, "asciiify: one image argument required\n");
        usage(stderr);
        return 1;
    }

    /* ---- color policy resolution ----
     * Omitted flag (COLOR_UNSET) keeps the historical behavior: SGR per
     * --mode regardless of TTY/NO_COLOR, so scripts that parse the
     * colored output keep working. --plain is a mode, so it stays
     * glyphs-only under every policy; --color never collapses to the
     * same glyphs-only output; auto picks the depth from environment
     * hints (see detect_color_depth). Under DEPTH_256, color modes are
     * downgraded to xterm-256 SGR; explicit --mode 256 is never
     * upgraded. */
    int depth;
    if (opt.color == COLOR_NEVER)
        depth = DEPTH_NONE;
    else if (opt.color == COLOR_AUTO)
        depth = detect_color_depth();
    else
        depth = DEPTH_TRUE; /* COLOR_ALWAYS or COLOR_UNSET */
    int eff_mode = (depth == DEPTH_NONE) ? MODE_PLAIN : opt.mode;

    /* ---- graphics protocol resolution ----
     * PROTO_AUTO detects kitty/iterm from the environment; when nothing
     * is detected (or detection is not applicable) it falls back to the
     * symbol pipeline with a one-line stderr note. Explicit protocols
     * are used as given — sixel is explicit-only. */
    int proto = opt.protocol;
    if (proto == PROTO_AUTO) {
        proto = detect_protocol();
        if (proto == PROTO_NONE)
            fprintf(stderr,
                    "asciiify: no graphics protocol detected; "
                    "rendering symbols\n");
    }

    /* ---- load image ----
     * Everything is read into memory first: the pixel-count guard below
     * needs the raw bytes before stb can allocate anything. */
    unsigned char *rgba = NULL;
    unsigned char *membuf = NULL;
    size_t memlen = 0;
    int w = 0, h = 0, comp = 0;
    /* All heap buffers, NULL-initialized up front so the cleanup label
     * at the end frees whatever is live regardless of which stage an
     * error occurred at (free(NULL) is a no-op). Keeps error/OOM paths
     * leak-clean for LeakSanitizer. */
    int *cell_r = NULL, *cell_g = NULL, *cell_b = NULL, *cell_l = NULL;
    int *cell_rng = NULL; /* per-cell luma range (--preset small only) */
    int (*hist)[256] = NULL;
    double *dl = NULL;
    double *sh = NULL;   /* unsharp-masked glyph luma (--sharpen > 0 only) */
    unsigned char *blur = NULL, *luma = NULL;
    char *rowbuf = NULL;
    unsigned char *png_pass = NULL; /* kitty/iterm: input PNG bytes */
    size_t png_pass_len = 0;
    int rc = 0;
    if (!strcmp(imgpath, "-")) {
        membuf = slurp_stdin(&memlen);
        if (!membuf || memlen == 0) {
            fprintf(stderr, "asciiify: nothing readable on stdin\n");
            rc = 1;
            goto cleanup;
        }
        if (memlen > (size_t)INT_MAX) {
            fprintf(stderr, "asciiify: stdin image too large\n");
            rc = 1;
            goto cleanup;
        }
    } else {
        FILE *f = fopen(imgpath, "rb");
        if (!f) {
            fprintf(stderr, "asciiify: cannot open '%s'\n", imgpath);
            rc = 1;
            goto cleanup;
        }
        if (fseek(f, 0, SEEK_END) != 0) {
            fclose(f);
            fprintf(stderr, "asciiify: cannot seek '%s'\n", imgpath);
            rc = 1;
            goto cleanup;
        }
        long fsz = ftell(f);
        if (fsz <= 0 || fsz > 1073741824L) { /* 1 GiB cap */
            fclose(f);
            fprintf(stderr, "asciiify: '%s' is empty or over 1 GiB\n", imgpath);
            rc = 1;
            goto cleanup;
        }
        rewind(f);
        membuf = malloc((size_t)fsz);
        if (!membuf || fread(membuf, 1, (size_t)fsz, f) != (size_t)fsz) {
            fclose(f);
            fprintf(stderr, "asciiify: cannot read '%s'\n", imgpath);
            rc = 1;
            goto cleanup; /* cleanup frees membuf (NULL if malloc failed) */
        }
        fclose(f);
        memlen = (size_t)fsz;
    }
    /* Pixel-count guard: stb allocates ~4 bytes per pixel (plus slack)
     * and we allocate more buffers on top, so absurd dimensions
     * (e.g. 16K x 16K) would otherwise OOM the machine. */
    {
        int iw = 0, ih = 0, ic = 0;
        if (stbi_info_from_memory(membuf, (int)memlen, &iw, &ih, &ic) &&
            (double)iw * (double)ih > (double)MAX_PIXELS) {
            fprintf(stderr,
                    "asciiify: image too large: %d x %d (~%.0f MP, max %d MP)\n",
                    iw, ih, (double)iw * ih / 1e6, MAX_PIXELS / 1000000);
            rc = 1;
            goto cleanup;
        }
    }
    int is_jpeg = memlen >= 2 && membuf[0] == 0xFF && membuf[1] == 0xD8;
    int orient = is_jpeg ? jpeg_exif_orientation(membuf, memlen) : 0;
    /* QOI and baseline TIFF: stb_image covers neither — decode here.
     * Detection is by magic; the decoders re-validate everything. */
    int is_qoi = memlen >= 14 && !memcmp(membuf, "qoif", 4);
    int is_tiff = memlen >= 4 &&
        ((membuf[0] == 'I' && membuf[1] == 'I') ||
         (membuf[0] == 'M' && membuf[1] == 'M')) &&
        (membuf[0] == 'I' ? (membuf[2] == 42 && membuf[3] == 0)
                          : (membuf[2] == 0 && membuf[3] == 42));
    if (is_qoi) {
        rgba = qoi_decode(membuf, memlen, &w, &h);
        if (!rgba) {
            fprintf(stderr, "asciiify: cannot load '%s': bad QOI\n", imgpath);
            rc = 1;
            goto cleanup;
        }
        comp = 4;
    } else if (is_tiff) {
        rgba = tiff_decode(membuf, memlen, &w, &h);
        if (!rgba) {
            rc = 1; /* reason already reported on stderr by tiff_decode */
            goto cleanup;
        }
        comp = 4;
    } else {
        rgba = stbi_load_from_memory(membuf, (int)memlen, &w, &h, &comp, 4);
        if (!rgba || w <= 0 || h <= 0) {
            fprintf(stderr, "asciiify: cannot load '%s': %s\n", imgpath,
                    stbi_failure_reason());
            rc = 1;
            goto cleanup;
        }
    }
    /* kitty/iterm passthrough: a PNG input with no EXIF rotation to
     * apply is sent byte-identical — take ownership of the read buffer
     * instead of freeing it (cleanup frees png_pass). Non-PNG inputs
     * (and rotated JPEGs) go through the re-encode path instead. */
    if ((proto == PROTO_KITTY || proto == PROTO_ITERM) && orient < 2 &&
        memlen >= 8 && !memcmp(membuf, "\x89PNG\r\n\x1a\n", 8)) {
        png_pass = membuf;
        png_pass_len = memlen;
        membuf = NULL;
    }
    free(membuf);
    membuf = NULL; /* cleanup label frees it too; free(NULL) is safe */
    /* JPEGs from phones/cameras store pixels rotated/flipped relative to
     * the scene and record the fix in an EXIF orientation tag; apply it
     * so photos render upright (PNG/GIF carry no EXIF orientation). */
    if (orient >= 2 && orient <= 8) {
        unsigned char *rot = apply_exif_orientation(rgba, &w, &h, orient);
        if (!rot) {
            fprintf(stderr, "asciiify: out of memory\n");
            rc = 1;
            goto cleanup;
        }
        rgba = rot;
    }

    size_t npix = (size_t)w * (size_t)h;

    /* ---- preprocessing: alpha composite, then contrast/brightness/
     * saturation (in that order), clamped to 0..255 ---- */
    if (opt.bg_set || opt.brightness != 0 || opt.contrast != 100 ||
        opt.saturation != 100) {
        for (size_t i = 0; i < npix; i++) {
            unsigned char *p = rgba + 4 * i;
            if (opt.bg_set && p[3] != 255) {
                int a = p[3], ia = 255 - a;
                p[0] = (unsigned char)((p[0] * a + opt.bg_r * ia + 127) / 255);
                p[1] = (unsigned char)((p[1] * a + opt.bg_g * ia + 127) / 255);
                p[2] = (unsigned char)((p[2] * a + opt.bg_b * ia + 127) / 255);
            }
            int r = p[0], g = p[1], b = p[2];
            if (opt.contrast != 100) {
                r = (r - 128) * opt.contrast / 100 + 128;
                g = (g - 128) * opt.contrast / 100 + 128;
                b = (b - 128) * opt.contrast / 100 + 128;
            }
            if (opt.brightness != 0) {
                r += opt.brightness;
                g += opt.brightness;
                b += opt.brightness;
            }
            if (opt.saturation != 100) {
                int l = (2126 * r + 7152 * g + 722 * b) / 10000;
                r = l + (r - l) * opt.saturation / 100;
                g = l + (g - l) * opt.saturation / 100;
                b = l + (b - l) * opt.saturation / 100;
            }
            p[0] = (unsigned char)CLAMP(r);
            p[1] = (unsigned char)CLAMP(g);
            p[2] = (unsigned char)CLAMP(b);
            p[3] = 255;
        }
    }

    /* ---- grid geometry ----
     * Validate before casting or allocating: rows follows from the image
     * aspect and -w accepts any int, so an oversized grid must be a clean
     * error rather than a double->int cast outside int range, a truncated
     * rows*cols product, or an impractical allocation. -w 0 stays
     * auto-width; valid inputs keep the one-row minimum. MAX_GRID_COLS
     * keeps the row-buffer capacity (cols*64 + 128) and its int byte
     * counter representable as int. */
    int cols = opt.cols > 0 ? opt.cols : term_cols();
    if (cols > MAX_GRID_COLS) {
        fprintf(stderr, "asciiify: --cols too large (max %d)\n",
                MAX_GRID_COLS);
        rc = 1;
        goto cleanup;
    }
    double rows_d = (double)cols * (double)h / (double)w / opt.aspect + 0.5;
    if (rows_d > (double)INT_MAX) {
        fprintf(stderr,
                "asciiify: output grid too tall: %d cols would need more "
                "than %d rows (reduce -w or --aspect)\n",
                cols, INT_MAX);
        rc = 1;
        goto cleanup;
    }
    int rows = (int)rows_d;
    if (rows < 1)
        rows = 1;
    /* Checked rows*cols: the division form cannot overflow size_t, and
     * MAX_GRID_CELLS bounds the grid allocations below. */
    if ((size_t)rows > (size_t)MAX_GRID_CELLS / (size_t)cols) {
        fprintf(stderr,
                "asciiify: output grid too large: %d x %d cells (max %u)\n",
                cols, rows, MAX_GRID_CELLS);
        rc = 1;
        goto cleanup;
    }

    /* ---- graphics protocol output (bypasses the symbol pipeline) ----
     * kitty/iterm send PNG data; sixel renders the preprocessed RGBA
     * onto the cols x rows cell grid (8x16 px per cell). Symbol options
     * are ignored; the final flush check mirrors the symbol path. */
    if (proto != PROTO_NONE) {
        rc = render_protocol(proto, rgba, w, h, png_pass, png_pass_len,
                             cols, rows);
        if (rc == 0 && fflush(stdout) != 0) {
            fprintf(stderr, "asciiify: cannot flush stdout: %s\n",
                    strerror(errno));
            rc = 1;
        }
        goto cleanup;
    }

    const char *ramp = opt.ramp ? opt.ramp : RAMP_CLASSIC;
    int ramp_len = utf8_count(ramp);
    if (ramp_len < 2) {
        fprintf(stderr, "asciiify: ramp needs at least 2 glyphs\n");
        rc = 1;
        goto cleanup;
    }

    /* ---- per-cell color extraction (the fidelity guarantee) ---- */
    size_t ncell = (size_t)rows * (size_t)cols;
    cell_r = malloc(ncell * sizeof(int));
    cell_g = malloc(ncell * sizeof(int));
    cell_b = malloc(ncell * sizeof(int));
    cell_l = malloc(ncell * sizeof(int));
    if (!cell_r || !cell_g || !cell_b || !cell_l ||
        (opt.extractor == 1 && !(hist = malloc(3 * sizeof *hist))) ||
        (opt.adaptive_edge && !(cell_rng = malloc(ncell * sizeof(int))))) {
        fprintf(stderr, "asciiify: out of memory\n");
        rc = 1;
        goto cleanup;
    }

    for (int cy = 0; cy < rows; cy++) {
        for (int cx = 0; cx < cols; cx++) {
            int px0, py0, px1, py1;
            cell_bounds(cx, cy, cols, rows, w, h, &px0, &py0, &px1, &py1);
            size_t ci = (size_t)cy * cols + cx;
            int ar, ag, ab;
            /* luma min/max for the --preset small adaptive edge gate;
             * stays unused (no per-pixel cost) when cell_rng is NULL */
            int lmin = 255, lmax = 0;
            if (hist) {
                /* median: one histogram pass per channel */
                memset(hist, 0, 3 * 256 * sizeof(int));
                for (int y = py0; y < py1; y++) {
                    const unsigned char *rp = rgba + (size_t)y * w * 4;
                    for (int x = px0; x < px1; x++) {
                        hist[0][rp[4 * x]]++;
                        hist[1][rp[4 * x + 1]]++;
                        hist[2][rp[4 * x + 2]]++;
                        if (cell_rng) {
                            int lv = (2126 * rp[4 * x] +
                                      7152 * rp[4 * x + 1] +
                                      722 * rp[4 * x + 2]) / 10000;
                            if (lv < lmin) lmin = lv;
                            if (lv > lmax) lmax = lv;
                        }
                    }
                }
                int cnt = (px1 - px0) * (py1 - py0);
                int half = cnt / 2;
                ar = hist_median(hist[0], half);
                ag = hist_median(hist[1], half);
                ab = hist_median(hist[2], half);
            } else {
                /* box average (default; verified bit-exact by tests) */
                unsigned long sr = 0, sg = 0, sb = 0;
                for (int y = py0; y < py1; y++) {
                    const unsigned char *rp = rgba + (size_t)y * w * 4;
                    for (int x = px0; x < px1; x++) {
                        sr += rp[4 * x];
                        sg += rp[4 * x + 1];
                        sb += rp[4 * x + 2];
                        if (cell_rng) {
                            int lv = (2126 * rp[4 * x] +
                                      7152 * rp[4 * x + 1] +
                                      722 * rp[4 * x + 2]) / 10000;
                            if (lv < lmin) lmin = lv;
                            if (lv > lmax) lmax = lv;
                        }
                    }
                }
                unsigned long cnt =
                    (unsigned long)(px1 - px0) * (unsigned long)(py1 - py0);
                ar = (int)((sr + cnt / 2) / cnt);
                ag = (int)((sg + cnt / 2) / cnt);
                ab = (int)((sb + cnt / 2) / cnt);
            }
            if (cell_rng)
                cell_rng[ci] = lmax - lmin;
            cell_r[ci] = ar;
            cell_g[ci] = ag;
            cell_b[ci] = ab;
            if (opt.perceptual) {
                /* CIE L* (perceptually uniform lightness) of the cell
                 * color, scaled 0..255 for ramp indexing. rgb_to_lab
                 * decodes the gamma-encoded averages to linear light
                 * (srgb_lin) first, so dark midtones and shadows get
                 * even glyph separation instead of bunching up. Glyph/
                 * luma channel only: cell_r/g/b and every truecolor
                 * emission are untouched; default (0) keeps Rec.709. */
                double lab[3];
                rgb_to_lab(ar, ag, ab, lab);
                int lv = (int)(lab[0] * 255.0 / 100.0 + 0.5);
                cell_l[ci] = lv < 0 ? 0 : (lv > 255 ? 255 : lv);
            } else {
                cell_l[ci] = (2126 * ar + 7152 * ag + 722 * ab) / 10000;
            }
        }
    }

    /* ---- optional unsharp mask on the glyph luma grid (--sharpen).
     * 3x3 blur of the cell-luma grid (borders clamp, matching the
     * pixel-space edge blur), then luma + amount*(luma - blur).
     * Strictly the glyph channel: cell_r/g/b and every emitted color
     * are untouched, and amount == 0 leaves this NULL so the default
     * integer glyph path stays bit-identical. Ignored in halfblock and
     * braille mode (fixed glyph, no luma ramp). ---- */
    if (opt.sharpen > 0.0 && opt.mode != MODE_HALF &&
        opt.mode != MODE_BRAILLE) {
        sh = malloc(ncell * sizeof(double));
        if (!sh) {
            fprintf(stderr, "asciiify: out of memory\n");
            rc = 1;
            goto cleanup;
        }
        for (int y = 0; y < rows; y++)
            for (int x = 0; x < cols; x++) {
                size_t i = (size_t)y * cols + x;
                double sum = 0.0;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int yy = y + dy, xx = x + dx;
                        if (yy < 0) yy = 0;
                        if (yy >= rows) yy = rows - 1;
                        if (xx < 0) xx = 0;
                        if (xx >= cols) xx = cols - 1;
                        sum += cell_l[(size_t)yy * cols + xx];
                    }
                double cl = (double)cell_l[i];
                sh[i] = cl + opt.sharpen * (cl - sum / 9.0);
            }
    }

    /* ---- optional dithering on the cell luma grid: Floyd-Steinberg
     * error diffusion or Bayer ordered thresholding. Only the glyph
     * channel is dithered; emitted colors stay the exact cell averages,
     * so the fidelity guarantee is untouched. Ignored in halfblock and
     * braille mode (braille thresholds sub-cells itself, no ramp
     * quantization to dither). --dither-intensity scales the diffusion /
     * offsets (100 = full, 0 = plain quantization); --grain adds a
     * deterministic noise field to the raw cell luma first. ---- */
    /* deterministic grain field; consumed in row-major order by whichever
     * glyph path runs (dither pre-pass here, or the render loop below) */
    uint32_t gstate = 0x5A17E93Du;
    if (opt.dither && opt.mode != MODE_HALF && opt.mode != MODE_BRAILLE) {
        dl = malloc(ncell * sizeof(double));
        if (!dl) {
            fprintf(stderr, "asciiify: out of memory\n");
            rc = 1;
            goto cleanup;
        }
        for (size_t i = 0; i < ncell; i++) {
            /* Invert before gamma so the dithered path maps glyphs with
             * the same curve as the non-dithered path (which inverts the
             * luma first, then applies gamma). Gamma on the raw luma plus
             * a post-quantization index flip produced a different midtone
             * mapping whenever --invert and --gamma met --dither. The
             * shared helper also clamps into 0..255: sharpen overshoot
             * outside that range would otherwise reach pow() as a
             * negative base (NaN) and the int casts below as UB.
             * --grain perturbs the raw luma before this mapping, same
             * as the sharpened and plain glyph paths in the render
             * loop, so all paths see one consistent grain field. */
            double src = sh ? sh[i] : (double)cell_l[i];
            if (opt.grain > 0)
                src += grain_noise(&gstate, opt.grain);
            dl[i] = glyph_luma(src, opt.invert, opt.gamma);
        }
        if (opt.dither >= 2) {
            /* Ordered dithering (Bayer or blue-noise 8x8 matrix): shift
             * each cell's luma by a position-dependent threshold of
             * +/- half a ramp step, so cells near a glyph boundary flip
             * in a fine texture instead of banding. No error feedback. */
            const unsigned char (*tm)[8] = (opt.dither == 3) ? BLUE8 : BAYER8;
            double spread = 255.0 / (ramp_len - 1) *
                            (opt.dither_intensity / 100.0);
            for (int y = 0; y < rows; y++)
                for (int x = 0; x < cols; x++) {
                    size_t i = (size_t)y * cols + x;
                    dl[i] += ((tm[y & 7][x & 7] + 0.5) / 64.0 - 0.5) *
                             spread;
                }
        } else {
            /* Floyd-Steinberg error diffusion; --dither-intensity scales
             * how much of each cell's error reaches its neighbors (1.0 =
             * full diffusion; multiplying by 1.0 is bit-exact, so the
             * default output is unchanged). */
            const double di = opt.dither_intensity / 100.0;
            for (int y = 0; y < rows; y++) {
                for (int x = 0; x < cols; x++) {
                    size_t i = (size_t)y * cols + x;
                    double v = dl[i];
                    int idx = (int)(v * (ramp_len - 1) / 255.0 + 0.5);
                    if (idx > ramp_len - 1)
                        idx = ramp_len - 1;
                    double q = idx * 255.0 / (ramp_len - 1);
                    double err = v - q;
                    dl[i] = q;
                    if (x + 1 < cols)
                        dl[i + 1] += err * 7.0 / 16.0 * di;
                    if (y + 1 < rows) {
                        if (x > 0)
                            dl[i + cols - 1] += err * 3.0 / 16.0 * di;
                        dl[i + cols] += err * 5.0 / 16.0 * di;
                        if (x + 1 < cols)
                            dl[i + cols + 1] += err * 1.0 / 16.0 * di;
                    }
                }
            }
        }
    }

    /* ---- luma + blur buffers (only needed for edge detection; cell
     * luminance is derived from the averaged color above). halfblock
     * mode never runs the edge pass: its two-color U+2580 is the
     * feature and the edge glyph would overwrite it. braille mode
     * never runs it either: its U+2800 glyph comes from thresholded
     * sub-cells, not the ramp. ---- */
    int edges_wanted = opt.edge_thresh > 0 && opt.mode != MODE_HALF &&
                       opt.mode != MODE_BRAILLE;
    blur = edges_wanted ? malloc(2 * npix) : NULL;
    if (edges_wanted && !blur) {
        fprintf(stderr, "asciiify: out of memory\n");
        rc = 1;
        goto cleanup;
    }
    if (blur) {
        luma = blur + npix;
        for (size_t i = 0; i < npix; i++)
            luma[i] = (unsigned char)((2126u * rgba[4 * i] +
                                       7152u * rgba[4 * i + 1] +
                                       722u * rgba[4 * i + 2]) / 10000u);
        blur3x3(luma, blur, w, h);
    }

    /* Scharr magnitude normalization: max |grad| = 16*255*sqrt(2) ~= 5770.0,
     * mapped onto the user-facing 0..255 edge scale. */
    const double NORM = 255.0 / (16.0 * 255.0 * sqrt(2.0));
    /* 4-way orientation sector boundary: tan(67.5 deg) = 1 + sqrt(2),
     * giving four equal 45-degree wedges (V / H / two diagonals). */
    const double DIAG_RATIO = 1.0 + sqrt(2.0);
    int edge_on = edges_wanted;

    /* ---- render ---- */
    /* Per-cell worst case: BGFILL emits bg SGR (19 B) + ink fg SGR (19 B) +
     * a 4-byte UTF-8 glyph = 42 B (clen <= 4 is structural — utf8_valid()
     * rejects longer leads). The old 48/cell + 64 was provably safe; 64+128
     * adds slack for future emission changes. */
    size_t rowcap = (size_t)cols * 64 + 128;
    rowbuf = malloc(rowcap);
    if (!rowbuf) {
        fprintf(stderr, "asciiify: out of memory\n");
        rc = 1;
        goto cleanup;
    }

    /* SGR state, tracked across the whole output so a color code is only
     * emitted when it actually changes. */
    int sgr_used = 0;
    int p_fr = -1, p_fg = -1, p_fb = -1; /* prev fg truecolor */
    int p_q = -1;                        /* prev fg xterm256  */
    int p_br = -1, p_bg = -1, p_bb = -1; /* prev bg truecolor */
    int p_bq = -1;                       /* prev bg xterm256  */
    int p_ink = -1;                      /* prev bgfill ink   */

    for (int cy = 0; cy < rows; cy++) {
        int n = 0;
        for (int cx = 0; cx < cols; cx++) {
            int px0, py0, px1, py1;
            cell_bounds(cx, cy, cols, rows, w, h, &px0, &py0, &px1, &py1);

            size_t ci = (size_t)cy * cols + cx;
            int ar = cell_r[ci], ag = cell_g[ci], ab = cell_b[ci];
            int al = cell_l[ci];

            /* edge pass: Scharr over the cell footprint, agreement-gated */
            int use_edge = 0, eorient = 0, eidx = 0;
            if (edge_on) {
                int best2 = 0, bgx = 0, bgy = 0, above = 0;
                /* --preset small: Weber-scaled per-cell threshold (see
                 * weber_factor) plus a strong-edge bypass: a cell whose
                 * best gradient reaches 2.2x its own threshold carries
                 * real structure even when too few pixels agree for the
                 * p90 gate (thin high-contrast lines at small output).
                 * With the preset off, cell_rng is NULL, so tcell ==
                 * edge_thresh and t2 == thresh2: unchanged default. */
                double tcell = (double)opt.edge_thresh;
                double strong2 = -1.0;
                if (cell_rng) {
                    tcell *= weber_factor(cell_rng[ci]);
                    double tsn = 2.2 * tcell / NORM;
                    strong2 = tsn * tsn;
                }
                double t2n = tcell / NORM;
                double t2 = t2n * t2n;
                /* p90-equivalent agreement gate, no sort: the nearest-rank
                 * 90th percentile of this cell's m2 values reaches t2
                 * iff at least N - ceil(0.9 N) + 1 pixels do, so counting
                 * pixels above threshold IS the percentile test. Isolated
                 * hot pixels (1-2 px in a normal cell) can't reach it.
                 * Floored at 4 px: a thin genuine edge crossing a large
                 * cell covers far under 10% of it, and a strict p90 would
                 * suppress every photo edge at the default threshold.
                 * Orientation/strength still come from the strongest pixel,
                 * so genuine edges render exactly as under max-pooling. */
                long npix = (long)(px1 - px0) * (long)(py1 - py0);
                long kmin = npix - (9 * npix + 9) / 10 + 1;
                if (kmin > 4) kmin = 4;
                for (int y = py0; y < py1; y++)
                    for (int x = px0; x < px1; x++) {
                        int gx = sobel_gx(blur, w, h, x, y);
                        int gy = sobel_gy(blur, w, h, x, y);
                        int m2 = gx * gx + gy * gy;
                        if ((double)m2 >= t2)
                            above++;
                        if (m2 > best2) {
                            best2 = m2;
                            bgx = gx;
                            bgy = gy;
                        }
                    }
                if ((above >= kmin && (double)best2 >= t2) ||
                    (strong2 >= 0.0 && (double)best2 >= strong2)) {
                    use_edge = 1;
                    /* 4-way orientation (eorient): the edge runs
                     * perpendicular to the gradient. Axis-dominant
                     * gradients (|g| ratio >= tan 67.5 deg) select the
                     * vertical/horizontal eighth ramps; the rest are
                     * diagonals, split by gradient sign: same signs ->
                     * slash (U+2571), opposite -> backslash (U+2572),
                     * in y-down image coordinates. */
                    double ax = fabs((double)bgx), ay = fabs((double)bgy);
                    if (ax >= DIAG_RATIO * ay)
                        eorient = 0; /* vertical   */
                    else if (ay >= DIAG_RATIO * ax)
                        eorient = 1; /* horizontal */
                    else if ((bgx < 0) == (bgy < 0))
                        eorient = 2; /* slash      */
                    else
                        eorient = 3; /* backslash  */
                    double mag = sqrt((double)best2) * NORM; /* 0..255 */
                    double span = 255.0 - tcell;
                    if (span < 1.0)
                        span = 1.0;
                    eidx = (int)((mag - tcell) * 8.0 / span);
                    if (eidx > 7)
                        eidx = 7;
                    if (eidx < 0)
                        eidx = 0;
                }
            }

            /* halfblock mode: sample the cell's top and bottom halves
             * separately for the two-color U+2580. The top half gets the
             * extra row on odd cell heights; a one-row cell leaves the
             * bottom half empty, so the top color is reused. Rounding
             * matches the box-average path ((sum + cnt/2) / cnt). */
            int hr = 0, hg = 0, hb = 0, jr = 0, jg = 0, jb = 0;
            int half_mode = (opt.mode == MODE_HALF);
            int br_mode = (opt.mode == MODE_BRAILLE);
            if (half_mode) {
                int nrow = py1 - py0;
                int th = (nrow + 1) / 2;
                int cw = px1 - px0;
                unsigned long sr = 0, sg = 0, sb = 0;
                unsigned long hc;
                for (int y = py0; y < py0 + th; y++) {
                    const unsigned char *rp = rgba + (size_t)y * w * 4;
                    for (int x = px0; x < px1; x++) {
                        sr += rp[4 * x];
                        sg += rp[4 * x + 1];
                        sb += rp[4 * x + 2];
                    }
                }
                hc = (unsigned long)th * (unsigned long)cw;
                hr = (int)((sr + hc / 2) / hc);
                hg = (int)((sg + hc / 2) / hc);
                hb = (int)((sb + hc / 2) / hc);
                jr = hr;
                jg = hg;
                jb = hb;
                if (py0 + th < py1) {
                    sr = sg = sb = 0;
                    for (int y = py0 + th; y < py1; y++) {
                        const unsigned char *rp = rgba + (size_t)y * w * 4;
                        for (int x = px0; x < px1; x++) {
                            sr += rp[4 * x];
                            sg += rp[4 * x + 1];
                            sb += rp[4 * x + 2];
                        }
                    }
                    hc = (unsigned long)(py1 - py0 - th) * (unsigned long)cw;
                    jr = (int)((sr + hc / 2) / hc);
                    jg = (int)((sg + hc / 2) / hc);
                    jb = (int)((sb + hc / 2) / hc);
                }
            }

            /* glyph choice */
            const char *cp;
            int clen;
            char bglyph[3]; /* braille: U+2800 + dot bits (3-byte UTF-8) */
            if (half_mode) {
                cp = "\xe2\x96\x80"; /* U+2580 UPPER HALF BLOCK */
                clen = 3;
            } else if (br_mode) {
                /* U+2800 + 2x4 thresholded sub-cell dot bits; bright
                 * sub-cells become dots (light fg on dark terminal). */
                unsigned bits = braille_bits(rgba, w, px0, py0, px1, py1,
                                             opt.invert, opt.gamma);
                bglyph[0] = (char)0xE2;
                bglyph[1] = (char)(0xA0 + (bits >> 6));
                bglyph[2] = (char)(0x80 + (bits & 0x3F));
                cp = bglyph;
                clen = 3;
            } else if (use_edge) {
                if (eorient < 2)
                    cp = utf8_nth(eorient == 0 ? EDGE_V : EDGE_H,
                                  eidx, &clen);
                else {
                    cp = (eorient == 2) ? EDGE_SLASH : EDGE_BACK;
                    clen = 3; /* U+2571 / U+2572: fixed 3-byte stroke */
                }
            } else if (dl) {
                /* dithered: dl holds the (inverted, gamma-adjusted)
                 * dithered luma; re-derive the glyph index with rounding
                 * (fs levels round-trip exactly; Bayer offsets shift
                 * cells across ramp boundaries). dl values are finite —
                 * glyph_luma clamped them at init and dither offsets and
                 * FS errors stay in double range — so the cast is
                 * defined. */
                cp = utf8_nth(ramp, glyph_idx(dl[ci], ramp_len), &clen);
            } else if (sh) {
                /* --sharpen: unsharp-masked glyph luma (double
                 * precision), then invert/clamp/gamma via the shared
                 * helper — same mapping as the dithered path. Glyph
                 * channel only; emitted colors remain the exact cell
                 * averages. --grain perturbs the raw luma first, same
                 * field as the dithered path. */
                double src = sh[ci];
                if (opt.grain > 0)
                    src += grain_noise(&gstate, opt.grain);
                cp = utf8_nth(ramp,
                              glyph_idx(glyph_luma(src, opt.invert,
                                                   opt.gamma),
                                        ramp_len),
                              &clen);
            } else {
                int raw = al;
                if (opt.grain > 0) {
                    raw += grain_noise(&gstate, opt.grain);
                    if (raw < 0)
                        raw = 0;
                    if (raw > 255)
                        raw = 255;
                }
                int lc = opt.invert ? 255 - raw : raw;
                int idx;
                if (opt.gamma == 1.0) {
                    idx = lc * (ramp_len - 1) / 255; /* exact, as before */
                } else {
                    double t = pow(lc / 255.0, 1.0 / opt.gamma);
                    idx = (int)(t * (ramp_len - 1) + 0.5);
                    if (idx < 0)
                        idx = 0;
                    if (idx > ramp_len - 1)
                        idx = ramp_len - 1;
                }
                cp = utf8_nth(ramp, idx, &clen);
            }

            /* color emission, diff-tracked */
            switch (eff_mode) {
            case MODE_LUMA: {
                /* Rec.709 gray of the cell color — deliberately NOT
                 * cell_l: --perceptual retargets glyph selection (CIE
                 * L*) only and must not leak into the emitted SGR. Solid
                 * red emits gray 54 with or without --perceptual. */
                int gl = (2126 * ar + 7152 * ag + 722 * ab) / 10000;
                if (depth == DEPTH_256) {
                    /* --color auto on an xterm-256 terminal: nearest
                     * palette gray instead of truecolor */
                    int q = xterm256_quantize(gl, gl, gl);
                    if (q != p_q) {
                        n += ap_str(rowbuf + n, "\x1b[38;5;");
                        n += ap_u(rowbuf + n, (unsigned)q);
                        rowbuf[n++] = 'm';
                        p_q = q;
                        sgr_used = 1;
                    }
                } else if (gl != p_fr) {
                    n += ap_str(rowbuf + n, "\x1b[38;2;");
                    n += ap_u(rowbuf + n, (unsigned)gl);
                    rowbuf[n++] = ';';
                    n += ap_u(rowbuf + n, (unsigned)gl);
                    rowbuf[n++] = ';';
                    n += ap_u(rowbuf + n, (unsigned)gl);
                    rowbuf[n++] = 'm';
                    p_fr = gl;
                    sgr_used = 1;
                }
                break;
            }
            case MODE_256: {
                int q = xterm256_quantize(ar, ag, ab);
                if (q != p_q) {
                    n += ap_str(rowbuf + n, "\x1b[38;5;");
                    n += ap_u(rowbuf + n, (unsigned)q);
                    rowbuf[n++] = 'm';
                    p_q = q;
                    sgr_used = 1;
                }
                break;
            }
            case MODE_BGFILL: {
                int ink = bgfill_ink(ar, ag, ab);
                if (depth == DEPTH_256) {
                    /* --color auto on an xterm-256 terminal */
                    int qb = xterm256_quantize(ar, ag, ab);
                    int qi = xterm256_quantize(ink, ink, ink);
                    if (qb != p_bq) {
                        n += ap_str(rowbuf + n, "\x1b[48;5;");
                        n += ap_u(rowbuf + n, (unsigned)qb);
                        rowbuf[n++] = 'm';
                        p_bq = qb;
                        sgr_used = 1;
                    }
                    if (qi != p_q) {
                        n += ap_str(rowbuf + n, "\x1b[38;5;");
                        n += ap_u(rowbuf + n, (unsigned)qi);
                        rowbuf[n++] = 'm';
                        p_q = qi;
                        sgr_used = 1;
                    }
                } else {
                    if (ar != p_br || ag != p_bg || ab != p_bb) {
                        n += ap_str(rowbuf + n, "\x1b[48;2;");
                        n += ap_u(rowbuf + n, (unsigned)ar);
                        rowbuf[n++] = ';';
                        n += ap_u(rowbuf + n, (unsigned)ag);
                        rowbuf[n++] = ';';
                        n += ap_u(rowbuf + n, (unsigned)ab);
                        rowbuf[n++] = 'm';
                        p_br = ar;
                        p_bg = ag;
                        p_bb = ab;
                        sgr_used = 1;
                    }
                    if (ink != p_ink) {
                        n += ap_str(rowbuf + n, "\x1b[38;2;");
                        n += ap_u(rowbuf + n, (unsigned)ink);
                        rowbuf[n++] = ';';
                        n += ap_u(rowbuf + n, (unsigned)ink);
                        rowbuf[n++] = ';';
                        n += ap_u(rowbuf + n, (unsigned)ink);
                        rowbuf[n++] = 'm';
                        p_ink = ink;
                        sgr_used = 1;
                    }
                }
                break;
            }
            case MODE_PLAIN:
                break; /* glyphs only: no SGR emitted at all */
            case MODE_HALF:
                /* two-color halfblock: fg = top-half average, bg =
                 * bottom-half average. eff_mode == MODE_HALF only when
                 * depth != NONE (DEPTH_NONE collapses to MODE_PLAIN),
                 * so the truecolor branch is the normal case; the 256
                 * branch serves --color auto on xterm-256. */
                if (depth == DEPTH_256) {
                    int qf = xterm256_quantize(hr, hg, hb);
                    int qb = xterm256_quantize(jr, jg, jb);
                    if (qf != p_q) {
                        n += ap_str(rowbuf + n, "\x1b[38;5;");
                        n += ap_u(rowbuf + n, (unsigned)qf);
                        rowbuf[n++] = 'm';
                        p_q = qf;
                        sgr_used = 1;
                    }
                    if (qb != p_bq) {
                        n += ap_str(rowbuf + n, "\x1b[48;5;");
                        n += ap_u(rowbuf + n, (unsigned)qb);
                        rowbuf[n++] = 'm';
                        p_bq = qb;
                        sgr_used = 1;
                    }
                } else {
                    if (hr != p_fr || hg != p_fg || hb != p_fb) {
                        n += ap_str(rowbuf + n, "\x1b[38;2;");
                        n += ap_u(rowbuf + n, (unsigned)hr);
                        rowbuf[n++] = ';';
                        n += ap_u(rowbuf + n, (unsigned)hg);
                        rowbuf[n++] = ';';
                        n += ap_u(rowbuf + n, (unsigned)hb);
                        rowbuf[n++] = 'm';
                        p_fr = hr;
                        p_fg = hg;
                        p_fb = hb;
                        sgr_used = 1;
                    }
                    if (jr != p_br || jg != p_bg || jb != p_bb) {
                        n += ap_str(rowbuf + n, "\x1b[48;2;");
                        n += ap_u(rowbuf + n, (unsigned)jr);
                        rowbuf[n++] = ';';
                        n += ap_u(rowbuf + n, (unsigned)jg);
                        rowbuf[n++] = ';';
                        n += ap_u(rowbuf + n, (unsigned)jb);
                        rowbuf[n++] = 'm';
                        p_br = jr;
                        p_bg = jg;
                        p_bb = jb;
                        sgr_used = 1;
                    }
                }
                break;
            case MODE_BRAILLE:
                /* braille dots are foreground glyphs (light on dark):
                 * the cell's average RGB becomes the fg, same SGR as
                 * truecolor. */
            case MODE_TRUECOLOR:
            default:
                if (depth == DEPTH_256) {
                    /* --color auto on an xterm-256 terminal */
                    int q = xterm256_quantize(ar, ag, ab);
                    if (q != p_q) {
                        n += ap_str(rowbuf + n, "\x1b[38;5;");
                        n += ap_u(rowbuf + n, (unsigned)q);
                        rowbuf[n++] = 'm';
                        p_q = q;
                        sgr_used = 1;
                    }
                } else if (ar != p_fr || ag != p_fg || ab != p_fb) {
                    n += ap_str(rowbuf + n, "\x1b[38;2;");
                    n += ap_u(rowbuf + n, (unsigned)ar);
                    rowbuf[n++] = ';';
                    n += ap_u(rowbuf + n, (unsigned)ag);
                    rowbuf[n++] = ';';
                    n += ap_u(rowbuf + n, (unsigned)ab);
                    rowbuf[n++] = 'm';
                    p_fr = ar;
                    p_fg = ag;
                    p_fb = ab;
                    sgr_used = 1;
                }
                break;
            }

            memcpy(rowbuf + n, cp, (size_t)clen);
            n += clen;
        }

        /* reset SGR state at the very end of the last row (no stray line) */
        if (sgr_used && cy == rows - 1) {
            rowbuf[n++] = '\x1b';
            rowbuf[n++] = '[';
            rowbuf[n++] = '0';
            rowbuf[n++] = 'm';
        }
        rowbuf[n++] = '\n';
        if (fwrite(rowbuf, 1, (size_t)n, stdout) != (size_t)n) {
            fprintf(stderr, "asciiify: cannot write to stdout: %s\n",
                    strerror(errno));
            rc = 1;
            goto cleanup;
        }
    }
    /* Small renders can stay entirely in the stdio buffer, so a failed
     * destination (e.g. /dev/full) may only surface here, at the final
     * flush — check it rather than exiting 0 on a lost output. */
    if (fflush(stdout) != 0) {
        fprintf(stderr, "asciiify: cannot flush stdout: %s\n",
                strerror(errno));
        rc = 1;
        goto cleanup;
    }

cleanup:
    free(membuf);
    stbi_image_free(rgba);
    free(cell_r);
    free(cell_g);
    free(cell_b);
    free(cell_l);
    free(cell_rng);
    free(hist);
    free(dl);
    free(sh);
    free(blur); /* luma aliases into this allocation when edges are on */
    free(rowbuf);
    free(png_pass); /* kitty/iterm: input PNG taken from membuf */
    return rc;
}