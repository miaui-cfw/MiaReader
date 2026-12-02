/**
 * @file ui_menu.c
 * @brief MinUI-style drawing (see ui_menu.h). The widgets follow MinUI's
 *        GFX_blitPill / GFX_blitButtonGroup / list rendering and minarch's
 *        options list, as in NekoChess's ui.c.
 */
#define _POSIX_C_SOURCE 200809L
#include "ui_menu.h"
#include "logo_data.h"
#include "renderer.h"

#include <SDL_ttf.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PADDING        20
#define PILL           60
#define BUTTON         40
#define BUTTON_MARGIN  10
#define BUTTON_PADDING 24
#define OPTION_PADDING 16
#define OPTION_ROW     40
#define PAGE_PILL      34   /**< Height of the page-number pill. */
#define PAGE_PILL_GAP  10   /**< Its distance from the bottom edge. */

/** Fonts, MinUI sizes at 2x. */
typedef enum { FONT_LARGE = 0, FONT_MEDIUM, FONT_SMALL, FONT_TINY, FONT_COUNT } UiFont;

static const SDL_Color C_WHITE     = { 0xFF, 0xFF, 0xFF, 0xFF };
static const SDL_Color C_BLACK     = { 0x00, 0x00, 0x00, 0xFF };
static const SDL_Color C_GRAY      = { 0x99, 0x99, 0x99, 0xFF }; /* button letters, secondary text */
static const SDL_Color C_DARK_PILL = { 0x26, 0x26, 0x26, 0xFF }; /* hint groups, option rows */
static const SDL_Color C_BADGE     = { 0x22, 0x22, 0x22, 0xFF }; /* containers */

static SDL_Renderer *ren;
static TTF_Font     *fonts[FONT_COUNT];
static SDL_Texture  *logo_tex;  /**< Main menu logo (decoded from logo_data.h). */
static const int     font_px[FONT_COUNT] = { 32, 28, 24, 20 };

/* ------------------------------------------------------------------ */
/* basic drawing                                                       */
/* ------------------------------------------------------------------ */

/** @brief Fill a rectangle. */
static void fill_rect(int x, int y, int w, int h, SDL_Color c) {
    if (w <= 0 || h <= 0) return;
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(ren, &(SDL_Rect){ x, y, w, h });
}

#define DISC_SLOTS 8
static struct { int d; SDL_Texture *tex; } discs[DISC_SLOTS];

/**
 * @brief A white anti-aliased disc d pixels wide (4x4 supersampled), made on first use.
 */
static SDL_Texture *disc_tex(int d) {
    for (int i = 0; i < DISC_SLOTS; i++)
        if (discs[i].tex && discs[i].d == d) return discs[i].tex;
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, d, d, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return NULL;
    float r = d * 0.5f;
    for (int y = 0; y < d; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)s->pixels + y * s->pitch);
        for (int x = 0; x < d; x++) {
            int cov = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    float px = x + (sx + 0.5f) / 4.0f - r, py = y + (sy + 0.5f) / 4.0f - r;
                    cov += px * px + py * py < r * r;
                }
            row[x] = ((uint32_t)(cov * 255 / 16) << 24) | 0xFFFFFF;
        }
    }
    SDL_Texture *t = SDL_CreateTextureFromSurface(ren, s);
    SDL_FreeSurface(s);
    if (!t) return NULL;
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    for (int i = 0; i < DISC_SLOTS; i++)
        if (!discs[i].tex) { discs[i].d = d; discs[i].tex = t; return t; }
    return t; /* never happens with the few sizes used */
}

