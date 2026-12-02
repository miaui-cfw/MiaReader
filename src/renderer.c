/**
 * @file renderer.c
 * @brief Book typography (see renderer.h).
 *
 * Glyphs are rendered once by SDL_ttf, reduced to a trimmed 8-bit coverage
 * bitmap and cached per (face, code point). Layout and drawing walk the Doc
 * bytes with the same advance + kerning function, so measured and drawn
 * widths always agree.
 */
#define _POSIX_C_SOURCE 200809L
#include "renderer.h"

#include <SDL.h>
#include <SDL_ttf.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/** Faces: the four text styles plus the large chapter-title face. */
enum { ROLE_HEAD = STYLE_COUNT, ROLE_COUNT };

#define GLYPH_SLOTS 2048            /**< Power of two; flushed when 3/4 full. */
#define HEAD_SCALE  1.4f            /**< Chapter titles relative to the body size. */

/** A cached glyph. */
typedef struct {
    uint32_t key;      /**< role << 21 | code point; 0 = empty slot. */
    int16_t  adv;      /**< Advance. */
    int16_t  ox, oy;   /**< Bitmap offset from the pen position / the baseline (oy < 0 is above). */
    uint16_t w, h;
    uint8_t *alpha;    /**< w x h coverage, NULL until drawn (or for blank glyphs). */
    uint8_t  drawn;    /**< alpha has been made. */
    uint8_t  provided; /**< The face has this glyph. */
} Glyph;

struct RendFonts {
    TTF_Font *font[ROLE_COUNT];
    int       ascent[ROLE_COUNT];
    int       height[ROLE_COUNT];
    int       size;
    Glyph     glyphs[GLYPH_SLOTS];
    int       used;
};

static SDL_SpinLock font_lock; /**< FreeType's library is shared: open/close one at a time. */

/* ------------------------------------------------------------------ */
/* fonts and glyphs                                                     */
/* ------------------------------------------------------------------ */

/**
 * @brief Open one face, synthesising a style when the family lacks the file.
 * @param file  The style's own file, or NULL.
 * @param base  Regular file (fallback).
 * @param style TTF_STYLE_* to synthesise when falling back.
 */
static TTF_Font *open_face(const char *file, const char *base, int size, int style) {
    TTF_Font *f = NULL;
    SDL_AtomicLock(&font_lock);
    if (file) f = TTF_OpenFont(file, size);
    if (!f && base) {
        f = TTF_OpenFont(base, size);
        if (f) TTF_SetFontStyle(f, style);
    }
    SDL_AtomicUnlock(&font_lock);
    if (f) {
        TTF_SetFontHinting(f, TTF_HINTING_LIGHT);
        TTF_SetFontKerning(f, 1);
    }
    return f;
}

/** @brief Drop every cached glyph bitmap. */
static void glyphs_flush(RendFonts *f) {
    for (int i = 0; i < GLYPH_SLOTS; i++) free(f->glyphs[i].alpha);
    memset(f->glyphs, 0, sizeof(f->glyphs));
    f->used = 0;
}

RendFonts *rend_fonts_open(const char *const files[STYLE_COUNT], int size) {
    RendFonts *f = calloc(1, sizeof(RendFonts));
    if (!f) return NULL;
    f->size = size;
    const char *reg = files[STYLE_REGULAR];
    f->font[STYLE_REGULAR] = open_face(reg, NULL, size, 0);
    if (!f->font[STYLE_REGULAR]) { free(f); return NULL; }
    f->font[STYLE_ITALIC] = open_face(files[STYLE_ITALIC], reg, size, TTF_STYLE_ITALIC);
    f->font[STYLE_BOLD] = open_face(files[STYLE_BOLD], reg, size, TTF_STYLE_BOLD);
    f->font[STYLE_BOLD_ITALIC] = open_face(files[STYLE_BOLD_ITALIC], files[STYLE_BOLD] ? files[STYLE_BOLD] : reg,
                                           size, files[STYLE_BOLD] ? TTF_STYLE_ITALIC : TTF_STYLE_BOLD | TTF_STYLE_ITALIC);
    f->font[ROLE_HEAD] = open_face(files[STYLE_BOLD], reg, (int)(size * HEAD_SCALE + 0.5f), TTF_STYLE_BOLD);
    for (int r = 0; r < ROLE_COUNT; r++) {
        if (!f->font[r]) f->font[r] = open_face(reg, NULL, size, 0);
        if (!f->font[r]) { rend_fonts_close(f); return NULL; }
        f->ascent[r] = TTF_FontAscent(f->font[r]);
        f->height[r] = TTF_FontHeight(f->font[r]);
    }
    return f;
}

void rend_fonts_close(RendFonts *f) {
    if (!f) return;
    glyphs_flush(f);
    SDL_AtomicLock(&font_lock);
    for (int r = 0; r < ROLE_COUNT; r++)
        if (f->font[r]) TTF_CloseFont(f->font[r]);
    SDL_AtomicUnlock(&font_lock);
    free(f);
}

/**
 * @brief A stand-in for a character the face doesn't have.
 */
static uint32_t substitute(uint32_t cp) {
    switch (cp) {
    case 0x2018: case 0x2019: case 0x201A: case 0x2032: return '\'';
    case 0x201C: case 0x201D: case 0x201E: case 0x2033: return '"';
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2212: return '-';
    case 0x2014: case 0x2015: return '-';
    case 0x2026: return '.';
    case 0x2022: case 0x00B7: return '*';
    case 0x203A: return '>';
    case 0x2039: return '<';
    default: return '?';
    }
}

/**
 * @brief The cached glyph of a code point in a face (metrics only until drawn).
 */
