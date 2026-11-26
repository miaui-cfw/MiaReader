/**
 * @file ui_menu.h
 * @brief MinUI-style screens on an SDL_Renderer: the library list, the in-book
 *        menu and table of contents over the dimmed page, messages, a yes/no
 *        box and the page-number pill.
 *
 * Metrics and colours are MinUI's at 2x (workspace/src/common/defines.h):
 * black ground, white text, white selection pills with black text, #262626
 * button-hint pills. Text textures are cached; nothing is redrawn unless the
 * caller asks.
 */
#ifndef UI_MENU_H
#define UI_MENU_H

#include <SDL.h>
#include <stdint.h>

#define SCREEN_W 640
#define SCREEN_H 480

/** At the end of a list value or a progress text: drawn as a trophy (a gamebook's score). */
#define UI_TROPHY "\x01"

/** A MinUI list (the library). */
typedef struct {
    const char *const *items;   /**< Row labels. */
    const char *const *values;  /**< Grey text at the right of each row ("37%"; UI_TROPHY at the end: a trophy), entries may be NULL; or NULL. */
    int         count;
    int         selected;
    const char *hints_left[5];  /**< button, label, ..., NULL */
    const char *hints[9];
    const char *title;          /**< Title pill at the top left (library section / folder), or NULL. */
} ListView;

#define MENU_MAX 64

/** A gamebook's progress, at the bottom left of its contents: this run's path over the endings found. */
typedef struct {
    const uint8_t *jumps;  /**< This run's decisions in order: the MARK_* of each choice taken (renderer.h icons). */
    int         jump_count;
    int         found;     /**< Victory endings found: white dots... */
    int         total;     /**< ...of the book's victory endings (the rest hollow). */
    const char *endings;   /**< Endings found and the full score ("1/6 · 140" UI_TROPHY). */
    const char *items;     /**< The items this run holds ("Carrying: lantern, key"), a line over the box; or NULL. */
} UiProgress;

/** An options-style list over the dimmed page (in-book menu, contents). */
typedef struct {
    const char *title;            /**< Badge at the top (book title). */
    const char *labels[MENU_MAX];
    const char *values[MENU_MAX]; /**< Right-aligned value, or NULL. */
    uint8_t     indent[MENU_MAX]; /**< Nesting level (contents). */
    uint8_t     dim[MENU_MAX];    /**< Grey label (chapters before the current one... unused = 0). */
    int         count;
    int         selected;
    const char *hints[9];
    int         opaque;           /**< Black screen instead of dimming the page (Options from the main menu). */
    const UiProgress *progress;   /**< A gamebook's contents: its progress box at the bottom left, or NULL. */
} MenuView;

/** The pause menu (MENU while reading): MinUI list rows over the dimmed page. */
typedef struct {
    const char *title;          /**< Book title, badge at the top left. */
    const char *badge;          /**< Format ("EPUB"), badge at the top right. */
    const char *items[8];
    int         count;
    int         selected;
    const char *hints[9];
} PauseView;

/**
 * @brief Load the UI font.
 * @return 1 on success.
 */
int ui_init(SDL_Renderer *r, const char *font_path);

/** @brief Free textures and fonts. */
void ui_quit(void);

/** @brief Clear to black. */
void ui_clear(void);

/** @brief Darken the screen with black at alpha 0..255. */
void ui_dim(int alpha);

/** @brief The library list (MinUI's main list). */
void ui_draw_list(const ListView *v);

/** @brief An options list over the current picture, dimmed first. */
void ui_draw_menu(const MenuView *v);

/** @brief The main menu: a MinUI list with the logo and the name on the right. */
void ui_draw_main(const ListView *v);

/** @brief The pause menu over the dimmed page. */
void ui_draw_pause(const PauseView *v);

/**
 * @brief The page selector over the dimmed page: a title pill and a big value
 *        ("‹ 114 / 320 ›") in a box, with the hints.
 */
void ui_draw_goto(const char *title, const char *value, const char *const *hints);

/** @brief A centred message on black (lines split at '\n'). */
void ui_draw_message(const char *msg);

/** @brief A yes/no box over the dimmed screen, with hints; the message may hold two lines (a newline). */
void ui_draw_confirm(const char *title, const char *message, const char *const *hints);

/**
 * @brief The page-number pill at the bottom centre, in the page's colours.
 * @param text   "114 / 320".
 * @param offset Pixels below its resting place (animation; 0 = shown).
 * @param bg     Page background 0xRRGGBB.
 * @param fg     Page text colour 0xRRGGBB.
 */
void ui_draw_page_pill(const char *text, int offset, uint32_t bg, uint32_t fg);

/** @brief Height of the page pill plus its margin (how far it slides). */
int ui_page_pill_travel(void);

#endif /* UI_MENU_H */