/** @brief Draw part of a white texture tinted with a colour. */
static void tinted(SDL_Texture *t, const SDL_Rect *src, const SDL_Rect *dst, SDL_Color c) {
    if (!t) return;
    SDL_SetTextureColorMod(t, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(t, c.a);
    SDL_RenderCopy(ren, t, src, dst);
}

/** @brief A disc centred at (cx, cy). */
static void disc(int cx, int cy, int d, SDL_Color c) {
    tinted(disc_tex(d), NULL, &(SDL_Rect){ cx - d / 2, cy - d / 2, d, d }, c);
}

/** @brief A MinUI pill: two half discs and a fill between (GFX_blitPillColor). */
static void pill(int x, int y, int w, int h, SDL_Color c) {
    SDL_Texture *t = disc_tex(h);
    int r = h / 2, r2 = h - r;
    if (w < h) w = h;
    tinted(t, &(SDL_Rect){ 0, 0, r, h }, &(SDL_Rect){ x, y, r, h }, c);
    fill_rect(x + r, y, w - h, h, c);
    tinted(t, &(SDL_Rect){ r, 0, r2, h }, &(SDL_Rect){ x + w - r2, y, r2, h }, c);
}

/* ------------------------------------------------------------------ */
/* text (white textures, tinted when drawn; cached by font + string)    */
/* ------------------------------------------------------------------ */

#define TEXT_SLOTS 256
typedef struct {
    uint32_t     hash;
    int          font;
    char        *str;
    SDL_Texture *tex;
    int          w, h;
} TextEntry;
static TextEntry text_cache[TEXT_SLOTS];
static int       text_used;

/** @brief Drop every cached text texture. */
static void flush_text(void) {
    for (int i = 0; i < TEXT_SLOTS; i++) {
        if (text_cache[i].tex) SDL_DestroyTexture(text_cache[i].tex);
        free(text_cache[i].str);
    }
    memset(text_cache, 0, sizeof(text_cache));
    text_used = 0;
}

/** @brief FNV-1a of a string and a font. */
static uint32_t text_hash(int font, const char *s) {
    uint32_t h = 2166136261u ^ (uint32_t)font;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

/**
 * @brief The cached texture of a string (rendered on first use).
 * @return Entry, or NULL for an empty string.
 */
static TextEntry *text_get(UiFont font, const char *s) {
    if (!s || !*s || !fonts[font]) return NULL;
    uint32_t h = text_hash((int)font, s);
    int slot = (int)(h & (TEXT_SLOTS - 1));
    for (int n = 0; n < TEXT_SLOTS; n++, slot = (slot + 1) & (TEXT_SLOTS - 1)) {
        TextEntry *e = &text_cache[slot];
        if (!e->tex) break;
        if (e->hash == h && e->font == (int)font && !strcmp(e->str, s)) return e;
    }
    if (text_used >= TEXT_SLOTS * 3 / 4) { /* a long library scrolled through: start over */
        flush_text();
        slot = (int)(h & (TEXT_SLOTS - 1));
    }
    SDL_Surface *surf = TTF_RenderUTF8_Blended(fonts[font], s, C_WHITE);
    if (!surf) return NULL;
    SDL_Texture *t = SDL_CreateTextureFromSurface(ren, surf);
    int w = surf->w, hh = surf->h;
    SDL_FreeSurface(surf);
    if (!t) return NULL;
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    while (text_cache[slot].tex) slot = (slot + 1) & (TEXT_SLOTS - 1);
    TextEntry *e = &text_cache[slot];
    *e = (TextEntry){ h, (int)font, strdup(s), t, w, hh };
    text_used++;
    return e;
}

/** @brief Width of a string. */
static int text_w(UiFont font, const char *s) {
    TextEntry *e = text_get(font, s);
    return e ? e->w : 0;
}

/** @brief Draw a string vertically centred on cy. @return Its width. */
static int text_vc(UiFont font, const char *s, int x, int cy, SDL_Color c) {
    TextEntry *e = text_get(font, s);
    if (!e) return 0;
    tinted(e->tex, NULL, &(SDL_Rect){ x, cy - e->h / 2, e->w, e->h }, c);
    return e->w;
}

/**
 * @brief An icon (renderer.h: MARK_* or ICON_TROPHY) as a white texture, made once and kept
 *        (all at one size: a new size remakes them).
 */
static SDL_Texture *icon_tex(int icon, int size) {
    static SDL_Texture *tex[ICON_COUNT];
    static int tex_size;
    if (icon < 0 || icon >= ICON_COUNT) return NULL;
    if (tex_size != size) {
        for (int i = 0; i < ICON_COUNT; i++) {
            if (tex[i]) SDL_DestroyTexture(tex[i]);
            tex[i] = NULL;
        }
        tex_size = size;
    }
    if (tex[icon]) return tex[icon];
    const uint8_t *m = rend_icon_mask(icon, size);
    SDL_Surface *surf = m ? SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ARGB8888) : NULL;
    if (!surf) return NULL;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++)
            ((uint32_t *)((uint8_t *)surf->pixels + y * surf->pitch))[x] = (uint32_t)m[y * size + x] << 24 | 0xFFFFFFu;
    tex[icon] = SDL_CreateTextureFromSurface(ren, surf);
    SDL_FreeSurface(surf);
    if (tex[icon]) SDL_SetTextureBlendMode(tex[icon], SDL_BLENDMODE_BLEND);
    return tex[icon];
}