static Glyph *glyph(RendFonts *f, int role, uint32_t cp) {
    if (cp == 0xA0 || cp == 0x2002 || cp == 0x2003 || cp == 0x2009 || cp == 0x202F) cp = ' ';
    uint32_t key = (uint32_t)role << 21 | (cp & 0x1FFFFF);
    uint32_t h = (key * 2654435761u) >> 21;
    for (int n = 0; n < GLYPH_SLOTS; n++, h = (h + 1) & (GLYPH_SLOTS - 1)) {
        Glyph *g = &f->glyphs[h & (GLYPH_SLOTS - 1)];
        if (g->key == key) return g;
        if (!g->key) break;
    }
    if (f->used >= GLYPH_SLOTS * 3 / 4) { /* only on books with huge alphabets */
        glyphs_flush(f);
        h = (key * 2654435761u) >> 21;
    }
    while (f->glyphs[h & (GLYPH_SLOTS - 1)].key) h++;
    Glyph *g = &f->glyphs[h & (GLYPH_SLOTS - 1)];
    memset(g, 0, sizeof(*g));
    g->key = key;
    f->used++;
    TTF_Font *font = f->font[role];
    uint32_t use = cp;
    g->provided = TTF_GlyphIsProvided32(font, cp) != 0;
    if (!g->provided) use = substitute(cp);
    int minx, maxx, miny, maxy, adv;
    if (TTF_GlyphMetrics32(font, use, &minx, &maxx, &miny, &maxy, &adv) == 0) g->adv = (int16_t)adv;
    return g;
}

/**
 * @brief Make a glyph's coverage bitmap (trimmed to its inked rows).
 */
static void glyph_draw(RendFonts *f, int role, uint32_t cp, Glyph *g) {
    g->drawn = 1;
    if (cp == ' ' || cp == 0xA0) return;
    TTF_Font *font = f->font[role];
    uint32_t use = g->provided ? cp : substitute(cp);
    SDL_Surface *s = TTF_RenderGlyph32_Blended(font, use, (SDL_Color){ 255, 255, 255, 255 });
    if (!s) return;
    if (s->format->format != SDL_PIXELFORMAT_ARGB8888) {
        SDL_Surface *c = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ARGB8888, 0);
        SDL_FreeSurface(s);
        if (!(s = c)) return;
    }
    int top = s->h, bottom = -1, left = s->w, right = -1;
    for (int y = 0; y < s->h; y++) {
        const uint32_t *row = (const uint32_t *)((const uint8_t *)s->pixels + y * s->pitch);
        for (int x = 0; x < s->w; x++)
            if (row[x] >> 24) {
                if (y < top) top = y;
                if (y > bottom) bottom = y;
                if (x < left) left = x;
                if (x > right) right = x;
            }
    }
    if (bottom >= top && right >= left) {
        int w = right - left + 1, h = bottom - top + 1;
        g->alpha = malloc((size_t)(w * h));
        if (g->alpha) {
            for (int y = 0; y < h; y++) {
                const uint32_t *row = (const uint32_t *)((const uint8_t *)s->pixels + (y + top) * s->pitch);
                for (int x = 0; x < w; x++) g->alpha[y * w + x] = (uint8_t)(row[x + left] >> 24);
            }
            int minx, maxx, miny, maxy, adv;
            TTF_GlyphMetrics32(font, use, &minx, &maxx, &miny, &maxy, &adv);
            /* the surface starts at the pen, or at minx when the glyph reaches left of it */
            g->ox = (int16_t)((minx < 0 ? minx : 0) + left);
            g->oy = (int16_t)(top - f->ascent[role]);
            g->w = (uint16_t)w;
            g->h = (uint16_t)h;
        }
    }
    SDL_FreeSurface(s);
}

/** @brief Kerning between two code points of a face. */
static int kern(RendFonts *f, int role, uint32_t a, uint32_t b) {
    if (!a || a == ' ' || b == ' ') return 0;
    return TTF_GetFontKerningSizeGlyphs32(f->font[role], a, b);
}

/** @brief Decode one UTF-8 character of a Doc (always valid UTF-8). */
static uint32_t utf8(const char **p) {
    const unsigned char *s = (const unsigned char *)*p;
    uint32_t c = s[0];
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (n) c &= 0x3F >> n;
    for (int i = 1; i <= n; i++) c = c << 6 | (s[i] & 0x3F);
    *p = (const char *)s + n + 1;
    return c;
}

/** @brief The face of a style inside a paragraph of a kind. */
static int role_of(int kind, int style) {
    if (kind == BLK_H1) return ROLE_HEAD;
    if (kind == BLK_H2) return style | STYLE_BOLD;
    return style;
}

/** @brief Is this byte a paragraph start? */
static int is_block(char c) { return (unsigned char)c >= DOC_BLOCK && (unsigned char)c < DOC_BLOCK + BLK_COUNT; }

/* ------------------------------------------------------------------ */
/* layout                                                               */
/* ------------------------------------------------------------------ */

/** @brief Append a line. */
static Line *add_line(Layout *l) {
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 256;
        Line *n = realloc(l->lines, (size_t)cap * sizeof(Line));
        if (!n) return NULL;
        l->lines = n;
        l->cap = cap;
    }
    Line *ln = &l->lines[l->count++];
    memset(ln, 0, sizeof(*ln));
    return ln;
}

/**
 * @brief Measure one word (up to a space, a break or the paragraph end).
 * @param s      Start (in/out: left at the word end, or where it was cut).
 * @param e      Paragraph end.
 * @param style  In/out: the current style.
 * @param limit  Stop before exceeding this width (cutting an over-long word), or <= 0.
 * @return Its width.
 */
static int measure_word(RendFonts *f, int kind, const char **s, const char *e, int *style, int limit) {
    int w = 0;
    uint32_t prev = 0;
    const char *p = *s;
    while (p < e && *p != ' ' && *p != '\n') {
        if ((unsigned char)*p >= DOC_STYLE && (unsigned char)*p < DOC_STYLE + STYLE_COUNT) {
            *style = *p++ - DOC_STYLE;
            prev = 0;
            continue;
        }
        const char *q = p;
        uint32_t cp = utf8(&q);
        int role = role_of(kind, *style);
        int adv = glyph(f, role, cp)->adv + kern(f, role, prev, cp);
        if (limit > 0 && w + adv > limit && w > 0) break;
        w += adv;
        prev = cp;
        p = q;
    }
    *s = p;
    return w;
}

