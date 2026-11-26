/**
 * @file renderer.h
 * @brief Book typography: fonts with a glyph cache, chapter layout into
 *        lines, and page composition into a CPU pixel buffer.
 *
 * A chapter is laid out once (when it is opened or the text settings change)
 * into a list of lines with their vertical positions. A page is the run of
 * lines that fits the page height from a top line, so scrolling by single
 * lines and turning whole pages use the same model. Pages are composed in
 * software (glyph alpha blended over the theme's background) and uploaded as
 * one texture per page turn: nothing is redrawn while the reader reads.
 *
 * A RendFonts set belongs to one thread: the background page counter opens
 * its own set (opening and closing fonts is serialised internally).
 */
#ifndef RENDERER_H
#define RENDERER_H

#include <stddef.h>
#include <stdint.h>

#include "book_loader.h"

/** A reading theme (themes/<name>.json). */
typedef struct {
    char     name[48];
    uint32_t bg, fg, accent; /**< 0xRRGGBB. */
} Theme;

/** Font set and glyph cache (one per thread). */
typedef struct RendFonts RendFonts;

/**
 * Where pictures (BLK_IMAGE) come from. Layout only asks for sizes (headers);
 * drawing asks for pixels, which the caller decodes and caches.
 */
typedef struct {
    void *ctx;
    /** Size of a picture, from the path in the Doc. @return 1 when known (else it is left out). */
    int (*size)(void *ctx, const char *src, size_t len, int *w, int *h);
    /** RGB565 pixels fitting w x h (*pw x *ph is what came back), or NULL. */
    const uint16_t *(*pixels)(void *ctx, const char *src, size_t len, int w, int h, int *pw, int *ph);
    /** A vector picture (src starts with RENDER_ART_SRC): colour indices 0..3 of its *cw x *ch canvas (vecart.h),
     *  or NULL. On entry *cw x *ch is the size wanted (0 x 0: the canvas as written); a picture in the
     *  text flow is drawn at its fitted size. *invert: a tonal picture (dark ink on paper) shown as a
     *  positive on dark themes. */
    const uint8_t *(*art)(void *ctx, const char *src, size_t len, int *cw, int *ch, int *invert);
} RendImages;

/** Picture source of a gamebook node's own vector picture ("art"), drawn in the theme's colours;
 *  "#art:<node>" is another node's (a plate placed with <img:node> in the text). */
#define RENDER_ART_SRC "#art"

/** Page geometry and spacing. */
typedef struct {
    int   width, height;     /**< Screen size. */
    int   margin_x, margin_y;
    float spacing;           /**< Line height as a multiple of the text size. */
    const RendImages *images; /**< Pictures, or NULL to leave them out. */
    int   art_paper;         /**< Dark themes: an inverted vector picture's paper, 0..256 from page to text colour. */
} PageGeom;

/** Line flags. */
enum { LINE_JUSTIFY = 1, LINE_CENTER = 2, LINE_BULLET = 4, LINE_RULE = 8, LINE_HEAD = 16, LINE_IMAGE = 32 };

/** One laid-out line. */
typedef struct {
    uint32_t off, end;   /**< Byte range in the Doc text. */
    int32_t  y;          /**< Top, in chapter coordinates. */
    uint16_t h;          /**< Height (advance to the next line, spacing included). */
    int16_t  x;          /**< Left edge inside the text column. */
    uint16_t width;      /**< Natural width. */
    uint16_t avail;      /**< Width available to this line (justification target); pictures: their height. */
    uint8_t  style;      /**< TextStyle at off. */
    uint8_t  flags;
    uint8_t  choice;     /**< Gamebook choice number + 1, or 0. */
    uint8_t  pad;
} Line;

/** A laid-out chapter. */
typedef struct {
    Line *lines;
    int   count, cap;
    int  *pages;         /**< First line of each page, paginated from the top. */
    int   page_count;
    int   page_h;        /**< Text column height. */
} Layout;

