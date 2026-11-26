/**
 * @file comic.c
 * @brief CBZ pages (see comic.h).
 */
#define _POSIX_C_SOURCE 200809L
#include "comic.h"
#include "zip.h"

#include <SDL.h>
#include <SDL_image.h>
#include <ctype.h>
#include <dlfcn.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifdef HAVE_TURBOJPEG
#include <turbojpeg.h>
#endif

#define MAX_STORED_PX (1600u * 1024) /**< A stored page never exceeds this many pixels (3.2 MB at 16 bits). */
#define FIT_BOX FIT_COUNT            /**< Internal fit: inside sw x sh, never larger than the picture. */

struct Comic {
    Zip *zip;
    int *entry;  /**< Zip entry of each page, in reading order. */
    int  count;
};

/* ------------------------------------------------------------------ */
/* index                                                                */
/* ------------------------------------------------------------------ */

/** @brief Is this archive entry a page image (not a folder, hidden file or macOS resource fork)? */
static int is_image(const char *name) {
    if (!name || !*name || name[strlen(name) - 1] == '/' || strstr(name, "__MACOSX")) return 0;
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    if (base[0] == '.') return 0;
    const char *dot = strrchr(base, '.');
    if (!dot) return 0;
    static const char *const ext[] = { ".jpg", ".jpeg", ".png", ".webp", ".gif", ".bmp" };
    for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++)
        if (!strcasecmp(dot, ext[i])) return 1;
    return 0;
}

/**
 * @brief Natural, case-insensitive order: runs of digits compare as numbers
 *        ("page2" < "page10"), the rest letter by letter.
 */
static int natural_cmp(const char *a, const char *b) {
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0') a++;
            while (*b == '0') b++;
            size_t la = 0, lb = 0;
            while (isdigit((unsigned char)a[la])) la++;
            while (isdigit((unsigned char)b[lb])) lb++;
            if (la != lb) return la < lb ? -1 : 1;
            int c = strncmp(a, b, la);
            if (c) return c;
            a += la;
            b += lb;
            continue;
        }
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb) return ca < cb ? -1 : 1;
        a++;
        b++;
    }
    return *a ? 1 : *b ? -1 : 0;
}

static const Zip *sort_zip; /**< qsort context (the index is built on one thread). */

/** @brief qsort comparator of zip entries by natural name order. */
static int entry_cmp(const void *x, const void *y) {
    return natural_cmp(zip_name(sort_zip, *(const int *)x), zip_name(sort_zip, *(const int *)y));
}

Comic *comic_open(const char *path) {
    Comic *c = calloc(1, sizeof(Comic));
    if (!c) return NULL;
    c->zip = zip_open(path);
    int n = c->zip ? zip_count(c->zip) : 0;
    c->entry = calloc((size_t)(n ? n : 1), sizeof(int));
    if (!c->zip || !c->entry) { comic_close(c); return NULL; }
    for (int i = 0; i < n; i++)
        if (is_image(zip_name(c->zip, i))) c->entry[c->count++] = i;
    if (!c->count) { comic_close(c); return NULL; }
    sort_zip = c->zip;
    qsort(c->entry, (size_t)c->count, sizeof(int), entry_cmp);
    return c;
}

void comic_close(Comic *c) {
    if (!c) return;
    zip_close(c->zip);
    free(c->entry);
    free(c);
}

int comic_pages(const Comic *c) { return c->count; }

/* ------------------------------------------------------------------ */
/* decoding                                                             */
/* ------------------------------------------------------------------ */

/**
 * @brief Sizes for a fit mode: on screen (dw, dh) and stored (bw, bh). The CPU
 *        only ever scales down; anything larger is left to the GPU.
 */