int rend_layout(RendFonts *f, const Doc *doc, const PageGeom *g, Layout *out) {
    Layout l = { 0 };
    const int col_w = g->width - 2 * g->margin_x;
    const int em = f->size;
    const int lh = (int)(f->size * g->spacing + 0.5f);
    const int head_lh = (int)(f->size * HEAD_SCALE * (0.35f + g->spacing * 0.75f) + 0.5f);
    l.page_h = g->height - 2 * g->margin_y;
    const char *text = doc->text, *p = text, *end = text + doc->len;
    int y = 0, prev_kind = -1, choice = 0;

    while (p < end) {
        int kind = is_block(*p) ? *p - DOC_BLOCK : BLK_P;
        if (is_block(*p)) p++;
        const char *pe = p;
        while (pe < end && !is_block(*pe)) pe++;
        int h = kind == BLK_H1 ? head_lh : lh;

        /* space around headings and choices (it vanishes at the top of a page) */
        if (y > 0 && kind == BLK_H1 && prev_kind != BLK_H1) y += lh;
        else if (y > 0 && kind == BLK_H2 && prev_kind != BLK_H1 && prev_kind != BLK_H2) y += lh / 2;
        else if ((prev_kind == BLK_H1 || prev_kind == BLK_H2) && kind != BLK_H1 && kind != BLK_H2) y += lh / 2;
        else if (kind == BLK_CHOICE) y += lh / 4;

        if (kind == BLK_IMAGE || kind == BLK_FIGURE) { /* a picture: fitted into the column and the page, never scaled up */
            int iw, ih;
            if (g->images && g->images->size(g->images->ctx, p, (size_t)(pe - p), &iw, &ih)) {
                int captioned = pe < end && (unsigned char)*pe == DOC_BLOCK + BLK_CENTER;
                /* in the flow: a little over half a page (432 px tall at the default size: 224 px, about 20 px
                   over a drawing's whole 1x scale), 10 px more without a caption under it */
                int gap = lh / 2, box_h = kind == BLK_FIGURE ? l.page_h / 2 + (captioned ? 8 : 18) : l.page_h - gap;
                double s = 1.0;
                if (iw > col_w) s = (double)col_w / iw;
                if (ih * s > box_h) s = (double)box_h / ih;
                int dw = (int)(iw * s + 0.5), dh = (int)(ih * s + 0.5);
                Line *ln = add_line(&l);
                if (!ln) break;
                ln->off = (uint32_t)(p - text);
                ln->end = (uint32_t)(pe - text);
                int img_h = dh + gap;
                if (kind == BLK_IMAGE && captioned) {
                    /* its caption follows: keep its first line on the same page. The gap goes first; if
                       that is not enough, the picture rises into the top margin (drawn bottom-aligned) */
                    int need = dh + lh;
                    if (need <= l.page_h) img_h = dh + (l.page_h - need < gap ? l.page_h - need : gap);
                    else if (need - l.page_h <= g->margin_y - 4) img_h = l.page_h - lh;
                }
                ln->y = y;
                ln->h = (uint16_t)img_h;
                ln->width = (uint16_t)(dw > 0 ? dw : 1);
                ln->avail = (uint16_t)(dh > 0 ? dh : 1);
                ln->flags = LINE_IMAGE;
                ln->pad = (uint8_t)kind;
                y += ln->h;
            }
            prev_kind = kind;
            p = pe;
            continue;
        }
        if (kind == BLK_RULE || kind == BLK_BLANK) {
            Line *ln = add_line(&l);
            if (!ln) break;
            ln->off = ln->end = (uint32_t)(p - text);
            ln->y = y;
            ln->h = (uint16_t)lh;
            ln->flags = kind == BLK_RULE ? LINE_RULE : 0;
            ln->pad = (uint8_t)kind;
            y += lh;
            prev_kind = kind;
            p = pe;
            continue;
        }

        int inset_l = 0, inset_r = 0;
        if (kind == BLK_QUOTE) inset_l = inset_r = em * 3 / 2;
        if (kind == BLK_LIST || kind == BLK_CHOICE) inset_l = em * 6 / 5;
        int indent = kind == BLK_P && prev_kind == BLK_P ? em * 3 / 2 : 0;
        int justify = kind == BLK_P || kind == BLK_QUOTE || kind == BLK_LIST || kind == BLK_CHOICE;
        int center = kind == BLK_H1 || kind == BLK_H2 || kind == BLK_CENTER;
        int style = STYLE_REGULAR, first = 1;
        if (kind == BLK_CHOICE) choice++;

        while (p < pe) {
            while (p < pe && (*p == ' ' || *p == '\n')) p++;
            if (p >= pe) break;
            int x0 = inset_l + (first ? indent : 0);
            int avail = col_w - x0 - inset_r;
            int line_style = style, w = 0, words = 0, forced = 0;
            const char *ls = p, *le = p;
            for (;;) {
                const char *ws = p;
                int st = style;
                int space = words ? glyph(f, role_of(kind, style), ' ')->adv : 0;
                const char *q = ws;
                int ww = measure_word(f, kind, &q, pe, &st, 0);
                if (words && w + space + ww > avail) break; /* the word goes to the next line */
                if (!words && ww > avail) { /* longer than the line: cut it */
                    q = ws;
                    st = style;
                    ww = measure_word(f, kind, &q, pe, &st, avail);
                    if (q == ws) { utf8(&q); } /* always progress */
                }
                w += space + ww;
                words++;
                style = st;
                p = le = q;
                if (p < pe && *p == '\n') { forced = 1; p++; break; }
                if (p >= pe || (ww > avail - 1 && words == 1 && *p != ' ')) break;
                while (p < pe && *p == ' ') p++;
                if (p >= pe) break;
            }
            Line *ln = add_line(&l);
            if (!ln) break;
            ln->off = (uint32_t)(ls - text);
            ln->end = (uint32_t)(le - text);
            ln->y = y;
            ln->h = (uint16_t)h;
            ln->x = (int16_t)x0;
            ln->width = (uint16_t)(w < 0 ? 0 : w);
            ln->avail = (uint16_t)avail;
            ln->style = (uint8_t)line_style;
            ln->pad = (uint8_t)kind;
            ln->choice = kind == BLK_CHOICE ? (uint8_t)choice : 0;
            int last = p >= pe;
            if (center) ln->flags |= LINE_CENTER;
            if (justify && !last && !forced && words > 1) ln->flags |= LINE_JUSTIFY;
            if (first && (kind == BLK_LIST || kind == BLK_CHOICE)) ln->flags |= LINE_BULLET;
            if (kind == BLK_H1 || kind == BLK_H2) ln->flags |= LINE_HEAD;
            y += h;
            first = 0;
        }
        prev_kind = kind;
        p = pe;
    }

    /* pages from the top */
    int cap = 16;
    l.pages = malloc((size_t)cap * sizeof(int));
    if (!l.pages) { free(l.lines); return 0; }
    l.pages[l.page_count++] = 0;
    for (int t = 0; l.count && (t = layout_page_end(&l, t)) < l.count;) {
        if (l.page_count == cap) {
            cap *= 2;
            int *np = realloc(l.pages, (size_t)cap * sizeof(int));
            if (!np) break;
            l.pages = np;
        }
        l.pages[l.page_count++] = t;
    }
    layout_free(out);
    *out = l;
    return 1;
}