/**
 * @brief A value's text without a trailing UI_TROPHY.
 * @param buf Room for the copy.
 * @return 1 when it ended with a trophy.
 */
static int value_text(const char *s, char *buf, size_t size) {
    size_t len = strlen(s);
    int trophy = len && s[len - 1] == UI_TROPHY[0];
    snprintf(buf, size, "%.*s", (int)(len - (size_t)trophy), s);
    return trophy;
}

/** @brief Width of a value: its text, and the trophy after it when it ends with UI_TROPHY. */
static int value_w(UiFont font, const char *s) {
    char buf[256];
    int trophy = value_text(s, buf, sizeof(buf));
    return text_w(font, buf) + (trophy ? font_px[font] / 4 + font_px[font] : 0);
}

/** @brief Draw a value vertically centred on cy: its text, then the trophy when it ends with UI_TROPHY. */
static void value_vc(UiFont font, const char *s, int x, int cy, SDL_Color c) {
    char buf[256];
    int trophy = value_text(s, buf, sizeof(buf)), ic = font_px[font];
    x += text_vc(font, buf, x, cy, c);
    SDL_Texture *t = trophy ? icon_tex(ICON_TROPHY, ic) : NULL;
    if (t) tinted(t, NULL, &(SDL_Rect){ x + ic / 4, cy - ic / 2 - 1, ic, ic }, c);
}

/**
 * @brief Fit a string into max_w pixels, ending it with "…" if it must be cut
 *        (cut at a UTF-8 character boundary).
 */
static const char *fit(UiFont font, const char *s, int max_w, char *buf, size_t size) {
    if (!s || text_w(font, s) <= max_w) return s;
    size_t len = strlen(s);
    if (len + 4 > size) len = size - 4;
    while (len > 0) {
        while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80) len--; /* not inside a character */
        snprintf(buf, size, "%.*s…", (int)len, s);
        if (text_w(font, buf) <= max_w) return buf;
        len--;
    }
    return "…";
}

/* ------------------------------------------------------------------ */
/* init                                                                 */
/* ------------------------------------------------------------------ */

/** @brief Decode the embedded run-length encoded grey logo into a texture. */
static SDL_Texture *logo_texture(void) {
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, LOGO_W, LOGO_H, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return NULL;
    int x = 0, y = 0;
    for (size_t i = 0; i + 1 < sizeof(logo_rle) && y < LOGO_H; i += 2) {
        uint32_t g = logo_rle[i + 1], px = 0xFF000000u | (g << 16) | (g << 8) | g;
        for (int n = 0; n < logo_rle[i] && y < LOGO_H; n++) {
            ((uint32_t *)((uint8_t *)s->pixels + y * s->pitch))[x] = px;
            if (++x == LOGO_W) { x = 0; y++; }
        }
    }
    SDL_Texture *t = SDL_CreateTextureFromSurface(ren, s);
    SDL_FreeSurface(s);
    return t;
}