static void target_size(int w, int h, ComicFit fit, int sw, int sh, ComicPage *p) {
    double s = fit == FIT_BOX    ? fmin(1.0, fmin((double)sw / w, (double)sh / h))
             : fit == FIT_SCREEN ? fmin((double)sw / w, (double)sh / h)
             : fit == FIT_WIDTH  ? (double)sw / w
                                 : 1.5 * sw / w;
    p->dw = (int)(w * s + 0.5);
    p->dh = (int)(h * s + 0.5);
    if (p->dw < 1) p->dw = 1;
    if (p->dh < 1) p->dh = 1;
    p->bw = p->dw < w ? p->dw : w;
    p->bh = p->dh < h ? p->dh : h;
    double px = (double)p->bw * p->bh;
    if (px > MAX_STORED_PX) { /* very long strips: the GPU stretches the rest */
        double f = sqrt(MAX_STORED_PX / px);
        p->bw = (int)(p->bw * f);
        p->bh = (int)(p->bh * f);
        if (p->bw < 1) p->bw = 1;
        if (p->bh < 1) p->bh = 1;
    }
}

/**
 * @brief Box-filter an RGB image down to bw x bh and convert it to RGB565 with
 *        a 4x4 ordered dither (no banding on gradients).
 * @param bpp        Bytes per source pixel (3 or 4).
 * @param ro,go,bo   Byte offsets of red, green and blue in a pixel.
 * @param into       Write the result here (may be src itself: output row y only
 *                   overwrites source bytes already read, as 2 < bpp bytes per pixel,
 *                   bw <= sw and bh <= sh), or NULL to allocate it.
 * @return The pixels, or NULL.
 */
static uint16_t *downscale(const uint8_t *src, int sw, int sh, int pitch, int bpp, int ro, int go, int bo, int bw,
                           int bh, uint16_t *into) {
    static const uint8_t bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    uint16_t *out = into ? into : malloc((size_t)bw * bh * 2);
    uint16_t *col = malloc((size_t)sw * sizeof(uint16_t));
    uint32_t *cnt = calloc((size_t)bw, sizeof(uint32_t));
    uint32_t *sum = malloc((size_t)bw * 3 * sizeof(uint32_t));
    if (!out || !col || !cnt || !sum) { if (!into) free(out); out = NULL; goto done; }
    for (int x = 0; x < sw; x++) {
        col[x] = (uint16_t)((int64_t)x * bw / sw);
        cnt[col[x]]++;
    }
    for (int dy = 0; dy < bh; dy++) {
        int sy0 = (int)((int64_t)dy * sh / bh), sy1 = (int)((int64_t)(dy + 1) * sh / bh);
        if (sy1 <= sy0) sy1 = sy0 + 1;
        memset(sum, 0, (size_t)bw * 3 * sizeof(uint32_t));
        for (int sy = sy0; sy < sy1; sy++) {
            const uint8_t *row = src + (size_t)sy * pitch;
            for (int x = 0; x < sw; x++, row += bpp) {
                uint32_t *s = sum + col[x] * 3;
                s[0] += row[ro];
                s[1] += row[go];
                s[2] += row[bo];
            }
        }
        uint16_t *o = out + (size_t)dy * bw;
        for (int dx = 0; dx < bw; dx++) {
            uint32_t n = cnt[dx] * (uint32_t)(sy1 - sy0);
            if (!n) n = 1;
            int d = bayer[dy & 3][dx & 3];
            int r = (int)(sum[dx * 3] / n) + d / 2, g = (int)(sum[dx * 3 + 1] / n) + d / 4,
                b = (int)(sum[dx * 3 + 2] / n) + d / 2;
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            o[dx] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
        }
    }
done:
    free(col);
    free(cnt);
    free(sum);
    return out;
}

#ifdef HAVE_TURBOJPEG
/**
 * @brief JPEG through turbojpeg, decoded straight at the smallest 1/8-step size
 *        that is still at least the stored size.
 * @return 1 on success; 0 to fall back to SDL2_image.
 */