void layout_free(Layout *l) {
    free(l->lines);
    free(l->pages);
    memset(l, 0, sizeof(*l));
}

int layout_line_at(const Layout *l, uint32_t off) {
    int lo = 0, hi = l->count - 1, best = 0;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (l->lines[mid].off <= off) { best = mid; lo = mid + 1; }
        else hi = mid - 1;
    }
    return best;
}

int layout_page_end(const Layout *l, int top) {
    if (top >= l->count) return l->count;
    int i = top;
    while (i < l->count && l->lines[i].y + l->lines[i].h - l->lines[top].y <= l->page_h) i++;
    if (i == top) i++;
    /* a heading never ends a page: it moves to the next one with its text */
    int k = i;
    while (k < l->count && k - 1 > top && (l->lines[k - 1].flags & LINE_HEAD)) k--;
    if (k < i && k > top && i < l->count) i = k;
    return i;
}

int layout_page_back(const Layout *l, int top) {
    if (top <= 0) return 0;
    for (int k = 1; k < l->page_count; k++) /* on a page boundary: the page before */
        if (l->pages[k] == top) return l->pages[k - 1];
    int s = top - 1;
    while (s > 0 && l->lines[top - 1].y + l->lines[top - 1].h - l->lines[s - 1].y <= l->page_h) s--;
    return s;
}

int layout_max_top(const Layout *l) { return l->page_count ? l->pages[l->page_count - 1] : 0; }

int layout_page_of(const Layout *l, int top) {
    int k = 0;
    while (k + 1 < l->page_count && l->pages[k + 1] <= top) k++;
    return k;
}

/* ------------------------------------------------------------------ */
/* drawing                                                              */
/* ------------------------------------------------------------------ */

/** @brief Mix two 0xRRGGBB colours, t = 0..256 towards b. */
static uint32_t mix(uint32_t a, uint32_t b, int t) {
    uint32_t r = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        int ca = (int)(a >> sh & 0xFF), cb = (int)(b >> sh & 0xFF);
        r |= (uint32_t)(ca + (cb - ca) * t / 256) << sh;
    }
    return r;
}

/** @brief Fill a rectangle (clipped). */
static void fill(uint32_t *px, const PageGeom *g, int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > g->width) w = g->width - x;
    if (y + h > g->height) h = g->height - y;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) px[(y + j) * g->width + x + i] = 0xFF000000u | c;
}

/** @brief Blend a glyph's coverage in colour c with its pen at (x, baseline). */
static void blit(RendFonts *f, int role, uint32_t cp, Glyph *gl, uint32_t *px, const PageGeom *g, int x, int baseline,
                 uint32_t c) {
    if (!gl->drawn) glyph_draw(f, role, cp, gl);
    if (!gl->alpha) return;
    int x0 = x + gl->ox, y0 = baseline + gl->oy;
    const int cr = c >> 16 & 0xFF, cg = c >> 8 & 0xFF, cb = c & 0xFF;
    for (int j = 0; j < gl->h; j++) {
        int yy = y0 + j;
        if (yy < 0 || yy >= g->height) continue;
        uint32_t *row = px + yy * g->width;
        const uint8_t *a = gl->alpha + j * gl->w;
        for (int i = 0; i < gl->w; i++) {
            int xx = x0 + i, k = a[i];
            if (!k || xx < 0 || xx >= g->width) continue;
            k += k >> 7; /* 0..256 */
            uint32_t d = row[xx];
            int dr = d >> 16 & 0xFF, dg = d >> 8 & 0xFF, db = d & 0xFF;
            dr += (cr - dr) * k >> 8;
            dg += (cg - dg) * k >> 8;
            db += (cb - db) * k >> 8;
            row[xx] = 0xFF000000u | (uint32_t)dr << 16 | (uint32_t)dg << 8 | (uint32_t)db;
        }
    }
}

/**
 * @brief Copy an RGB565 picture into the page (clipped). On a dark page it is
 *        dimmed a little, as eReaderDS does, so white pictures don't glare.
 */
static void blit_image(uint32_t *px, const PageGeom *g, int x0, int y0, const uint16_t *src, int w, int h,
                       uint32_t bg) {
    int lum = (int)((bg >> 16 & 0xFF) * 3 + (bg >> 8 & 0xFF) * 6 + (bg & 0xFF)) / 10;
    int k = lum < 128 ? 216 : 256; /* 0..256 */
    for (int j = 0; j < h; j++) {
        int y = y0 + j;
        if (y < 0 || y >= g->height) continue;
        uint32_t *row = px + y * g->width;
        const uint16_t *s = src + (size_t)j * w;
        for (int i = 0; i < w; i++) {
            int x = x0 + i;
            if (x < 0 || x >= g->width) continue;
            uint32_t c = s[i];
            uint32_t r = (c >> 11) << 3 | (c >> 13), gg = ((c >> 5) & 63) << 2 | ((c >> 9) & 3), b = (c & 31) << 3 | ((c >> 2) & 7);
            row[x] = 0xFF000000u | (r * k >> 8) << 16 | (gg * k >> 8) << 8 | (b * k >> 8);
        }
    }
}

/** @brief Perceived lightness of a 0xRRGGBB colour, 0..255. */
static int lum(uint32_t c) { return (int)((c >> 16 & 0xFF) * 3 + (c >> 8 & 0xFF) * 6 + (c & 0xFF)) / 10; }

/**
 * @brief Draw a vector picture's colour indices at an integer scale: 0 leaves the
 *        page, 1 is the text colour, 2 the accent, 3 halfway between page and text.
 *        An inverted (tonal) picture on a dark theme is shown as a positive: its
 *        ink is the page and its paper a soft light (g->art_paper of the way to
 *        the text colour), so it doesn't glare at night.
 */