int ui_init(SDL_Renderer *r, const char *font_path) {
    ren = r;
    logo_tex = logo_texture();
    for (int i = 0; i < FONT_COUNT; i++) {
        fonts[i] = TTF_OpenFont(font_path, font_px[i]);
        if (!fonts[i]) {
            SDL_Log("ui: %s: %s", font_path, TTF_GetError());
            return 0;
        }
    }
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    return 1;
}

void ui_quit(void) {
    flush_text();
    if (logo_tex) SDL_DestroyTexture(logo_tex);
    logo_tex = NULL;
    for (int i = 0; i < DISC_SLOTS; i++)
        if (discs[i].tex) SDL_DestroyTexture(discs[i].tex);
    memset(discs, 0, sizeof(discs));
    for (int i = 0; i < FONT_COUNT; i++)
        if (fonts[i]) TTF_CloseFont(fonts[i]);
    memset(fonts, 0, sizeof(fonts));
}

void ui_clear(void) {
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
}

void ui_dim(int alpha) { fill_rect(0, 0, SCREEN_W, SCREEN_H, (SDL_Color){ 0, 0, 0, (Uint8)alpha }); }

/* ------------------------------------------------------------------ */
/* MinUI widgets                                                        */
/* ------------------------------------------------------------------ */

/** @brief Width of one button + label hint (GFX_getButtonWidth). */
static int button_width(const char *button, const char *label) {
    int w = strlen(button) == 1 ? BUTTON : BUTTON / 2 + text_w(FONT_TINY, button);
    return w + BUTTON_MARGIN + text_w(FONT_SMALL, label) + BUTTON_MARGIN;
}

/**
 * @brief One button + label (GFX_blitButton): a white disc with a grey letter,
 *        or a white pill for multi-letter buttons, then the white label.
 */
static void button(const char *button, const char *label, int x, int y) {
    int ox;
    if (strlen(button) == 1) {
        disc(x + BUTTON / 2, y + BUTTON / 2, BUTTON, C_WHITE);
        TextEntry *e = text_get(FONT_MEDIUM, button);
        if (e) tinted(e->tex, NULL, &(SDL_Rect){ x + (BUTTON - e->w) / 2, y + (BUTTON - e->h) / 2, e->w, e->h }, C_GRAY);
        ox = BUTTON;
    } else {
        int tw = text_w(FONT_TINY, button);
        pill(x, y, BUTTON / 2 + tw, BUTTON, C_WHITE);
        text_vc(FONT_TINY, button, x + BUTTON / 4, y + BUTTON / 2, C_GRAY);
        ox = BUTTON / 2 + tw;
    }
    text_vc(FONT_SMALL, label, x + ox + BUTTON_MARGIN, y + BUTTON / 2, C_WHITE);
}

/**
 * @brief A group of button hints in one dark pill at the bottom (GFX_blitButtonGroup).
 * @param pairs       button, label, ..., NULL.
 * @param align_right Anchor to the right edge.
 */
static void button_group(const char *const *pairs, int align_right) {
    if (!pairs || !pairs[0]) return;
    int widths[4], n = 0, total = BUTTON_MARGIN;
    for (; n < 4 && pairs[2 * n]; n++) {
        widths[n] = button_width(pairs[2 * n], pairs[2 * n + 1]);
        total += widths[n] + BUTTON_MARGIN;
    }
    int x = align_right ? SCREEN_W - PADDING - total : PADDING;
    int y = SCREEN_H - PADDING - PILL;
    pill(x, y, total, PILL, C_DARK_PILL);
    x += BUTTON_MARGIN;
    for (int i = 0; i < n; i++) {
        button(pairs[2 * i], pairs[2 * i + 1], x, y + BUTTON_MARGIN);
        x += widths[i] + BUTTON_MARGIN;
    }
}

/** @brief Width of button_group()'s pill for these hints (0 when there are none). */
static int group_width(const char *const *pairs) {
    int total = BUTTON_MARGIN, n = 0;
    for (; pairs && n < 4 && pairs[2 * n]; n++) total += button_width(pairs[2 * n], pairs[2 * n + 1]) + BUTTON_MARGIN;
    return n ? total : 0;
}