static int load_jpeg(uint8_t *data, size_t len, ComicFit fit, int sw, int sh, ComicPage *out) {
    tjhandle tj = tjInitDecompress();
    if (!tj) return 0;
    int w, h, ss, cs, ok = 0;
    if (tjDecompressHeader3(tj, data, (unsigned long)len, &w, &h, &ss, &cs) == 0 && w > 0 && h > 0) {
        target_size(w, h, fit, sw, sh, out);
        int nf, best = -1, bw_best = 0;
        tjscalingfactor *f = tjGetScalingFactors(&nf);
        for (int i = 0; f && i < nf; i++) {
            int fw = TJSCALED(w, f[i]), fh = TJSCALED(h, f[i]);
            if (fw >= out->bw && fh >= out->bh && (best < 0 || fw < bw_best)) { best = i; bw_best = fw; }
        }
        int dw = best >= 0 ? TJSCALED(w, f[best]) : w, dh = best >= 0 ? TJSCALED(h, f[best]) : h;
        uint8_t *rgb = malloc((size_t)dw * dh * 3);
        if (rgb && tjDecompress2(tj, data, (unsigned long)len, rgb, dw, dw * 3, dh, TJPF_RGB, TJFLAG_FASTDCT) == 0 &&
            downscale(rgb, dw, dh, dw * 3, 3, 0, 1, 2, out->bw, out->bh, (uint16_t *)rgb)) {
            /* converted in place: give the rest of the RGB buffer back */
            uint16_t *px = realloc(rgb, (size_t)out->bw * out->bh * 2);
            out->px = px ? px : (uint16_t *)rgb;
            rgb = NULL;
            ok = 1;
        }
        free(rgb);
    }
    tjDestroy(tj);
    return ok;
}
#endif

/**
 * @brief WebP through the system libwebp, loaded at run time: the device's
 *        SDL2_image is built without WebP but libwebp.so.7 is installed.
 * @return 1 on success.
 */
static int load_webp(const uint8_t *data, size_t len, ComicFit fit, int sw, int sh, ComicPage *out) {
    static void *lib;
    static uint8_t *(*decode)(const uint8_t *, size_t, int *, int *);
    static void (*webp_free)(void *);
    if (len < 12 || memcmp(data, "RIFF", 4) || memcmp(data + 8, "WEBP", 4)) return 0;
    if (!lib) {
        lib = dlopen("libwebp.so.7", RTLD_NOW);
        if (!lib) lib = dlopen("libwebp.so", RTLD_NOW);
        if (!lib) return 0;
        *(void **)&decode = dlsym(lib, "WebPDecodeRGB");
        *(void **)&webp_free = dlsym(lib, "WebPFree"); /* libwebp >= 1.1; older ones use free() */
    }
    if (!decode) return 0;
    int w = 0, h = 0;
    uint8_t *rgb = decode(data, len, &w, &h);
    if (!rgb) return 0;
    target_size(w, h, fit, sw, sh, out);
    out->px = downscale(rgb, w, h, w * 3, 3, 0, 1, 2, out->bw, out->bh, NULL);
    if (webp_free) webp_free(rgb);
    else free(rgb);
    return out->px != NULL;
}

/**
 * @brief Any format SDL2_image reads.
 * @return 1 on success.
 */
static int load_sdl(uint8_t *data, size_t len, ComicFit fit, int sw, int sh, ComicPage *out) {
    SDL_Surface *s = IMG_Load_RW(SDL_RWFromConstMem(data, (int)len), 1);
    if (!s) {
        SDL_Log("comic: %s", IMG_GetError());
        return 0;
    }
    int bpp = s->format->BytesPerPixel;
    if (s->format->palette || (bpp != 3 && bpp != 4)) { /* palettes, 16-bit: to plain RGB first */
        SDL_Surface *c = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_RGB24, 0);
        SDL_FreeSurface(s);
        if (!(s = c)) return 0;
        bpp = 3;
    }
    target_size(s->w, s->h, fit, sw, sh, out);
    if (SDL_MUSTLOCK(s)) SDL_LockSurface(s);
    const SDL_PixelFormat *f = s->format;
#if SDL_BYTEORDER == SDL_LIL_ENDIAN
    int ro = f->Rshift / 8, go = f->Gshift / 8, bo = f->Bshift / 8;
#else
    int ro = bpp - 1 - f->Rshift / 8, go = bpp - 1 - f->Gshift / 8, bo = bpp - 1 - f->Bshift / 8;