static void blit_art(uint32_t *px, const PageGeom *g, int x0, int y0, const uint8_t *idx, int cw, int ch, int scale,
                     const Theme *t, int invert) {
    uint32_t colors[4] = { 0, t->fg, t->accent, mix(t->bg, t->fg, 128) };
    int draw[4] = { 0, 1, 1, 1 }; /* index 0 (paper) normally leaves the page */
    if (invert && lum(t->bg) < lum(t->fg)) {
        int k = g->art_paper < 0 ? 0 : g->art_paper > 256 ? 256 : g->art_paper;
        colors[0] = mix(t->bg, t->fg, k);
        draw[0] = 1;
        draw[1] = 0; /* the ink is the page */
    }
    for (int j = 0; j < ch; j++)
        for (int i = 0; i < cw; i++) {
            int c = idx[j * cw + i] & 3;
            if (draw[c]) fill(px, g, x0 + i * scale, y0 + j * scale, scale, scale, colors[c]);
        }
}

/**
 * @brief Draw a run of text from pen x on a baseline.
 * @param gap_px Extra pixels per space, in 1/256 px (justification).
 */
static void draw_run(RendFonts *f, const char *s, const char *e, int kind, int style, int x, int baseline, int gap_px,
                     uint32_t *px, const PageGeom *g, uint32_t c) {
    uint32_t prev = 0;
    int fx = x * 256;
    while (s < e) {
        unsigned char b = (unsigned char)*s;
        if (b >= DOC_STYLE && b < DOC_STYLE + STYLE_COUNT) { style = b - DOC_STYLE; s++; prev = 0; continue; }
        if (b == '\n') { s++; continue; }
        uint32_t cp = utf8(&s);
        int role = role_of(kind, style);
        Glyph *gl = glyph(f, role, cp);
        if (cp == ' ') {
            fx += gl->adv * 256 + gap_px;
            prev = 0;
            continue;
        }
        fx += kern(f, role, prev, cp) * 256;
        blit(f, role, cp, gl, px, g, (fx + 128) >> 8, baseline, c);
        fx += gl->adv * 256;
        prev = cp;
    }
}

/* ---- gamebook icons and shapes: NekoChess's signed-distance drawing ---- */

/** @brief Signed distance to a circle. */
static float sd_circle(float px, float py, float cx, float cy, float r) { return hypotf(px - cx, py - cy) - r; }

/** @brief Signed distance to a box [x0, x1] x [y0, y1] with corners rounded by r. */
static float sd_box(float px, float py, float x0, float y0, float x1, float y1, float r) {
    float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, hx = (x1 - x0) / 2 - r, hy = (y1 - y0) / 2 - r;
    float dx = fabsf(px - cx) - hx, dy = fabsf(py - cy) - hy;
    return hypotf(fmaxf(dx, 0.0f), fmaxf(dy, 0.0f)) + fminf(fmaxf(dx, dy), 0.0f) - r;
}

/** @brief Signed distance to a capsule from a to b of radius r. */
static float sd_segment(float px, float py, float ax, float ay, float bx, float by, float r) {
    float pax = px - ax, pay = py - ay, bax = bx - ax, bay = by - ay;
    float h = (pax * bax + pay * bay) / (bax * bax + bay * bay);
    h = fminf(fmaxf(h, 0.0f), 1.0f);
    return hypotf(pax - bax * h, pay - bay * h) - r;
}

/** @brief Signed distance to a simple polygon (Inigo Quilez's sdPolygon). v = x0,y0,x1,y1,... */
static float sd_poly(float px, float py, const float *v, int n) {
    float d = (px - v[0]) * (px - v[0]) + (py - v[1]) * (py - v[1]);
    float s = 1.0f;
    for (int i = 0, j = n - 1; i < n; j = i, i++) {
        float ex = v[2 * j] - v[2 * i], ey = v[2 * j + 1] - v[2 * i + 1];
        float wx = px - v[2 * i], wy = py - v[2 * i + 1];
        float t = fminf(fmaxf((wx * ex + wy * ey) / (ex * ex + ey * ey), 0.0f), 1.0f);
        float bx = wx - ex * t, by = wy - ey * t;
        d = fminf(d, bx * bx + by * by);
        int c1 = py >= v[2 * i + 1], c2 = py < v[2 * j + 1], c3 = ex * wy > ey * wx;
        if ((c1 && c2 && c3) || (!c1 && !c2 && !c3)) s = -s;
    }
    return s * sqrtf(d);
}

#define POLY(arr) arr, (int)(sizeof(arr) / sizeof(arr[0]) / 2)

/**
 * @brief A choice icon in a 24x24 space (y down): MARK_NONE is a small diamond,
 *        then a cross, a skull, a torch and a sword.
 * @return Signed distance to the shape.
 */