/**
 * @brief A row of small dots: the first on ones white, the others hollow grey
 *        rings; closer together when they don't fit (the event pill's dot row).
 * @param x, cy Left edge and centre line.
 * @param w     Width they may take.
 */
static void dot_row(int x, int cy, int w, int count, int on) {
    const int d = 10;
    if (count < 1 || w < d) return;
    if (count > (w - d) / 3 + 1) count = (w - d) / 3 + 1; /* a book of many endings: as many as fit */
    float step = count > 1 ? (float)(w - d) / (float)(count - 1) : 0;
    if (step > 14) step = 14;
    for (int i = 0; i < count; i++) {
        int cx = x + d / 2 + (int)(i * step + 0.5f);
        if (i < on) disc(cx, cy, d, C_WHITE);
        else {
            disc(cx, cy, d, C_GRAY);
            disc(cx, cy, d - 4, C_DARK_PILL);
        }
    }
}

/**
 * @brief A gamebook's progress box in the hint row's height, from the left edge
 *        to the hints: this run's path (an icon per decision, the newest that fit)
 *        over the endings found and the full score.
 * @param right Where the box ends.
 */
static void progress_box(const UiProgress *p, int right) {
    int x = PADDING, y = SCREEN_H - PADDING - PILL, w = right - x;
    if (w < PILL * 2) return;
    pill(x, y, w, PILL, C_DARK_PILL);
    int in = x + BUTTON_PADDING, iw = w - BUTTON_PADDING * 2, top = y + PILL / 2 - 12, bottom = y + PILL / 2 + 12;
    const int ic = font_px[FONT_TINY], step = ic + 3; /* the path: marked choices white, plain ones grey */
    int fit_n = (iw + 3) / step, first = p->jump_count > fit_n ? p->jump_count - fit_n : 0;
    for (int i = first; i < p->jump_count; i++) {
        SDL_Texture *t = icon_tex(p->jumps[i], ic);
        if (t) tinted(t, NULL, &(SDL_Rect){ in + (i - first) * step, top - ic / 2, ic, ic },
                      p->jumps[i] ? C_WHITE : C_GRAY);
    }
    int ew = value_w(FONT_TINY, p->endings);
    value_vc(FONT_TINY, p->endings, in + iw - ew, bottom, C_GRAY);
    dot_row(in, bottom, iw - ew - BUTTON_MARGIN, p->total, p->found);
}

/**
 * @brief MinUI list rows: a white pill behind the selected row, large text, an
 *        optional grey value at the right; scrolls to keep the selection in view.
 * @param y0    Top of the first row.
 * @param right Right edge of the rows.
 */
static void list_rows(const ListView *v, int y0, int right) {
    int visible = (SCREEN_H - PADDING - PILL - y0) / PILL, first = 0;
    if (v->selected >= visible) first = v->selected - visible + 1;
    if (v->count > visible && v->selected > first + visible / 2 && first + visible < v->count) first++;
    for (int i = first; i < v->count && i < first + visible; i++) {
        int y = y0 + (i - first) * PILL;
        const char *val = v->values ? v->values[i] : NULL;
        int vw = val ? value_w(FONT_TINY, val) + BUTTON_PADDING : 0;
        char buf[512];
        const char *label = fit(FONT_LARGE, v->items[i], right - PADDING - BUTTON_PADDING * 2 - vw, buf, sizeof(buf));
        SDL_Color tc = C_WHITE;
        if (i == v->selected) {
            pill(PADDING, y, text_w(FONT_LARGE, label) + BUTTON_PADDING * 2, PILL, C_WHITE);
            tc = C_BLACK;
        }
        text_vc(FONT_LARGE, label, PADDING + BUTTON_PADDING, y + PILL / 2, tc);
        if (val) value_vc(FONT_TINY, val, right - vw + BUTTON_PADDING / 2, y + PILL / 2, C_GRAY);
    }
}