#endif
    out->px = downscale(s->pixels, s->w, s->h, s->pitch, bpp, ro, go, bo, out->bw, out->bh, NULL);
    if (SDL_MUSTLOCK(s)) SDL_UnlockSurface(s);
    SDL_FreeSurface(s);
    return out->px != NULL;
}

/** @brief Decode picture bytes for a fit (the format picks the decoder). @return 1 on success. */
static int decode(uint8_t *data, size_t len, int fit, int screen_w, int screen_h, ComicPage *out) {
    int ok = 0;
#ifdef HAVE_TURBOJPEG
    if (len > 3 && data[0] == 0xFF && data[1] == 0xD8) ok = load_jpeg(data, len, fit, screen_w, screen_h, out);
#endif
    if (!ok) ok = load_webp(data, len, fit, screen_w, screen_h, out); /* returns 0 at once for other formats */
    if (!ok) ok = load_sdl(data, len, fit, screen_w, screen_h, out);
    return ok;
}

int comic_load(Comic *c, int page, ComicFit fit, int screen_w, int screen_h, ComicPage *out) {
    memset(out, 0, sizeof(*out));
    if (page < 0 || page >= c->count) return 0;
    size_t len = 0;
    uint8_t *data = (uint8_t *)zip_read(c->zip, c->entry[page], &len);
    if (!data) return 0;
    int ok = decode(data, len, fit, screen_w, screen_h, out);
    free(data);
    return ok;
}

int image_decode(const uint8_t *data, size_t len, int box_w, int box_h, ComicPage *out) {
    memset(out, 0, sizeof(*out));
    return decode((uint8_t *)data, len, FIT_BOX, box_w, box_h, out);
}

/** @brief Big / little endian reads for the header parsers. */
static int be16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static int le16i(const uint8_t *p) { return p[0] | p[1] << 8; }

int image_size(const uint8_t *d, size_t n, int *w, int *h) {
    *w = *h = 0;
    if (n >= 24 && !memcmp(d, "\x89PNG", 4)) {
        *w = (int)((uint32_t)d[16] << 24 | d[17] << 16 | d[18] << 8 | d[19]);
        *h = (int)((uint32_t)d[20] << 24 | d[21] << 16 | d[22] << 8 | d[23]);
    } else if (n >= 10 && !memcmp(d, "GIF8", 4)) {
        *w = le16i(d + 6);
        *h = le16i(d + 8);
    } else if (n >= 26 && d[0] == 'B' && d[1] == 'M') {
        *w = le16i(d + 18) | le16i(d + 20) << 16;
        *h = le16i(d + 22) | le16i(d + 24) << 16;
        if (*h < 0) *h = -*h;
    } else if (n >= 30 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) {
        if (!memcmp(d + 12, "VP8 ", 4)) { *w = le16i(d + 26) & 0x3FFF; *h = le16i(d + 28) & 0x3FFF; }
        else if (!memcmp(d + 12, "VP8L", 4)) {
            uint32_t b = d[21] | d[22] << 8 | d[23] << 16 | (uint32_t)d[24] << 24;
            *w = (int)(b & 0x3FFF) + 1;
            *h = (int)((b >> 14) & 0x3FFF) + 1;
        } else if (!memcmp(d + 12, "VP8X", 4)) {
            *w = 1 + (d[24] | d[25] << 8 | d[26] << 16);
            *h = 1 + (d[27] | d[28] << 8 | d[29] << 16);
        }
    } else if (n >= 4 && d[0] == 0xFF && d[1] == 0xD8) { /* JPEG: walk the segments to a start-of-frame */
        size_t i = 2;
        while (i + 9 < n) {
            if (d[i] != 0xFF) { i++; continue; }
            int m = d[i + 1];
            if (m == 0xFF) { i++; continue; }
            if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
                *h = be16(d + i + 5);
                *w = be16(d + i + 7);
                break;
            }
            if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { i += 2; continue; }
            i += 2 + (size_t)be16(d + i + 2);
        }
    }
    return *w > 0 && *h > 0;
}