static float icon_sdf(int icon, float x, float y) {
    static const float diamond[] = { 12, 7, 17, 12, 12, 17, 7, 12 };
    static const float nose[]    = { 12, 13.6f, 10.6f, 16.2f, 13.4f, 16.2f };
    static const float stick[]   = { 10.8f, 14.4f, 13.2f, 14.4f, 12.7f, 23.6f, 11.3f, 23.6f };
    static const float head[]    = { 8.2f, 10.8f, 15.8f, 10.8f, 14.6f, 14.8f, 9.4f, 14.8f };
    static const float fire[]    = { 12.4f, 0.4f, 15.4f, 4.6f, 16, 7.6f, 14.6f, 9.8f, 9.4f, 9.8f, 8, 7.6f,
                                     8.6f, 4.2f, 10.2f, 6 };
    static const float tongue[]  = { 12.3f, 5.4f, 13.6f, 7.8f, 12.8f, 9.2f, 11.2f, 9.2f, 10.6f, 7.8f };
    static const float cup[]     = { 6, 2.4f, 18, 2.4f, 18, 9.6f, 16.8f, 11.6f, 15.2f, 13, 13.2f, 13.8f, 10.8f, 13.8f,
                                     8.8f, 13, 7.2f, 11.6f, 6, 9.6f };
    static const float base[]    = { 8.4f, 18, 15.6f, 18, 16.8f, 19.2f, 16.8f, 20.4f, 18, 21.6f, 18, 22.8f, 6, 22.8f,
                                     6, 21.6f, 7.2f, 20.4f, 7.2f, 19.2f };
    static const float blade[]   = { 12, 1.2f, 14.1f, 4.6f, 14.1f, 15, 9.9f, 15, 9.9f, 4.6f };
    switch (icon) {
    case MARK_CROSS: return fminf(sd_segment(x, y, 6, 6, 18, 18, 2.1f), sd_segment(x, y, 18, 6, 6, 18, 2.1f));
    case MARK_SKULL: {
        float d = fminf(sd_circle(x, y, 12, 10.5f, 7.6f), sd_box(x, y, 7.6f, 12, 16.4f, 20.6f, 1.6f));
        d = fmaxf(d, -sd_circle(x, y, 9.1f, 11, 2.2f));
        d = fmaxf(d, -sd_circle(x, y, 14.9f, 11, 2.2f));
        d = fmaxf(d, -sd_poly(x, y, POLY(nose)));
        d = fmaxf(d, -sd_segment(x, y, 10.6f, 18.2f, 10.6f, 21, 0.55f));
        return fmaxf(d, -sd_segment(x, y, 13.4f, 18.2f, 13.4f, 21, 0.55f));
    }
    case MARK_TORCH: { /* leaning 35 degrees: a tapered stick, a wrapped head, a flame with an inner tongue */
        const float c = 0.819f, sn = 0.574f;
        float u = c * (x - 10.6f) + sn * (y - 14) + 12, v = -sn * (x - 10.6f) + c * (y - 14) + 13; /* upright frame */
        float d = fminf(sd_poly(u, v, POLY(stick)), sd_poly(u, v, POLY(head)));
        d = fmaxf(d, -sd_segment(u, v, 8, 12.7f, 16, 12.7f, 0.45f)); /* the wrap's band */
        return fminf(d, fmaxf(sd_poly(u, v, POLY(fire)) - 0.6f, -sd_poly(u, v, POLY(tongue)) + 0.2f)); /* rounded */
    }
    case MARK_SWORD: {
        float d = fminf(sd_poly(x, y, POLY(blade)), sd_box(x, y, 6.2f, 15, 17.8f, 17.2f, 1));
        return fminf(d, fminf(sd_box(x, y, 10.9f, 17, 13.1f, 21, 0.4f), sd_circle(x, y, 12, 22, 1.7f)));
    }
    case ICON_TROPHY: { /* a cup with two loop handles, a stem and a stepped base */
        float handles = fminf(fmaxf(sd_circle(x, y, 6.2f, 7, 3.8f), -sd_circle(x, y, 5.6f, 7.2f, 1.3f)),
                              fmaxf(sd_circle(x, y, 17.8f, 7, 3.8f), -sd_circle(x, y, 18.4f, 7.2f, 1.3f)));
        float d = fminf(sd_poly(x, y, POLY(cup)), sd_box(x, y, 10.8f, 13, 13.2f, 18.4f, 0));
        return fminf(fminf(d, sd_poly(x, y, POLY(base))), handles);
    }
    default: return sd_poly(x, y, POLY(diamond));
    }
}

/** Icon coverage masks (0..255), rendered once per size (4x4 supersampled). Drawing happens on one thread. */
static struct { int size; uint8_t *mask[ICON_COUNT]; } icon_cache;

/** @brief The coverage mask of an icon at a size, or NULL when out of memory. */
static const uint8_t *icon_mask(int icon, int size) {
    if (icon_cache.size != size) {
        for (int i = 0; i < ICON_COUNT; i++) {
            free(icon_cache.mask[i]);
            icon_cache.mask[i] = NULL;
        }
        icon_cache.size = size;
    }
    if (!icon_cache.mask[icon] && (icon_cache.mask[icon] = malloc((size_t)size * (size_t)size))) {
        float k = 24.0f / (float)size;
        for (int py = 0; py < size; py++)
            for (int px = 0; px < size; px++) {
                int n = 0;
                for (int sy = 0; sy < 4; sy++)
                    for (int sx = 0; sx < 4; sx++)
                        n += icon_sdf(icon, (px + (sx + 0.5f) / 4) * k, (py + (sy + 0.5f) / 4) * k) < 0;
                icon_cache.mask[icon][py * size + px] = (uint8_t)(n * 255 / 16);
            }
    }
    return icon_cache.mask[icon];
}

const uint8_t *rend_icon_mask(int icon, int size) {
    return icon >= 0 && icon < ICON_COUNT && size > 0 ? icon_mask(icon, size) : NULL;
}

/** @brief Blend colour c into a pixel with coverage a (0..255, clipped). */
static void blend(uint32_t *px, const PageGeom *g, int x, int y, uint32_t c, int a) {
    if (a <= 0 || x < 0 || y < 0 || x >= g->width || y >= g->height) return;
    uint32_t *d = &px[y * g->width + x];
    *d = 0xFF000000u | mix(*d & 0xFFFFFF, c, a >= 255 ? 256 : a);
}

/** @brief Draw an icon of size s with its top-left at (x, y). */
static void draw_icon(uint32_t *px, const PageGeom *g, int icon, int x, int y, int s, uint32_t c) {
    const uint8_t *m = icon_mask(icon, s);
    for (int j = 0; m && j < s; j++)
        for (int i = 0; i < s; i++) blend(px, g, x + i, y + j, c, m[j * s + i]);
}

/** @brief A filled shape given by its signed distance, antialiased over one pixel, inside a bounding box. */
#define SHAPE(px, g, x0, y0, x1, y1, c, SD)                                                   \
    for (int yy_ = (y0); yy_ < (y1); yy_++)                                                     \
        for (int xx_ = (x0); xx_ < (x1); xx_++) {                                               \
            float x = xx_ + 0.5f, y = yy_ + 0.5f, d_ = (SD);                                    \
            blend(px, g, xx_, yy_, c, (int)(fminf(fmaxf(0.5f - d_, 0.0f), 1.0f) * 255));        \
        }

/** @brief Width of a UTF-8 string in a role's font (no styling). */
static int text_width(RendFonts *f, int role, const char *s, const char *e) {
    int w = 0;
    uint32_t prev = 0;
    while (s < e) {
        uint32_t cp = utf8(&s);
        w += kern(f, role, prev, cp) + glyph(f, role, cp)->adv;
        prev = cp;
    }
    return w;
}

/**
 * @brief Top of a picture in its line: centred, or, in a line squeezed shorter than the
 *        picture (to keep its caption on the page), bottom-aligned so it rises into the
 *        top margin instead of covering the caption.
 */