void ui_draw_main(const ListView *v) {
    ui_clear();
    list_rows(v, PADDING, SCREEN_W - PADDING);
    /* the right side: the logo and the name, as NekoChess (a MinUI thumbnail) */
    int cx = SCREEN_W - PADDING - 30 - LOGO_W / 2;
    const int ly = 70;
    int widest = 0; /* a long row (Spanish labels) nudges the logo right, never past the margin */
    for (int i = 0; i < v->count; i++) {
        int w = PADDING + text_w(FONT_LARGE, v->items[i]) + BUTTON_PADDING * 2;
        if (w > widest) widest = w;
    }
    if (widest + 12 > cx - LOGO_W / 2) cx = widest + 12 + LOGO_W / 2;
    if (cx > SCREEN_W - PADDING - LOGO_W / 2) cx = SCREEN_W - PADDING - LOGO_W / 2;
    if (logo_tex) SDL_RenderCopy(ren, logo_tex, NULL, &(SDL_Rect){ cx - LOGO_W / 2, ly, LOGO_W, LOGO_H });
    int tw = text_w(FONT_LARGE, "NekoReader");
    text_vc(FONT_LARGE, "NekoReader", cx - tw / 2, ly + LOGO_H + 8 + 16, C_WHITE);
    button_group(v->hints_left, 0);
    button_group(v->hints, 1);
}

void ui_draw_pause(const PauseView *v) {
    ui_dim(200);
    char buf[512];
    int bw = 0;
    if (v->badge) { /* the format, top right */
        bw = text_w(FONT_SMALL, v->badge) + BUTTON_PADDING * 2;
        pill(SCREEN_W - PADDING - bw, PADDING, bw, BUTTON, C_BADGE);
        text_vc(FONT_SMALL, v->badge, SCREEN_W - PADDING - bw + BUTTON_PADDING, PADDING + BUTTON / 2, C_WHITE);
    }
    if (v->title) {
        const char *t = fit(FONT_SMALL, v->title, SCREEN_W - PADDING * 3 - bw - BUTTON_PADDING * 2, buf, sizeof(buf));
        pill(PADDING, PADDING, text_w(FONT_SMALL, t) + BUTTON_PADDING * 2, BUTTON, C_BADGE);
        text_vc(FONT_SMALL, t, PADDING + BUTTON_PADDING, PADDING + BUTTON / 2, C_WHITE);
    }
    ListView l = { v->items, NULL, v->count, v->selected, { NULL }, { NULL }, NULL };
    list_rows(&l, PADDING + BUTTON + BUTTON_MARGIN * 2, SCREEN_W - PADDING);
    button_group(v->hints, 1);
}

void ui_draw_goto(const char *title, const char *value, const char *const *hints) {
    ui_dim(200);
    int bw = SCREEN_W - PADDING * 6, bh = 150, bx = (SCREEN_W - bw) / 2, by = (SCREEN_H - bh) / 2 - 20;
    fill_rect(bx + 12, by, bw - 24, bh, C_BADGE);
    fill_rect(bx, by + 12, bw, bh - 24, C_BADGE);
    for (int c = 0; c < 4; c++)
        disc(c & 1 ? bx + bw - 12 : bx + 12, c & 2 ? by + bh - 12 : by + 12, 24, C_BADGE);
    int tw = text_w(FONT_SMALL, title);
    pill((SCREEN_W - tw) / 2 - BUTTON_PADDING, by + 20, tw + BUTTON_PADDING * 2, BUTTON, C_WHITE);
    text_vc(FONT_SMALL, title, (SCREEN_W - tw) / 2, by + 20 + BUTTON / 2, C_BLACK);
    text_vc(FONT_LARGE, value, (SCREEN_W - text_w(FONT_LARGE, value)) / 2, by + 105, C_WHITE);
    button_group(hints, 1);
}