/**
 * @brief Open a font set.
 * @param files Regular, italic, bold, bold-italic font files; missing faces
 *              may be NULL (they're synthesised from the regular one).
 * @param size  Body text size in pixels.
 * @return The set, or NULL when the regular face can't be opened.
 */
RendFonts *rend_fonts_open(const char *const files[STYLE_COUNT], int size);

/** @brief Close a font set. NULL is fine. */
void rend_fonts_close(RendFonts *f);

/**
 * @brief Lay out a chapter.
 * @return 1 on success (out is replaced; free with layout_free()).
 */
int rend_layout(RendFonts *f, const Doc *doc, const PageGeom *g, Layout *out);

/** @brief Free a layout. */
void layout_free(Layout *l);

/** @brief The line containing a byte offset of the Doc. */
int layout_line_at(const Layout *l, uint32_t off);

/** @brief First line after the page that starts at top (== count at the end). */
int layout_page_end(const Layout *l, int top);

/** @brief Top line of the page before the one starting at top. */
int layout_page_back(const Layout *l, int top);

/** @brief Largest useful top line (the last page shown full). */
int layout_max_top(const Layout *l);

/** @brief Page number (0-based) a top line belongs to. */
int layout_page_of(const Layout *l, int top);

/** A gamebook choice's mark, drawn in front of it instead of a bullet (none: a small diamond). */
enum { MARK_NONE = 0, MARK_CROSS, MARK_SKULL, MARK_TORCH, MARK_SWORD, MARK_COUNT };

/** Bit or'ed into a choice's marks entry for rend_draw(): its "needs" aren't met, drawn dimmed, never highlighted. */
#define MARK_LOCKED 0x80

/** Other icons, after the marks: the score's trophy (MinUI's achievements trophy, as vectors). */
enum { ICON_TROPHY = MARK_COUNT, ICON_COUNT };

/**
 * @brief An icon's coverage mask (0..255), size x size, drawn once per size and cached
 *        (the last size asked for: one size at a time); for the UI's textures.
 * @param icon MARK_* or ICON_*.
 * @return The mask, or NULL when out of memory.
 */
const uint8_t *rend_icon_mask(int icon, int size);

/**
 * @brief Compose a page into a pixel buffer (0xAARRGGBB, opaque).
 * @param top        First line.
 * @param sel_choice Gamebook choice to highlight (0-based), or -1.
 * @param marks      Gamebook: each choice's MARK_* (CYOA_MAX_CHOICES entries), | MARK_LOCKED for a choice
 *                   the reader can't take yet; or NULL.
 * @param px         Buffer of g->width x g->height pixels.
 */
void rend_draw(RendFonts *f, const Doc *doc, const Layout *l, int top, const Theme *t, int sel_choice,
               const uint8_t *marks, const PageGeom *g, uint32_t *px);

/** A gamebook event screen: its picture and title over the run's progress pill. */
typedef struct {
    const uint8_t *art;      /**< Colour indices of the picture (vecart.h), or NULL. */
    int  art_w, art_h, art_invert;
    const char *title;       /**< Large, centred. */
    const char *text;        /**< A short line under it (italic, up to two lines), or NULL. */
    int  outcome;            /**< EVENT_DEATH / EVENT_VICTORY / EVENT_NONE: the dots' colour. */
    int  dots;               /**< Decisions taken in this run: one dot each. */
    int  dots_on;            /**< How many are filled now, in 1/256 (the animation grows the last one). */
    const char *score;       /**< This run's score as shown now ("120"). */
    int  found, total;       /**< Good endings found / in the book: shaded dots on the second row. */
    const char *endings;     /**< Second row's text ("2 / 6  ·  560"). */
    const uint8_t *jumps;    /**< One icon per dot, the MARK_* of each choice taken (the run's path), or NULL: dots. */
} RendEvent;

/** @brief Compose an event screen into a pixel buffer (see rend_draw). */
void rend_event(RendFonts *f, const Theme *t, const PageGeom *g, const RendEvent *e, uint32_t *px);

#endif /* RENDERER_H */