static int image_y(int y, int line_h, int ph) { return line_h >= ph ? y + (line_h - ph) / 2 : y + line_h - ph; }

/** @brief A line of a choice marked MARK_LOCKED (its "needs" not met). */
static int line_locked(const Line *ln, const uint8_t *marks) {
    return marks && ln->choice && ln->choice <= CYOA_MAX_CHOICES && (marks[ln->choice - 1] & MARK_LOCKED);
}

void rend_draw(RendFonts *f, const Doc *doc, const Layout *l, int top, const Theme *t, int sel_choice,
               const uint8_t *marks, const PageGeom *g, uint32_t *px) {
    fill(px, g, 0, 0, g->width, g->height, t->bg);
    if (!l->count) return;
    if (top < 0) top = 0;
    if (top >= l->count) top = l->count - 1;
    const int end = layout_page_end(l, top), y_base = l->lines[top].y;
    const int col_w = g->width - 2 * g->margin_x;

    for (int i = top; i < end; i++) { /* the selected choice's band, behind its text */
        const Line *ln = &l->lines[i];
        if (!ln->choice || ln->choice - 1 != sel_choice || line_locked(ln, marks)) continue;
        int y = g->margin_y + ln->y - y_base;
        fill(px, g, g->margin_x, y, col_w, ln->h, mix(t->bg, t->fg, 36));
    }
    for (int i = top; i < end; i++) {
        const Line *ln = &l->lines[i];
        const int kind = ln->pad;
        const int y = g->margin_y + ln->y - y_base;
        if (ln->flags & LINE_IMAGE) {
            const char *name = doc->text + ln->off;
            size_t len = ln->end - ln->off, art_len = strlen(RENDER_ART_SRC);
            if (len >= art_len && !memcmp(name, RENDER_ART_SRC, art_len)) {
                /* vector: the largest whole scale on a page of its own; in the flow, drawn at its fitted size */
                int cw = kind == BLK_FIGURE ? ln->width : 0, ch = kind == BLK_FIGURE ? ln->avail : 0, inv = 0;
                const uint8_t *idx = g->images && g->images->art ? g->images->art(g->images->ctx, name, len, &cw, &ch, &inv)
                                                                  : NULL;
                if (idx) {
                    int s = ln->width / cw < ln->avail / ch ? ln->width / cw : ln->avail / ch;
                    if (s < 1) s = 1;
                    blit_art(px, g, g->margin_x + (col_w - cw * s) / 2, image_y(y, ln->h, ch * s), idx, cw, ch, s, t, inv);
                }
                continue;
            }
            int pw, ph;
            const uint16_t *src = g->images ? g->images->pixels(g->images->ctx, doc->text + ln->off, ln->end - ln->off,
                                                                ln->width, ln->avail, &pw, &ph) : NULL;
            if (src) blit_image(px, g, g->margin_x + (col_w - pw) / 2, image_y(y, ln->h, ph), src, pw, ph, t->bg);
            continue;
        }
        if (ln->flags & LINE_RULE) {
            int w = col_w / 5, th = f->size / 16 > 1 ? f->size / 16 : 1;
            fill(px, g, g->margin_x + (col_w - w) / 2, y + ln->h / 2, w, th, t->accent);
            continue;
        }
        int body = kind == BLK_H1 ? ROLE_HEAD : STYLE_REGULAR;
        int baseline = y + (ln->h - f->height[body]) / 2 + f->ascent[body];
        int x = g->margin_x + ln->x, gap = 0;
        if (ln->flags & LINE_CENTER) x += (ln->avail - ln->width) / 2;
        if (ln->flags & LINE_JUSTIFY) {
            int spaces = 0;
            for (uint32_t k = ln->off; k < ln->end; k++) spaces += doc->text[k] == ' ';
            if (spaces && ln->avail > ln->width) gap = (ln->avail - ln->width) * 256 / spaces;
        }
        const int locked = line_locked(ln, marks); /* a choice it can't take yet: dimmed */
        if ((ln->flags & LINE_BULLET) && kind == BLK_CHOICE) { /* its mark, or a small diamond */
            int m = marks && ln->choice <= CYOA_MAX_CHOICES ? marks[ln->choice - 1] & ~MARK_LOCKED : MARK_NONE;
            int s = f->size, inset = f->size * 6 / 5;
            if (m >= MARK_COUNT) m = MARK_NONE;
            draw_icon(px, g, m, x - inset + (inset - s) / 2 - s / 8, y + (ln->h - s) / 2, s,
                      locked ? mix(t->bg, t->fg, 70) : m ? t->accent : mix(t->bg, t->fg, 150));
        } else if (ln->flags & LINE_BULLET) {
            Glyph *gl = glyph(f, STYLE_REGULAR, 0x2022);
            blit(f, STYLE_REGULAR, 0x2022, gl, px, g, x - f->size * 4 / 5, baseline, t->accent);
        }
        draw_run(f, doc->text + ln->off, doc->text + ln->end, kind, ln->style, x, baseline, gap, px, g,
                 locked ? mix(t->bg, t->fg, 100) : t->fg);
    }
}

/**
 * @brief Draw centred text on a baseline, in up to max_lines lines (greedy word wrap).
 * @return The baseline after the last line.
 */
static int centred(RendFonts *f, int kind, int style, const char *s, int baseline, int lh, int max_lines,
                   uint32_t *px, const PageGeom *g, uint32_t c) {
    int role = role_of(kind, style), col_w = g->width - 2 * g->margin_x;
    const char *end = s + strlen(s);
    for (int n = 0; s < end && n < max_lines; n++) {
        while (*s == ' ') s++;
        const char *cut = end;
        if (text_width(f, role, s, end) > col_w) { /* the last space that still fits */
            for (const char *q = s; q < end; q++)
                if (*q == ' ' && text_width(f, role, s, q) <= col_w) cut = q;
        }
        draw_run(f, s, cut, kind, style, (g->width - text_width(f, role, s, cut)) / 2, baseline, 0, px, g, c);
        baseline += lh;
        s = cut;
    }
    return baseline;
}

/**
 * @brief A row of dots from x0, centre line cy, at most w wide: the first on256 / 256
 *        filled (the last one growing), the rest as faint rings.
 */