/** @brief A title pill at the top left (NekoBit / Quick Menu title style). @return The y where content starts. */
static int title_pill(const char *title) {
    char buf[512];
    const char *t = fit(FONT_SMALL, title, SCREEN_W - PADDING * 2 - BUTTON_PADDING * 2, buf, sizeof(buf));
    pill(PADDING, PADDING, text_w(FONT_SMALL, t) + BUTTON_PADDING * 2, BUTTON, C_BADGE);
    text_vc(FONT_SMALL, t, PADDING + BUTTON_PADDING, PADDING + BUTTON / 2, C_WHITE);
    return PADDING + BUTTON + BUTTON_MARGIN * 2;
}

void ui_draw_list(const ListView *v) {
    ui_clear();
    list_rows(v, v->title ? title_pill(v->title) : PADDING, SCREEN_W - PADDING);
    button_group(v->hints_left, 0);
    button_group(v->hints, 1);
}

void ui_draw_menu(const MenuView *v) {
    if (v->opaque) ui_clear();
    else ui_dim(200); /* one even dim over the page, as minarch's menu */
    char buf[512];
    int top = PADDING;
    if (v->title) {
        const char *t = fit(FONT_SMALL, v->title, SCREEN_W - PADDING * 2 - BUTTON_PADDING * 2, buf, sizeof(buf));
        int tw = text_w(FONT_SMALL, t);
        pill(PADDING, PADDING, tw + BUTTON_PADDING * 2, BUTTON, C_BADGE);
        text_vc(FONT_SMALL, t, PADDING + BUTTON_PADDING, PADDING + BUTTON / 2, C_WHITE);
        top = PADDING + BUTTON + BUTTON_MARGIN * 2;
    }
    const int ox = PADDING, mw = SCREEN_W - PADDING * 2;
    int bottom = SCREEN_H - PADDING - PILL - BUTTON_MARGIN;
    if (v->progress && v->progress->items) { /* a gamebook's items: a pill over the progress box */
        const char *t = fit(FONT_TINY, v->progress->items, mw - BUTTON_PADDING * 2, buf, sizeof(buf));
        bottom -= BUTTON + BUTTON_MARGIN;
        pill(ox, bottom + BUTTON_MARGIN, text_w(FONT_TINY, t) + BUTTON_PADDING * 2, BUTTON, C_DARK_PILL);
        text_vc(FONT_TINY, t, ox + BUTTON_PADDING, bottom + BUTTON_MARGIN + BUTTON / 2, C_WHITE);
    }
    int visible = (bottom - top) / OPTION_ROW, first = 0;
    if (visible < 1) visible = 1;
    if (v->selected >= visible) first = v->selected - visible + 1;
    if (v->count > visible && v->selected > first + visible / 2 && first + visible < v->count) first++;
    if (v->count > visible) { /* a scroll bar on the right edge */
        int track = visible * OPTION_ROW, bar = track * visible / v->count;
        fill_rect(SCREEN_W - 6, top + (track - bar) * first / (v->count - visible), 3, bar, C_GRAY);
    }
    for (int i = first; i < v->count && i < first + visible; i++) {
        int y = top + (i - first) * OPTION_ROW;
        int vw = v->values[i] ? text_w(FONT_TINY, v->values[i]) : 0;
        int lx = ox + OPTION_PADDING + v->indent[i] * 20;
        const char *label = fit(FONT_SMALL, v->labels[i], mw - (lx - ox) - vw - OPTION_PADDING * 3, buf, sizeof(buf));
        SDL_Color tc = v->dim[i] ? C_GRAY : C_WHITE;
        if (i == v->selected) {
            pill(ox, y, mw, OPTION_ROW, C_DARK_PILL);
            pill(lx - OPTION_PADDING, y, text_w(FONT_SMALL, label) + OPTION_PADDING * 2, OPTION_ROW, C_WHITE);
            tc = C_BLACK;
        }
        text_vc(FONT_SMALL, label, lx, y + OPTION_ROW / 2, tc);
        if (v->values[i]) text_vc(FONT_TINY, v->values[i], ox + mw - vw - OPTION_PADDING, y + OPTION_ROW / 2, C_WHITE);
    }
    button_group(v->hints, 1);
    if (v->progress) progress_box(v->progress, SCREEN_W - PADDING - group_width(v->hints) - BUTTON_MARGIN);
}