static void dot_row(uint32_t *px, const PageGeom *g, int x0, int cy, int w, int count, int on256, int r,
                    uint32_t on, uint32_t off) {
    if (count < 1) return;
    float step = count > 1 ? fminf(r * 3.0f, (float)(w - 2 * r) / (count - 1)) : 0;
    for (int i = 0; i < count; i++) {
        float cx = x0 + r + i * step;
        int fill_256 = on256 - i * 256;
        float rr = fill_256 >= 256 ? r : fill_256 > 0 ? r * fill_256 / 256.0f : 0;
        int bx0 = (int)(cx - r - 2), bx1 = (int)(cx + r + 2);
        SHAPE(px, g, bx0, cy - r - 2, bx1, cy + r + 2, off, fabsf(sd_circle(x, y, cx, cy + 0.0f, r - 0.75f)) - 0.75f)
        if (rr > 0) SHAPE(px, g, bx0, cy - r - 2, bx1, cy + r + 2, on, sd_circle(x, y, cx, cy + 0.0f, rr))
    }
}

/**
 * @brief The run's path on the event pill: an icon per decision, each lighting up in turn
 *        (faint, then its colour); when they don't all fit, the row slides along with the one lighting up.
 * @param icons  MARK_* of each decision.
 * @param on256  How many are lit, in 1/256 (the last one fades in).
 * @param marked Colour of a lit marked choice; plain Colour of a lit diamond; off Not lit yet.
 */
static void icon_row(uint32_t *px, const PageGeom *g, int x0, int cy, int w, const uint8_t *icons, int count,
                     int on256, int ic, uint32_t marked, uint32_t plain, uint32_t off) {
    int step = ic + ic / 4, fit = (w + ic / 4) / step;
    if (count < 1 || fit < 1) return;
    int lighting = on256 / 256, first = lighting + 1 - fit;
    if (first > count - fit) first = count - fit;
    if (first < 0) first = 0;
    for (int i = first; i < count && i < first + fit; i++) {
        int fill = on256 - i * 256, m = icons[i] < MARK_COUNT ? icons[i] : MARK_NONE;
        fill = fill < 0 ? 0 : fill > 256 ? 256 : fill;
        draw_icon(px, g, m, x0 + (i - first) * step, cy - ic / 2, ic, mix(off, m ? marked : plain, fill));
    }
}

void rend_event(RendFonts *f, const Theme *t, const PageGeom *g, const RendEvent *e, uint32_t *px) {
    fill(px, g, 0, 0, g->width, g->height, t->bg);
    const int lh = (int)(f->size * g->spacing + 0.5f), head = f->height[STYLE_BOLD], top = 12;
    const int pill_h = f->size * 5 / 2, pill_y = g->height - 10 - pill_h, pill_x = g->margin_x;
    const int pill_w = g->width - 2 * g->margin_x;
    int text_h = head + (e->text && *e->text ? 2 * lh : 0) + lh / 4;
    int scale = e->art && top + e->art_h * 2 + text_h <= pill_y - 8 ? 2 : 1; /* whole scales only */
    int pen = top; /* top of what comes next */
    if (e->art) {
        blit_art(px, g, (g->width - e->art_w * scale) / 2, pen, e->art, e->art_w, e->art_h, scale, t, e->art_invert);
        pen += e->art_h * scale + lh / 4;
    }
    if (e->title) pen = centred(f, BLK_P, STYLE_BOLD, e->title, pen + f->ascent[STYLE_BOLD], head, 1, px, g, t->fg)
                        - f->ascent[STYLE_BOLD];
    if (e->text && *e->text) centred(f, BLK_P, STYLE_ITALIC, e->text, pen + f->ascent[STYLE_ITALIC] + lh / 4, lh, 2, px, g,
                                     mix(t->bg, t->fg, 200));

    /* the progress pill: this run's decisions and score, then the good endings found; each score with a trophy */
    const uint32_t band = mix(t->bg, t->fg, 30), faint = mix(t->bg, t->fg, 90);
    const float r = pill_h / 4.0f;
    SHAPE(px, g, pill_x, pill_y, pill_x + pill_w, pill_y + pill_h, band,
          sd_box(x, y, pill_x, pill_y, pill_x + pill_w, pill_y + pill_h, r))
    const int in_x = pill_x + f->size, in_w = pill_w - 2 * f->size;
    const int row1 = pill_y + pill_h * 3 / 8, row2 = pill_y + pill_h * 3 / 4;
    const int ic = f->size * 4 / 5, gap = f->size / 4; /* the trophy after each score, the path's icons (one size: one cached mask) */
    int sw = e->score ? text_width(f, STYLE_BOLD, e->score, e->score + strlen(e->score)) + gap + ic : 0;
    uint32_t dot_on = e->outcome == EVENT_DEATH ? t->fg : t->accent;
    if (e->jumps) icon_row(px, g, in_x, row1, in_w - sw - f->size, e->jumps, e->dots, e->dots_on, ic, dot_on,
                           mix(t->bg, t->fg, 150), faint);
    else dot_row(px, g, in_x, row1, in_w - sw - f->size, e->dots, e->dots_on, f->size / 4, dot_on, faint);
    if (e->score) {
        draw_run(f, e->score, e->score + strlen(e->score), BLK_P, STYLE_BOLD, in_x + in_w - sw,
                 row1 + (f->ascent[STYLE_BOLD] - f->height[STYLE_BOLD] / 2), 0, px, g, t->fg);
        draw_icon(px, g, ICON_TROPHY, in_x + in_w - ic, row1 - ic / 2, ic, t->fg);
    }
    int ew = e->endings ? text_width(f, STYLE_REGULAR, e->endings, e->endings + strlen(e->endings)) + gap + ic : 0;
    dot_row(px, g, in_x, row2, in_w - ew - f->size, e->total, e->found * 256, f->size / 6, mix(t->bg, t->accent, 200),
            faint);
    if (e->endings) {
        draw_run(f, e->endings, e->endings + strlen(e->endings), BLK_P, STYLE_REGULAR, in_x + in_w - ew,
                 row2 + (f->ascent[STYLE_REGULAR] - f->height[STYLE_REGULAR] / 2), 0, px, g, mix(t->bg, t->fg, 190));
        draw_icon(px, g, ICON_TROPHY, in_x + in_w - ic, row2 - ic / 2, ic, mix(t->bg, t->fg, 190));
    }
}