void ui_draw_message(const char *msg) {
    ui_clear();
    char lines[6][256];
    int n = 0;
    for (const char *p = msg; p && *p && n < 6;) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        snprintf(lines[n++], sizeof(lines[0]), "%.*s", (int)len, p);
        p += len + (e ? 1 : 0);
    }
    int lh = 40, y = (SCREEN_H - n * lh) / 2 + lh / 2;
    for (int i = 0; i < n; i++) {
        char buf[256];
        const char *t = fit(i ? FONT_SMALL : FONT_LARGE, lines[i], SCREEN_W - PADDING * 2, buf, sizeof(buf));
        UiFont f = i ? FONT_SMALL : FONT_LARGE;
        text_vc(f, t, (SCREEN_W - text_w(f, t)) / 2, y + i * lh, i ? C_GRAY : C_WHITE);
    }
}

void ui_draw_confirm(const char *title, const char *message, const char *const *hints) {
    ui_dim(200);
    int bw = SCREEN_W - PADDING * 4, bh = 150, bx = (SCREEN_W - bw) / 2, by = (SCREEN_H - bh) / 2 - 20;
    fill_rect(bx + 12, by, bw - 24, bh, C_BADGE);
    fill_rect(bx, by + 12, bw, bh - 24, C_BADGE);
    for (int c = 0; c < 4; c++)
        disc(c & 1 ? bx + bw - 12 : bx + 12, c & 2 ? by + bh - 12 : by + 12, 24, C_BADGE);
    int tw = text_w(FONT_SMALL, title);
    pill((SCREEN_W - tw) / 2 - BUTTON_PADDING, by + 20, tw + BUTTON_PADDING * 2, BUTTON, C_WHITE);
    text_vc(FONT_SMALL, title, (SCREEN_W - tw) / 2, by + 20 + BUTTON / 2, C_BLACK);
    char line[256], buf[256];
    const char *nl = strchr(message, '\n'); /* up to two lines */
    for (int i = 0; i < (nl ? 2 : 1); i++) {
        snprintf(line, sizeof(line), "%.*s", i ? 255 : nl ? (int)(nl - message) : 255, i ? nl + 1 : message);
        const char *m = fit(FONT_SMALL, line, bw - 40, buf, sizeof(buf));
        text_vc(FONT_SMALL, m, (SCREEN_W - text_w(FONT_SMALL, m)) / 2, nl ? by + 88 + i * 30 : by + 105, C_WHITE);
    }
    button_group(hints, 1);
}

int ui_page_pill_travel(void) { return PAGE_PILL + PAGE_PILL_GAP + 2; }

void ui_draw_page_pill(const char *text, int offset, uint32_t bg, uint32_t fg) {
    TextEntry *e = text_get(FONT_TINY, text);
    if (!e) return;
    /* the page's own colours: a band a little towards the text colour, the number in the text colour */
    SDL_Color band = { (Uint8)(((bg >> 16 & 0xFF) * 200 + (fg >> 16 & 0xFF) * 56) >> 8),
                       (Uint8)(((bg >> 8 & 0xFF) * 200 + (fg >> 8 & 0xFF) * 56) >> 8),
                       (Uint8)(((bg & 0xFF) * 200 + (fg & 0xFF) * 56) >> 8), 0xFF };
    SDL_Color ink = { (Uint8)(fg >> 16), (Uint8)(fg >> 8), (Uint8)fg, 0xFF };
    int w = e->w + 32, x = (SCREEN_W - w) / 2, y = SCREEN_H - PAGE_PILL_GAP - PAGE_PILL + offset;
    pill(x, y, w, PAGE_PILL, band);
    tinted(e->tex, NULL, &(SDL_Rect){ x + 16, y + (PAGE_PILL - e->h) / 2, e->w, e->h }, ink);
}
