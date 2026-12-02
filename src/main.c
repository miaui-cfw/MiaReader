/**
 * @file main.c
 * @brief NekoReader: library, reader, in-book menu and contents, settings,
 *        reading positions, the background page counter, input and the main loop.
 *
 * Battery: the loop only redraws when something changed. While a page is
 * being read nothing is drawn or uploaded and the loop sleeps between event
 * polls (SDL_Delay: SDL_WaitEventTimeout busy-polls ~1 kHz on this device's
 * video backend, a measured 2% idle CPU in NekoChess).
 *
 * SD card: settings and the reading positions of the last 64 books live in
 * memory and are written once, on exit (quit, power key, SIGTERM), and only
 * when they differ from what was read at start. Books are only ever read.
 */
#define _POSIX_C_SOURCE 200809L
#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>
#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "book_loader.h"
#include "comic.h"
#include "events.h"
#include "json.h"
#include "renderer.h"
#include "sound.h"
#include "vecart.h"
#include "ui_menu.h"

#define REPEAT_DELAY_MS 300   /**< D-pad hold before auto-repeat. */
#define REPEAT_RATE_MS  80    /**< D-pad auto-repeat interval. */
#define IDLE_DELAY_MS   33    /**< Event poll interval when nothing moves. */
#define POWER_HOLD_MS   1000  /**< minarch's PWR_update(): the power key held this long powers off. */
#define MAX_BOOKS       64    /**< Reading positions remembered. */
#define PILL_PEEK_MS    420   /**< NekoBit's PEEK: the pill slides up with a small overshoot. */
#define PILL_SINK_MS    250
#define PILL_SHOW_MS    2500  /**< How long the page number stays. */
#define MAX_THEMES      32
#define MAX_FONTS       32

#ifdef RG35XX
#define BOOKS_DIR        "/userdata/Media/Books"
#define SYSTEM_LANG_FILE "/userdata/Profile/language.conf"     /* MinUI's language setting */
#define SYSTEM_FONT      "/opt/minui/res/BPreplayBold-unhinted.otf"
#define BACKLIGHT_POWER  "/sys/class/backlight/backlight.2/bl_power"
#endif

/* NekoBit, MinUI's companion: the journal gamebook milestones are reported to
   (nekobit_events.h), and its tmpfs state, which must reach the card before powering off,
   as api.c's PWR_powerOff() does in every MinUI binary (nekobit_store.h). Only the paths
   those headers need are defined here. Desktop and test builds report to a scratch
   folder: never to the console's real NekoBit. */
#define __DEFINES_H__
#define MAX_PATH 512
#if defined(RG35XX) && !defined(NEKOREADER_TEST)
#define SDCARD_PATH "/userdata"
#else
#define SDCARD_PATH "/tmp/nekoreader-sd"
#define NB_TMP_DIR  "/tmp/nekoreader-nekobit"
#endif
#define SHARED_USERDATA_PATH SDCARD_PATH "/Profile/shared"
#include "nekobit_events.h"

/* ------------------------------------------------------------------ */
/* strings (English / Spanish, from MinUI's language setting)           */
/* ------------------------------------------------------------------ */

typedef enum {
    S_OPEN, S_BACK, S_OK, S_CONTINUE, S_CONTENTS, S_GOTO, S_SIZE, S_SMALL, S_MEDIUM, S_LARGE,
    S_SPACING, S_COMPACT, S_NORMAL, S_RELAXED, S_BRIGHTNESS, S_THEME, S_FONT, S_SHOULDER, S_HALF_PAGE,
    S_CHAPTER_JUMP, S_BACK_LIBRARY, S_EMPTY, S_CHAPTER_N, S_CANT_OPEN, S_RESTART, S_OPENING, S_POWER_OFF,
    S_COUNTING, S_CH_PAGE, S_JUMP, S_LIB_ALL, S_LIB_EBOOKS, S_LIB_COMICS, S_LIB_EVENTURE, S_OPTIONS, S_QUIT, S_FIT, S_FIT_SCREEN, S_FIT_WIDTH, S_FIT_ZOOM,
    S_DIRECTION, S_LTR, S_RTL, S_BAD_PAGE, S_SCROLL, S_SLOW, S_FAST, S_PAPER, S_SOFT, S_MID, S_BACK_STORY, S_RESTART_ADV, S_RESTART_WARN, S_BACK_ADV, S_DIED,
    S_WON, S_SCORE, S_ENDINGS, S_SOUND, S_ON, S_OFF, S_PROGRESS, S_NEEDS_NEWER, S_GOT, S_LOST, S_CARRYING, S_COUNT
} StrId;

static const char *const strings_en[S_COUNT] = {
    "OPEN", "BACK", "OK", "Continue", "Contents", "Go to Page", "Text Size", "Small", "Medium", "Large",
    "Line Spacing", "Compact", "Normal", "Relaxed", "Brightness", "Theme", "Font", "L1 / R1", "Half page",
    "Chapter", "Back to Library", "No books yet\nCopy .epub .txt .fb2 .cbz files to Media/Books", "Chapter %d",
    "Can't open this book", "Start again", "Opening...", "Powering off",
    "counting...", "Ch. %d  ·  %d / %d", "GO", "Complete Library", "eBooks", "Comics", "eVenture", "Options", "Quit", "Fit Mode", "Fit Screen", "Fit Width",
    "1.5x Zoom", "Reading Direction", "Left to Right", "Right to Left", "Can't show this page", "Scroll Speed", "Slow", "Fast",
    "Pictures Paper", "Soft", "Medium", "Back to the story", "Restart Adventure",
    "You will lose the progress of this adventure.\nYour marks and endings found are kept.", "Back to the Adventure",
    "You Have Died", "Victory!", "%d", "Endings %d / %d  ·  %d", "Sound", "On", "Off",
    "%d/%d · %d", "This book needs a newer NekoReader\n%s", "You got: %s", "You lost: %s", "Carrying: %s",
};
static const char *const strings_es[S_COUNT] = {
    "ABRIR", "ATRÁS", "OK", "Continuar", "Índice", "Ir a la página", "Tamaño del texto", "Pequeño",
    "Mediano", "Grande", "Interlineado", "Compacto", "Normal", "Amplio", "Brillo", "Tema", "Fuente", "L1 / R1",
    "Media página", "Capítulo", "Volver a la biblioteca",
    "Aún no hay libros\nCopia archivos .epub .txt .fb2 .cbz en Media/Books", "Capítulo %d",
    "No se puede abrir este libro", "Volver a empezar", "Abriendo...", "Apagando", "contando...",
    "Cap. %d  ·  %d / %d", "IR", "Biblioteca completa", "eBooks", "Cómics", "eVenture", "Opciones", "Salir", "Ajuste", "Pantalla", "Ancho", "Zoom 1,5x",
    "Dirección de lectura", "Izquierda a derecha", "Derecha a izquierda", "No se puede mostrar esta página", "Velocidad de desplazamiento", "Lenta", "Rápida",
    "Papel de los dibujos", "Suave", "Medio", "Volver a la historia", "Reiniciar aventura",
    "Perderás el progreso de esta aventura.\nTus marcas y finales se conservan.", "Volver a la aventura",
    "Has muerto", "¡Victoria!", "%d", "Finales %d / %d  ·  %d", "Sonido", "Sí", "No",
    "%d/%d · %d", "Este libro necesita un NekoReader más nuevo\n%s", "Has conseguido: %s", "Has perdido: %s", "Llevas: %s",
};
static const char *const *strings = strings_en;

/** @brief A UI string in the system language. */
static const char *T(StrId id) { return strings[id]; }

/**
 * @brief Use the system language as MinUI's I18N_init does: the first word of
 *        Profile/language.conf ("es", "es_ES"); the desktop reads LANG.
 */
static void choose_language(void) {
    char code[32] = "";
#ifdef SYSTEM_LANG_FILE
    FILE *f = fopen(SYSTEM_LANG_FILE, "r");
    if (f) {
        if (!fgets(code, sizeof(code), f)) code[0] = '\0';
        fclose(f);
    }
#else
    const char *l = getenv("LANG");
    if (l) snprintf(code, sizeof(code), "%s", l);
#endif
    if (!strncasecmp(code, "es", 2)) strings = strings_es;
}

/* ------------------------------------------------------------------ */
/* input                                                                */
/* ------------------------------------------------------------------ */

/** Logical buttons, RG35XX labels (A = right face button = confirm). */
typedef enum {
    BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT,
    BTN_A, BTN_B, BTN_X, BTN_Y, BTN_L1, BTN_R1,
    BTN_SELECT, BTN_START, BTN_MENU, BTN_COUNT
} Button;

/** @brief Raw joystick numbering of the RG35XX (workspace/src/platform/platform.h). */
static Button joy_button(int b) {
    switch (b) {
    case 0: return BTN_A;      case 1: return BTN_B;
    case 2: return BTN_X;      case 3: return BTN_Y;
    case 4: return BTN_L1;     case 5: return BTN_R1;
    case 8: return BTN_SELECT; case 9: return BTN_START;
    case 10: return BTN_MENU;
    case 13: return BTN_UP;    case 14: return BTN_DOWN;
    case 15: return BTN_LEFT;  case 16: return BTN_RIGHT;
    default: return BTN_COUNT;
    }
}

#ifndef RG35XX
/** @brief SDL GameController buttons are positional: east = A, south = B (Nintendo layout, as on the device). */
static Button pad_button(int b) {
    switch (b) {
    case SDL_CONTROLLER_BUTTON_B: return BTN_A;
    case SDL_CONTROLLER_BUTTON_A: return BTN_B;
    case SDL_CONTROLLER_BUTTON_Y: return BTN_X;
    case SDL_CONTROLLER_BUTTON_X: return BTN_Y;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return BTN_L1;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return BTN_R1;
    case SDL_CONTROLLER_BUTTON_BACK: return BTN_SELECT;
    case SDL_CONTROLLER_BUTTON_START: return BTN_START;
    case SDL_CONTROLLER_BUTTON_GUIDE: return BTN_MENU;
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return BTN_UP;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return BTN_DOWN;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return BTN_LEFT;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return BTN_RIGHT;
    default: return BTN_COUNT;
    }
}
#endif

/** @brief Desktop keyboard: arrows, Enter = A, Esc/Backspace = B, Q/E = L1/R1, Tab = SELECT, Space = START, M = MENU. */
static Button key_button(SDL_Keycode k) {
    switch (k) {
    case SDLK_UP: return BTN_UP;       case SDLK_DOWN: return BTN_DOWN;
    case SDLK_LEFT: return BTN_LEFT;   case SDLK_RIGHT: return BTN_RIGHT;
    case SDLK_RETURN: case SDLK_KP_ENTER: return BTN_A;
    case SDLK_ESCAPE: case SDLK_BACKSPACE: return BTN_B;
    case SDLK_x: return BTN_X;         case SDLK_y: return BTN_Y;
    case SDLK_q: case SDLK_PAGEUP: return BTN_L1;
    case SDLK_e: case SDLK_PAGEDOWN: return BTN_R1;
    case SDLK_TAB: return BTN_SELECT;
    case SDLK_SPACE: return BTN_START;
    case SDLK_m: return BTN_MENU;
    default: return BTN_COUNT;
    }
}

/** D-pad auto-repeat state. */
static struct { int held; Uint32 next; } rep[4];

/* ------------------------------------------------------------------ */
/* settings and reading positions                                       */
/* ------------------------------------------------------------------ */

static const int   text_px[3]  = { 20, 24, 28 };          /**< Small, Medium, Large. */
static const float spacing[3]  = { 1.20f, 1.35f, 1.55f }; /**< Compact, Normal, Relaxed. */
static const int   art_paper[3] = { 102, 128, 256 };       /**< Pictures Paper (dark themes): Soft 40 %, Medium 50 %, Normal (text colour). */
#define PAPER_NORMAL 2                                      /**< A theme's level when its JSON names none. */

/** A remembered reading position. */
typedef struct {
    char path[512];
    int  chapter;   /**< Chapter (comics: page). */
    long offset;    /**< Byte offset of the top line in the chapter's Doc (comics: 0). */
    int  percent;   /**< For the library list. */
} BookPos;

/**
 * A gamebook (eVenture) in progress: its place, as any book, plus the state of
 * the adventure itself (more of it, such as the character, belongs here too).
 * Each book has its own save file, Saves/CYOA/<book>.sav (not nekoreader.cfg).
 */
typedef struct {
    BookPos book;
    char    unlocked[256];   /**< Special pages unlocked in this adventure, names separated by ','. */
    int     decisions;       /**< Decisions taken in this run (the dots of its progress pill). */
    int     best;            /**< Best run score ever. */
    char    victories[512];  /**< Victory endings found, with their best score: "node:score", separated by ','. */
    char    marks[2048];     /**< The reader's choice marks (they outlive runs): "node/choice/MARK_*", by ','. */
    char    path[2048];      /**< This run's decisions (the last CYOA_PATH_MAX): "node/choice", by ','. */
    char    items[CYOA_ITEMS_MAX]; /**< Items this run has ("give" / "take" events), names separated by ','. */
    int     read;            /**< Decisions of this run taken after reading their page, not skimming it (NekoBit). */
    char    seen[512];       /**< Special pages ever unlocked in this book (they outlive runs), names by ','. */
    char    found[CYOA_ITEMS_MAX]; /**< Items ever found in this book (they outlive runs), names by ','. */
} Adventure;

#define CYOA_PATH_MAX 128 /**< Decisions of a run kept for the contents' trail (the latest). */

/** Persistent settings (nekoreader.cfg). */
static struct {
    char    theme[48];
    char    font[64];
    int     size;       /**< 0..2 */
    int     spacing;    /**< 0..2 */
    int     shoulder;   /**< 0 = half page, 1 = chapter. */
    int     resume;     /**< Powered off while reading: reopen cfg.last at start. */
    int     sound;      /**< Gamebooks: sound effects. */
    int     fit;        /**< Comics: fit mode for books opened the first time (the last one used). */
    int     rtl;        /**< Comics: right-to-left page order (manga). */
    int     scroll;     /**< Comics: pan speed, index into pan_speed. */
    char    last[512];  /**< Last book opened (the library selects it). */
    BookPos books[MAX_BOOKS]; /**< Most recent first. */
    int     book_count;
    struct { char theme[48]; int level; } paper[MAX_THEMES]; /**< Pictures Paper chosen per theme (index into art_paper). */
    int     paper_count;
} cfg = { "Nord", "Crimson Pro", 1, 1, 0, 0, 1, FIT_WIDTH, 0, 1, "", { { "", 0, 0, 0 } }, 0, { { "", 0 } }, 0 };

static char base_dir[512];   /**< The pak (fonts/, themes/). */
static char data_dir[600];   /**< Where nekoreader.cfg lives (the pak; NEKOREADER_DATA overrides). */
static char books_dir[512];
static char cfg_path[700];
static char *cfg_loaded;     /**< File text as read: rewritten only if it changes. */

/** @brief Clamp into [0, n). */
static int clampi(int v, int n) { return v < 0 ? 0 : v >= n ? n - 1 : v; }

/**
 * @brief Serialise the settings and positions.
 * @return malloc'd text.
 */
static char *cfg_to_text(void) {
    size_t size = 1024 + (size_t)cfg.book_count * 600 + (size_t)cfg.paper_count * 64, n = 0;
    char *t = malloc(size);
    if (!t) return NULL;
    n += (size_t)snprintf(t + n, size - n, "theme=%s\nfont=%s\nsize=%d\nspacing=%d\nshoulder=%d\nfit=%d\nrtl=%d\nscroll=%d\n"
                          "resume=%d\nsound=%d\nlast=%s\n", cfg.theme, cfg.font, cfg.size, cfg.spacing, cfg.shoulder,
                          cfg.fit, cfg.rtl, cfg.scroll, cfg.resume, cfg.sound, cfg.last);
    for (int i = 0; i < cfg.paper_count && n < size; i++)
        n += (size_t)snprintf(t + n, size - n, "paper=%d\t%s\n", cfg.paper[i].level, cfg.paper[i].theme);
    for (int i = 0; i < cfg.book_count && n < size; i++)
        n += (size_t)snprintf(t + n, size - n, "book=%d\t%ld\t%d\t%s\n", cfg.books[i].chapter, cfg.books[i].offset,
                              cfg.books[i].percent, cfg.books[i].path);
    return t;
}

/** @brief Read nekoreader.cfg (no file = defaults; nothing is written until something changes). */
static void cfg_load(void) {
    FILE *f = fopen(cfg_path, "r");
    char line[1100];
    while (f && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *v = eq + 1;
        if (!strcmp(line, "theme")) snprintf(cfg.theme, sizeof(cfg.theme), "%s", v);
        else if (!strcmp(line, "font")) snprintf(cfg.font, sizeof(cfg.font), "%s", v);
        else if (!strcmp(line, "size")) cfg.size = clampi(atoi(v), 3);
        else if (!strcmp(line, "spacing")) cfg.spacing = clampi(atoi(v), 3);
        else if (!strcmp(line, "shoulder")) cfg.shoulder = clampi(atoi(v), 2);
        else if (!strcmp(line, "resume")) cfg.resume = clampi(atoi(v), 2);
        else if (!strcmp(line, "sound")) cfg.sound = clampi(atoi(v), 2);
        else if (!strcmp(line, "fit")) cfg.fit = clampi(atoi(v), FIT_COUNT);
        else if (!strcmp(line, "rtl")) cfg.rtl = clampi(atoi(v), 2);
        else if (!strcmp(line, "scroll")) cfg.scroll = clampi(atoi(v), 3);
        else if (!strcmp(line, "paper") && cfg.paper_count < MAX_THEMES) {
            const char *tab = strchr(v, '\t');
            if (!tab) continue;
            cfg.paper[cfg.paper_count].level = clampi(atoi(v), 3);
            snprintf(cfg.paper[cfg.paper_count].theme, sizeof(cfg.paper[0].theme), "%s", tab + 1);
            cfg.paper_count++;
        }
        else if (!strcmp(line, "last")) snprintf(cfg.last, sizeof(cfg.last), "%s", v);
        else if (!strcmp(line, "book") && cfg.book_count < MAX_BOOKS) {
            BookPos *b = &cfg.books[cfg.book_count];
            char *tab1 = strchr(v, '\t'), *tab2 = tab1 ? strchr(tab1 + 1, '\t') : NULL,
                 *tab3 = tab2 ? strchr(tab2 + 1, '\t') : NULL;
            if (!tab3) continue;
            b->chapter = atoi(v);
            b->offset = atol(tab1 + 1);
            b->percent = clampi(atoi(tab2 + 1), 101);
            snprintf(b->path, sizeof(b->path), "%s", tab3 + 1);
            cfg.book_count++;
        }
    }
    if (f) fclose(f);
    cfg_loaded = cfg_to_text();
}

/** @brief Write nekoreader.cfg, only if anything changed (one write, on exit). */
static void cfg_save(void) {
    char *text = cfg_to_text();
    if (!text) return;
    if (cfg_loaded && !strcmp(text, cfg_loaded)) { free(text); return; }
    FILE *f = fopen(cfg_path, "w");
    if (f) {
        fputs(text, f);
        fflush(f);
        fsync(fileno(f));
        fclose(f);
        free(cfg_loaded);
        cfg_loaded = text;
    } else {
        SDL_Log("cannot write %s", cfg_path);
        free(text);
    }
}

/** @brief The saved position of a book, or NULL. */
static BookPos *pos_find(const char *path) {
    for (int i = 0; i < cfg.book_count; i++)
        if (!strcmp(cfg.books[i].path, path)) return &cfg.books[i];
    return NULL;
}

/** @brief Remember a position (moves the book to the front; the oldest of 64 drops out). */
static void pos_store(const char *path, int chapter, long offset, int percent) {
    BookPos p = { "", chapter, offset, percent };
    snprintf(p.path, sizeof(p.path), "%s", path);
    int i = 0;
    while (i < cfg.book_count && strcmp(cfg.books[i].path, path)) i++;
    if (i == cfg.book_count && cfg.book_count < MAX_BOOKS) cfg.book_count++;
    if (i >= MAX_BOOKS) i = MAX_BOOKS - 1;
    memmove(&cfg.books[1], &cfg.books[0], (size_t)i * sizeof(BookPos));
    cfg.books[0] = p;
}

/* ---- gamebook saves: one file per book in Saves/CYOA ---- */

#if defined(RG35XX) && !defined(NEKOREADER_TEST)
#define CYOA_SAVES_DIR SDCARD_PATH "/Saves/CYOA" /* MinUI's Saves/<system> */
#endif

static char *adv_loaded; /**< The open gamebook's save file as read ("" when none): written only if it changes. */

/** @brief Path of a gamebook's save file: Saves/CYOA/<book file name without extension>.sav. */
static void adv_path(const char *book_path, char *out, size_t size) {
    const char *name = strrchr(book_path, '/');
    name = name ? name + 1 : book_path;
    const char *dot = strrchr(name, '.');
    int len = dot && dot > name ? (int)(dot - name) : (int)strlen(name);
#ifdef CYOA_SAVES_DIR
    snprintf(out, size, "%s/%.*s.sav", CYOA_SAVES_DIR, len, name);
#else
    snprintf(out, size, "%sSaves/CYOA/%.*s.sav", data_dir, len, name); /* desktop and test builds: the data folder */
#endif
}

/** @brief How many victory endings a gamebook has (story nodes whose event is a victory). */
static int victory_endings(const Book *b) {
    int n = 0;
    for (int i = 0; i < book_chapter_count(b); i++) {
        const char *ev = book_node_event(b, i);
        n += ev && book_event_outcome(b, ev) == EVENT_VICTORY;
    }
    return n;
}

#define ADV_FILE_MAX 16384 /**< A save is far smaller (its fields are bounded): more is not one of ours. */

/**
 * @brief A gamebook's save file, if it is genuine: its text up to its check line
 *        ("check=%08x", book_save_check() of everything before it, always last).
 * @return malloc'd text, or NULL when there is no save or its check is missing or wrong:
 *         a save edited by hand counts as no save at all.
 */
static char *adv_read(const char *book_path) {
    char path[1200];
    adv_path(book_path, path, sizeof(path));
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *t = malloc(ADV_FILE_MAX + 1);
    size_t len = t ? fread(t, 1, ADV_FILE_MAX, f) : 0;
    fclose(f);
    if (!t) return NULL;
    t[len] = '\0';
    char *check = NULL;
    for (char *p = strstr(t, "\ncheck="); p; p = strstr(p + 1, "\ncheck=")) check = p;
    if (!check || (uint32_t)strtoul(check + 7, NULL, 16) != book_save_check(t, (size_t)(check + 1 - t))) {
        SDL_Log("%s: check failed, ignored", path);
        free(t);
        return NULL;
    }
    check[1] = '\0';
    return t;
}

/**
 * @brief A gamebook's progress for the library list, read from its save file:
 *        victory endings found / the book's total, and the full score (the best
 *        score of each victory found, added up), as the event screen's last row.
 * @return malloc'd text, or NULL when the book was never played (or its save isn't genuine).
 */
static char *adv_progress(const char *book_path) {
    char *text = adv_read(book_path);
    if (!text) return NULL;
    int found = 0, total = -1, score = 0;
    for (char *line = text; *line; line += strcspn(line, "\n") + (line[strcspn(line, "\n")] != '\0')) {
        if (!strncmp(line, "endings=", 8)) total = atoi(line + 8);
        if (strncmp(line, "victories=", 10)) continue;
        for (const char *p = line + 10; (p = strpbrk(p, ":\n")) && *p == ':'; p++) { /* node:score,... */
            found++;
            score += atoi(p + 1);
        }
    }
    free(text);
    char v[64];
    if (total >= 0) snprintf(v, sizeof(v), T(S_PROGRESS), found, total, score);
    else snprintf(v, sizeof(v), T(S_SCORE), score);
    strcat(v, UI_TROPHY); /* drawn as the score's trophy */
    return strdup(v);
}

/**
 * @brief An adventure as the text of its save file: the node by name (the book may
 *        be edited between readings), the place in it and the unlocked special pages,
 *        signed with a last "check=" line (adv_read()).
 * @return malloc'd text, or NULL.
 */
static char *adv_to_text(const Book *b, const Adventure *a) {
    const char *node = book_node_name(b, a->book.chapter);
    size_t size = 1024 + sizeof(a->unlocked) + sizeof(a->victories) + sizeof(a->marks) + sizeof(a->path) +
                  sizeof(a->items) + sizeof(a->seen) + sizeof(a->found);
    char *t = malloc(size);
    if (!t) return NULL;
    int n = snprintf(t, size, "node=%s\noffset=%ld\nunlocked=%s\ndecisions=%d\nbest=%d\nvictories=%s\nmarks=%s\n"
                     "endings=%d\npath=%s\nitems=%s\nread=%d\nseen=%s\nfound=%s\n", node ? node : "", a->book.offset,
                     a->unlocked, a->decisions, a->best, a->victories, a->marks, victory_endings(b), a->path, a->items,
                     a->read, a->seen, a->found);
    if (n < 0 || (size_t)n + 16 > size) { /* can't happen: every field is bounded */
        free(t);
        return NULL;
    }
    snprintf(t + n, size - (size_t)n, "check=%08x\n", book_save_check(t, (size_t)n));
    return t;
}

/**
 * @brief Read a gamebook's save file (the book must be open: nodes are saved by name).
 * @param a Out: the adventure; its chapter is -1 when there is no save, or it isn't genuine (adv_read()).
 */
static void adv_load(const Book *b, const char *book_path, Adventure *a) {
    memset(a, 0, sizeof(*a));
    a->book.chapter = -1;
    snprintf(a->book.path, sizeof(a->book.path), "%s", book_path);
    char *text = adv_read(book_path);
    for (char *line = text, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *v = eq + 1;
        if (!strcmp(line, "node")) {
            for (int i = 0; i < book_chapter_count(b); i++)
                if (!strcmp(book_node_name(b, i), v)) a->book.chapter = i;
        } else if (!strcmp(line, "offset")) a->book.offset = atol(v);
        else if (!strcmp(line, "unlocked")) snprintf(a->unlocked, sizeof(a->unlocked), "%s", v);
        else if (!strcmp(line, "decisions")) a->decisions = atoi(v);
        else if (!strcmp(line, "best")) a->best = atoi(v);
        else if (!strcmp(line, "victories")) snprintf(a->victories, sizeof(a->victories), "%s", v);
        else if (!strcmp(line, "marks")) snprintf(a->marks, sizeof(a->marks), "%s", v);
        else if (!strcmp(line, "path")) snprintf(a->path, sizeof(a->path), "%s", v);
        else if (!strcmp(line, "items")) snprintf(a->items, sizeof(a->items), "%s", v);
        else if (!strcmp(line, "read")) a->read = atoi(v);
        else if (!strcmp(line, "seen")) snprintf(a->seen, sizeof(a->seen), "%s", v);
        else if (!strcmp(line, "found")) snprintf(a->found, sizeof(a->found), "%s", v);
    }
    free(text);
    free(adv_loaded);
    adv_loaded = a->book.chapter >= 0 ? adv_to_text(b, a) : strdup("");
}

/** @brief Write a gamebook's save file, only when the adventure changed since it was read. */
static void adv_save(const Book *b, const Adventure *a) {
    char *text = adv_to_text(b, a), path[1200];
    if (!text) return;
    if (adv_loaded && !strcmp(text, adv_loaded)) { free(text); return; }
    adv_path(a->book.path, path, sizeof(path));
    for (char *s = strchr(path + 1, '/'); s; s = strchr(s + 1, '/')) { /* Saves/CYOA on first use */
        *s = '\0';
        mkdir(path, 0755);
        *s = '/';
    }
    FILE *f = fopen(path, "w");
    if (f) {
        fputs(text, f);
        fflush(f);
        fsync(fileno(f));
        fclose(f);
        free(adv_loaded);
        adv_loaded = text;
    } else {
        SDL_Log("cannot write %s", path);
        free(text);
    }
}

/* ------------------------------------------------------------------ */
/* themes and fonts (json in themes/, ttf / otf in fonts/, in the pak)   */
/* ------------------------------------------------------------------ */

static Theme themes[MAX_THEMES];
static int   theme_count;
static struct { char theme[48]; int level; } theme_paper[MAX_THEMES]; /**< Each theme's own Pictures Paper ("pictures_paper"). */
static int   theme_paper_count;

/** A font family found in fonts/. */
typedef struct {
    char  name[64];
    char *files[STYLE_COUNT];
} FontFamily;
static FontFamily families[MAX_FONTS];
static int        family_count;

/** @brief "#RRGGBB" to 0xRRGGBB (fallback when malformed). */
static uint32_t parse_color(const char *s, uint32_t fallback) {
    if (!s || *s != '#' || strlen(s) != 7) return fallback;
    char *end;
    unsigned long v = strtoul(s + 1, &end, 16);
    return *end ? fallback : (uint32_t)v;
}

/** @brief qsort comparator by name (case-insensitive). */
static int theme_cmp(const void *a, const void *b) { return strcasecmp(((const Theme *)a)->name, ((const Theme *)b)->name); }

/** @brief Load every .json in themes/ (Nord is built in if there are none). */
static void themes_load(void) {
    char dir[600];
    snprintf(dir, sizeof(dir), "%sthemes", base_dir);
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d)) && theme_count < MAX_THEMES) {
        const char *dot = strrchr(e->d_name, '.');
        if (e->d_name[0] == '.' || !dot || strcasecmp(dot, ".json")) continue;
        char path[1200];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        JsonValue *j = json_parse_file(path, 4096);
        if (!j) { SDL_Log("theme %s: not valid JSON", e->d_name); continue; }
        Theme *t = &themes[theme_count];
        const char *name = json_str(j, "name", NULL);
        snprintf(t->name, sizeof(t->name), "%.*s", name ? 47 : (int)(dot - e->d_name), name ? name : e->d_name);
        t->bg = parse_color(json_str(j, "background", NULL), 0x2E3440);
        t->fg = parse_color(json_str(j, "text", NULL), 0xD8DEE9);
        t->accent = parse_color(json_str(j, "accent", NULL), (t->bg & 0xFEFEFE) / 2 + (t->fg & 0xFEFEFE) / 2);
        const char *paper = json_str(j, "pictures_paper", "normal");
        snprintf(theme_paper[theme_paper_count].theme, sizeof(theme_paper[0].theme), "%s", t->name);
        theme_paper[theme_paper_count++].level = !strcasecmp(paper, "soft") ? 0 : !strcasecmp(paper, "medium") ? 1 : PAPER_NORMAL;
        theme_count++;
        json_free(j);
    }
    if (d) closedir(d);
    if (!theme_count) themes[theme_count++] = (Theme){ "Nord", 0x2E3440, 0xD8DEE9, 0x7B88A1 };
    qsort(themes, (size_t)theme_count, sizeof(Theme), theme_cmp);
}

/**
 * @brief Pictures Paper of a theme: the reader's choice for it, else the theme's own
 *        ("pictures_paper" in its JSON), else Normal.
 */
static int paper_level(const char *theme) {
    for (int i = 0; i < cfg.paper_count; i++)
        if (!strcasecmp(cfg.paper[i].theme, theme)) return cfg.paper[i].level;
    for (int i = 0; i < theme_paper_count; i++)
        if (!strcasecmp(theme_paper[i].theme, theme)) return theme_paper[i].level;
    return PAPER_NORMAL;
}

/** @brief Remember the reader's Pictures Paper for a theme. */
static void paper_set(const char *theme, int level) {
    int i = 0;
    while (i < cfg.paper_count && strcasecmp(cfg.paper[i].theme, theme)) i++;
    if (i == cfg.paper_count) {
        if (cfg.paper_count == MAX_THEMES) return;
        cfg.paper_count++;
    }
    snprintf(cfg.paper[i].theme, sizeof(cfg.paper[i].theme), "%s", theme);
    cfg.paper[i].level = level;
}

/** @brief Index of the configured theme (Nord, else the first). */
static int theme_index(void) {
    for (int i = 0; i < theme_count; i++)
        if (!strcasecmp(themes[i].name, cfg.theme)) return i;
    for (int i = 0; i < theme_count; i++)
        if (!strcasecmp(themes[i].name, "Nord")) return i;
    return 0;
}

/**
 * @brief "CrimsonPro-BoldItalic.ttf" -> family "Crimson Pro", style bold-italic.
 *        A file without a style suffix is a regular face.
 */
static void font_name(const char *file, char *family, size_t size, int *style) {
    static const struct { const char *suffix; int style; } suffixes[] = {
        { "BoldItalic", STYLE_BOLD_ITALIC }, { "BoldIt", STYLE_BOLD_ITALIC }, { "Bold-Italic", STYLE_BOLD_ITALIC },
        { "Bold", STYLE_BOLD }, { "Italic", STYLE_ITALIC }, { "It", STYLE_ITALIC }, { "Regular", STYLE_REGULAR },
    };
    char base[300];
    snprintf(base, sizeof(base), "%s", file);
    char *dot = strrchr(base, '.');
    if (dot) *dot = '\0';
    *style = STYLE_REGULAR;
    char *dash = strchr(base, '-');
    if (dash) {
        for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++)
            if (!strcasecmp(dash + 1, suffixes[i].suffix)) { *style = suffixes[i].style; *dash = '\0'; break; }
    }
    size_t o = 0; /* CamelCase -> words */
    for (size_t i = 0; base[i] && o + 2 < size; i++) {
        if (i && isupper((unsigned char)base[i]) && islower((unsigned char)base[i - 1])) family[o++] = ' ';
        family[o++] = base[i] == '_' ? ' ' : base[i];
    }
    family[o] = '\0';
}

/** @brief qsort comparator for families. */
static int family_cmp(const void *a, const void *b) {
    return strcasecmp(((const FontFamily *)a)->name, ((const FontFamily *)b)->name);
}

/** @brief Find the font families in fonts/. */
static void fonts_load(void) {
    char dir[600];
    snprintf(dir, sizeof(dir), "%sfonts", base_dir);
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        const char *dot = strrchr(e->d_name, '.');
        if (e->d_name[0] == '.' || !dot || (strcasecmp(dot, ".ttf") && strcasecmp(dot, ".otf"))) continue;
        char name[64];
        int style;
        font_name(e->d_name, name, sizeof(name), &style);
        int i = 0;
        while (i < family_count && strcmp(families[i].name, name)) i++;
        if (i == family_count) {
            if (family_count == MAX_FONTS) continue;
            memset(&families[i], 0, sizeof(FontFamily));
            snprintf(families[i].name, sizeof(families[i].name), "%s", name);
            family_count++;
        }
        char path[1200];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        free(families[i].files[style]);
        families[i].files[style] = strdup(path);
    }
    if (d) closedir(d);
    /* a family needs a regular face: use whichever face it has */
    for (int i = 0; i < family_count; i++)
        for (int s = 1; s < STYLE_COUNT && !families[i].files[STYLE_REGULAR]; s++)
            if (families[i].files[s]) families[i].files[STYLE_REGULAR] = strdup(families[i].files[s]);
    qsort(families, (size_t)family_count, sizeof(FontFamily), family_cmp);
}

/** @brief Index of the configured font family (Crimson Pro, else the first), -1 when there are none. */
static int font_index(void) {
    for (int i = 0; i < family_count; i++)
        if (!strcasecmp(families[i].name, cfg.font)) return i;
    for (int i = 0; i < family_count; i++)
        if (!strcasecmp(families[i].name, "Crimson Pro")) return i;
    return family_count ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* brightness (MinUI's libmsettings, loaded at run time)                */
/* ------------------------------------------------------------------ */

static struct {
    void *lib;
    void (*init)(void);
    void (*quit)(void);
    void (*save)(void);
    int (*get)(void);
    void (*set)(int);
    int start;   /**< Value at start: saved on exit only if it changed. */
} bright;

/** @brief Attach to MinUI's shared settings (absent on the desktop: the row is hidden). */
static void brightness_init(void) {
    bright.lib = dlopen("libmsettings.so", RTLD_NOW);
    if (!bright.lib) return;
    *(void **)&bright.init = dlsym(bright.lib, "InitSettings");
    *(void **)&bright.quit = dlsym(bright.lib, "QuitSettings");
    *(void **)&bright.save = dlsym(bright.lib, "SaveSettings");
    *(void **)&bright.get = dlsym(bright.lib, "GetBrightness");
    *(void **)&bright.set = dlsym(bright.lib, "SetBrightness");
    if (!bright.init || !bright.get || !bright.set || !getenv("USERDATA_PATH")) {
        dlclose(bright.lib);
        bright.lib = NULL;
        return;
    }
    bright.init();
    bright.start = bright.get();
}

/** @brief Detach, writing MinUI's settings file only if the brightness changed. */
static void brightness_quit(void) {
    if (!bright.lib) return;
    if (bright.get() != bright.start && bright.save) bright.save();
    if (bright.quit) bright.quit();
    dlclose(bright.lib);
    bright.lib = NULL;
}

/* ------------------------------------------------------------------ */
/* app state                                                            */
/* ------------------------------------------------------------------ */

typedef enum { SCR_MAIN, SCR_LIBRARY, SCR_READER, SCR_COMIC, SCR_OPTIONS, SCR_MESSAGE } Screen;
typedef enum { OV_NONE, OV_PAUSE, OV_TOC, OV_GOTO, OV_OPTIONS, OV_CONFIRM } Overlay;
typedef enum { PILL_HIDDEN, PILL_PEEK, PILL_SHOWN, PILL_SINK } PillState;

/** Main menu rows. */
typedef enum { MM_ALL, MM_EBOOKS, MM_COMICS, MM_EVENTURE, MM_OPTIONS, MM_QUIT, MM_COUNT } MainRow;

/** What a library list shows (the main menu's first four rows, in order). */
typedef enum { LIB_ALL = 0, LIB_EBOOKS, LIB_COMICS, LIB_EVENTURE } LibFilter;

/** Pause menu rows (MENU while reading). */
typedef enum { P_CONTINUE, P_CONTENTS, P_GOTO, P_RESTART, P_OPTIONS, P_LIBRARY, P_COUNT } PauseRow;

/** Options rows. */
typedef enum { O_SIZE, O_SPACING, O_THEME, O_FONT, O_SHOULDER, O_PAPER, O_SOUND, O_FIT, O_DIRECTION, O_SCROLL, O_BRIGHTNESS,
               O_COUNT } OptRow;

#define COMIC_TILE_H 1024 /**< Comic pages are uploaded in strips this tall (texture size limits). */
#define COMIC_TILES  8
static const float pan_speed[3] = { 0.30f, 0.50f, 0.75f }; /**< Comic panning, px/ms: slow, normal, fast. */
#define PAN_EASE_MS  140.0f /**< Pan velocity eases up to speed with this time constant (D-pad pressed). */
#define PAN_STOP_MS  70.0f  /**< ...and back to rest with this one (released): a short glide. */

/** A library entry. */
typedef struct {
    char *name;   /**< Shown (file name without extension). */
    char *path;
    int   is_dir;
} Entry;

/** The page counter: lays out every chapter in a thread of its own. */
typedef struct {
    SDL_Thread  *thread;
    SDL_atomic_t cancel;
    SDL_atomic_t done;
    char        *path;
    const char  *files[STYLE_COUNT];
    int          size;
    PageGeom     geom;
    int          chapters;
    int         *pages;   /**< Pages per chapter (0 = empty chapter). */
    int          total;
    Uint32       started;
} Counter;

static struct {
    int       running;
    int       dirty;          /**< Redraw the screen. */
    Screen    screen;
    Overlay   overlay;
    char      message[256];

    /* library */
    LibFilter filter;
    char      dir[512];
    Entry    *entries;
    int       entry_count;
    int       selected;
    struct { char dir[512]; int selected; } stack[16];
    int       depth;
    char    **values;         /**< "37%" per entry (or NULL). */

    /* reader */
    Book     *book;
    char      book_path[512];
    int       chapter;
    Doc       doc;
    Layout    layout;
    int       top;            /**< First line on screen. */
    int       empty;          /**< The chapter has no text (a cover). */
    RendFonts *fonts;
    PageGeom  geom;
    uint32_t *pixels;         /**< Page composed in software. */
    SDL_Texture *page_tex[2]; /**< Alternated: never update a texture an in-flight frame samples. */
    int       page_cur;
    int       page_dirty;     /**< Compose + upload before the next draw. */
    int       choice;         /**< Gamebook: selected choice. */
    struct {                  /**< Gamebook: the adventure in progress (saved as an Adventure). */
        int      ref_from;    /**< Reading a special page out of the story: the node to go back to, or -1. */
        long     ref_off;     /**< Where that node was left (byte offset of its top line). */
        uint8_t *unlocked;    /**< One flag per node: special pages unlocked in this adventure. */
        int      decisions;   /**< Decisions taken in this run. */
        int      best;        /**< Best run score. */
        int     *victory;     /**< Per node: best score of the victory ending found there, or -1. */
        uint8_t *marks;       /**< Per node, CYOA_MAX_CHOICES MARK_* each: the reader's marks. */
        int      path[CYOA_PATH_MAX]; /**< This run's decisions in order: node * CYOA_MAX_CHOICES + choice. */
        int      path_n;      /**< How many (the oldest drop out past CYOA_PATH_MAX). */
        char     items[CYOA_ITEMS_MAX]; /**< Items this run has ("give" / "take" events), names separated by ','. */
        int      read;        /**< Decisions of this run taken after reading their page (dwell_read()). */
        uint8_t *seen;        /**< One flag per node: special pages ever unlocked in this book. */
        char     found[CYOA_ITEMS_MAX]; /**< Items ever found in this book, names separated by ','. */
        Uint32   node_at;     /**< When the story reached the node on screen (dwell_start()). */
        int      node_words;  /**< Words of that node. */
        uint64_t key;         /**< The book's identity for NekoBit (book_fingerprint()). */
        int32_t  size;        /**< The book's size for NekoBit (NB_RD_SIZE() of book_size()): every record's c. */
        int      death_told;  /**< A death was reported to NekoBit since the book opened. */
    } adv;
    Counter  *counter;

    /* comics */
    Comic    *comic;
    int       cpage, cpages;
    int       cfit;           /**< ComicFit of this book. */
    ComicPage cp;             /**< Sizes of the page shown (its pixels are already freed). */
    SDL_Texture *ctex[COMIC_TILES];
    int       ctiles;
    float     panx, pany;
    int       hpan;           /**< -1 / +1 while LEFT / RIGHT pans a zoomed page. */
    float     vx, vy;         /**< Pan velocity (px/ms), eased in and out. */
    Uint32    pan_last;

    /* menus */
    int       main_sel;
    int       pause_rows[P_COUNT];
    int       pause_count;
    int       pause_sel;
    int       opt_rows[O_COUNT];
    int       opt_count;
    int       opt_sel;
    int       goto_page;      /**< Page selector value. */
    Overlay   goto_from;      /**< Where B leaves the page selector for. */
    int       toc_sel;

    /* page pill */
    PillState pill;
    Uint32    pill_at;        /**< When the current pill state started. */
    int       pill_from;      /**< Offset it sinks from. */
} app;

static SDL_Renderer *renderer;
static Uint32 power_pressed_at;
static volatile sig_atomic_t got_signal;

/* ------------------------------------------------------------------ */
/* pictures in books                                                    */
/* ------------------------------------------------------------------ */

#define IMG_HEADER  65536 /**< Bytes read to find a picture's size. */
#define IMG_CACHE   4     /**< Decoded pictures kept (the open chapter's). */

/** Which book and chapter picture paths are relative to. */
typedef struct {
    Book *book;
    int   chapter;
} ImgCtx;

/** A decoded picture. */
static struct {
    int       chapter, w, h;   /**< Asked-for size. */
    char      src[256];
    ComicPage page;            /**< RGB565 pixels (bw x bh). */
    Uint32    used;
} img_cache[IMG_CACHE];

/** The open node's vector picture, drawn once (colour indices). */
static struct {
    int      chapter, w, h, invert;
    uint8_t *idx;
} art_cache;

/** @brief Forget every decoded picture. */
static void img_cache_clear(void) {
    for (int i = 0; i < IMG_CACHE; i++) free(img_cache[i].page.px);
    memset(img_cache, 0, sizeof(img_cache));
    free(art_cache.idx);
    memset(&art_cache, 0, sizeof(art_cache));
}

/** @brief Is a picture source a node's vector picture ("#art", or "#art:<node>")? */
static int is_art_src(const char *src, size_t len) {
    return len >= strlen(RENDER_ART_SRC) && !memcmp(src, RENDER_ART_SRC, strlen(RENDER_ART_SRC));
}

/**
 * @brief The node a vector picture source belongs to: "#art" is the page's own,
 *        "#art:<node>" another node's (a plate placed with <img:node>).
 * @return Its chapter, or -1.
 */
static int art_node(const ImgCtx *c, const char *src, size_t len) {
    size_t k = strlen(RENDER_ART_SRC);
    if (len > k && src[k] == ':') return book_node_index(c->book, src + k + 1, len - k - 1);
    return c->chapter;
}

/**
 * @brief RendImages.art: the node's vector picture, drawn on first use at the size
 *        asked for (*cw x *ch, 0 x 0 = its canvas) and kept until another is asked.
 */
static const uint8_t *img_art_cb(void *ctx, const char *src, size_t len, int *cw, int *ch, int *invert) {
    ImgCtx *c = ctx;
    if (!is_art_src(src, len)) return NULL;
    int node = art_node(c, src, len);
    if (node < 0) return NULL;
    int w, h, inv;
    const char *cmd = book_node_art(c->book, node, &w, &h, &inv);
    if (!cmd) return NULL;
    int tw = *cw > 0 && *ch > 0 ? *cw : w, th = *cw > 0 && *ch > 0 ? *ch : h;
    if (!art_cache.idx || art_cache.chapter != node || art_cache.w != tw || art_cache.h != th) {
        free(art_cache.idx);
        memset(&art_cache, 0, sizeof(art_cache));
        uint8_t *idx = malloc((size_t)tw * (size_t)th);
        if (!idx || !vecart_draw_scaled(cmd, w, h, tw, th, idx)) { free(idx); return NULL; }
        art_cache.chapter = node;
        art_cache.w = tw;
        art_cache.h = th;
        art_cache.invert = inv;
        art_cache.idx = idx;
    }
    *cw = art_cache.w;
    *ch = art_cache.h;
    *invert = art_cache.invert;
    return art_cache.idx;
}

/** @brief RendImages.size: a picture's size from the start of its file only. */
static int img_size_cb(void *ctx, const char *src, size_t len, int *w, int *h) {
    ImgCtx *c = ctx;
    if (is_art_src(src, len)) { /* a vector picture: its canvas at 2x */
        int node = art_node(c, src, len);
        if (node < 0 || !book_node_art(c->book, node, w, h, NULL)) return 0;
        *w *= 2;
        *h *= 2;
        return 1;
    }
    size_t n = 0;
    char *d = book_read_image(c->book, c->chapter, src, len, IMG_HEADER, &n);
    int ok = d && image_size((const uint8_t *)d, n, w, h);
    free(d);
    if (!ok && n == IMG_HEADER) { /* a JPEG with a huge header block: read it all */
        d = book_read_image(c->book, c->chapter, src, len, 0, &n);
        ok = d && image_size((const uint8_t *)d, n, w, h);
        free(d);
    }
    return ok;
}

/** @brief RendImages.pixels: decoded on first use and kept in a small cache. */
static const uint16_t *img_pixels_cb(void *ctx, const char *src, size_t len, int w, int h, int *pw, int *ph) {
    ImgCtx *c = ctx;
    char key[256];
    snprintf(key, sizeof(key), "%.*s", (int)len, src);
    int slot = 0;
    for (int i = 0; i < IMG_CACHE; i++) {
        if (img_cache[i].page.px && img_cache[i].chapter == c->chapter && img_cache[i].w == w &&
            img_cache[i].h == h && !strcmp(img_cache[i].src, key)) {
            img_cache[i].used = SDL_GetTicks();
            *pw = img_cache[i].page.bw;
            *ph = img_cache[i].page.bh;
            return img_cache[i].page.px;
        }
        if (img_cache[i].used < img_cache[slot].used) slot = i; /* the oldest goes */
    }
    size_t n = 0;
    char *d = book_read_image(c->book, c->chapter, src, len, 0, &n);
    if (!d) return NULL;
    free(img_cache[slot].page.px);
    memset(&img_cache[slot], 0, sizeof(img_cache[slot]));
#ifdef NEKOREADER_TEST
    Uint64 t0 = SDL_GetPerformanceCounter();
#endif
    int ok = image_decode((const uint8_t *)d, n, w, h, &img_cache[slot].page);
#ifdef NEKOREADER_TEST
    SDL_Log("picture %s: %zu bytes -> %dx%d in %.1f ms", key, n, img_cache[slot].page.bw, img_cache[slot].page.bh,
            (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency());
#endif
    free(d);
    if (!ok) return NULL;
    img_cache[slot].chapter = c->chapter;
    img_cache[slot].w = w;
    img_cache[slot].h = h;
    img_cache[slot].used = SDL_GetTicks() | 1;
    snprintf(img_cache[slot].src, sizeof(img_cache[slot].src), "%s", key);
    *pw = img_cache[slot].page.bw;
    *ph = img_cache[slot].page.bh;
    return img_cache[slot].page.px;
}

static ImgCtx           img_ctx;                                   /**< The reader's. */
static const RendImages img_source = { &img_ctx, img_size_cb, img_pixels_cb, img_art_cb };

/* ------------------------------------------------------------------ */
/* page counter                                                         */
/* ------------------------------------------------------------------ */

/** @brief Does a Doc have any visible text? */
static int doc_has_text(const Doc *d) {
    for (size_t i = 0; i < d->len; i++)
        if ((unsigned char)d->text[i] >= 0x20) return 1;
    return 0;
}

/**
 * @brief Thread: open the book again, lay out every chapter, keep only the counts.
 */
static int counter_thread(void *arg) {
    Counter *c = arg;
    Book *b = book_open(c->path, NULL);
    RendFonts *f = b ? rend_fonts_open(c->files, c->size) : NULL;
    ImgCtx ictx = { b, 0 }; /* picture sizes from this thread's own copy of the book; never pixels */
    RendImages imgs = { &ictx, img_size_cb, NULL, NULL };
    c->geom.images = &imgs;
    int total = 0;
    for (int i = 0; f && i < c->chapters && !SDL_AtomicGet(&c->cancel); i++) {
        Doc d;
        Layout l = { 0 };
        ictx.chapter = i;
        if (book_load_chapter(b, i, &d)) {
            if (doc_has_text(&d) && rend_layout(f, &d, &c->geom, &l)) c->pages[i] = l.page_count;
            layout_free(&l);
            doc_free(&d);
        }
        total += c->pages[i];
    }
    rend_fonts_close(f);
    book_close(b);
    c->total = total;
#ifdef NEKOREADER_TEST
    SDL_Log("counted %d pages in %u ms", total, SDL_GetTicks() - c->started);
#endif
    if (!SDL_AtomicGet(&c->cancel)) SDL_AtomicSet(&c->done, 1);
    return 0;
}

/** @brief Stop and free the page counter. */
static void counter_stop(void) {
    Counter *c = app.counter;
    if (!c) return;
    SDL_AtomicSet(&c->cancel, 1);
    SDL_WaitThread(c->thread, NULL);
    free(c->pages);
    free(c->path);
    free(c);
    app.counter = NULL;
}

/** @brief Count the pages of the open book with the current settings (not for gamebooks). */
static void counter_start(void) {
    counter_stop();
    if (!app.book || book_fmt(app.book) == FMT_CYOA) return;
    Counter *c = calloc(1, sizeof(Counter));
    if (!c) return;
    c->chapters = book_chapter_count(app.book);
    c->pages = calloc((size_t)c->chapters, sizeof(int));
    c->path = strdup(app.book_path);
    int fi = font_index();
    for (int s = 0; s < STYLE_COUNT; s++) c->files[s] = families[fi].files[s];
    c->size = text_px[cfg.size];
    c->geom = app.geom;
    c->started = SDL_GetTicks();
    if (!c->pages || !c->path || !(c->thread = SDL_CreateThread(counter_thread, "pages", c))) {
        free(c->pages);
        free(c->path);
        free(c);
        return;
    }
    app.counter = c;
}

/** @brief Page counts are ready. */
static int counted(void) { return app.counter && SDL_AtomicGet(&app.counter->done); }

/** @brief Pages before a chapter (needs counted()). */
static int pages_before(int chapter) {
    int n = 0;
    for (int i = 0; i < chapter; i++) n += app.counter->pages[i];
    return n;
}

/** @brief Book page number (1-based) of the top line, 0 when not counted yet. */
static int book_page(void) {
    if (!counted()) return 0;
    return pages_before(app.chapter) + layout_page_of(&app.layout, app.top) + 1;
}

/* ------------------------------------------------------------------ */
/* reader                                                               */
/* ------------------------------------------------------------------ */

/** @brief Current reading position as a percentage. */
static int percent(void) {
    if (app.comic) return app.cpages ? (app.cpage + 1) * 100 / app.cpages : 0;
    if (!app.book) return 0;
    if (counted() && app.counter->total) return book_page() * 100 / app.counter->total;
    int n = book_chapter_count(app.book), pages = app.layout.page_count ? app.layout.page_count : 1;
    return (app.chapter * 100 + layout_page_of(&app.layout, app.top) * 100 / pages) / (n ? n : 1);
}

/**
 * @brief Nodes of the open gamebook flagged in a per-node array (the special pages unlocked
 *        in this run, or ever) as text.
 * @param flags One flag per node, or NULL.
 * @param out   Names separated by ','; "" when none.
 */
static void flags_text(const uint8_t *flags, char *out, size_t size) {
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; flags && i < book_chapter_count(app.book); i++) {
        const char *name = book_node_name(app.book, i);
        if (!flags[i] || !name || n + strlen(name) + 2 > size) continue;
        n += (size_t)snprintf(out + n, size - n, "%s%s", n ? "," : "", name);
    }
}

/** @brief The victory endings found, as "node:score" separated by ','. */
static void victories_text(char *out, size_t size) {
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; app.adv.victory && i < book_chapter_count(app.book); i++) {
        const char *name = book_node_name(app.book, i);
        if (app.adv.victory[i] < 0 || n + strlen(name) + 16 > size) continue;
        n += (size_t)snprintf(out + n, size - n, "%s%s:%d", n ? "," : "", name, app.adv.victory[i]);
    }
}

/** @brief The choice marks, as "node/choice/mark" separated by ','. */
static void marks_text(char *out, size_t size) {
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; app.adv.marks && i < book_chapter_count(app.book); i++)
        for (int k = 0; k < CYOA_MAX_CHOICES; k++) {
            const char *name = book_node_name(app.book, i);
            int m = app.adv.marks[i * CYOA_MAX_CHOICES + k];
            if (!m || n + strlen(name) + 8 > size) continue;
            n += (size_t)snprintf(out + n, size - n, "%s%s/%d/%d", n ? "," : "", name, k, m);
        }
}

/** @brief This run's decisions as saved: "node/choice", separated by ','. */
static void path_text(char *out, size_t size) {
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; i < app.adv.path_n; i++) {
        const char *name = book_node_name(app.book, app.adv.path[i] / CYOA_MAX_CHOICES);
        if (!name || n + strlen(name) + 6 > size) break;
        n += (size_t)snprintf(out + n, size - n, "%s%s/%d", n ? "," : "", name, app.adv.path[i] % CYOA_MAX_CHOICES);
    }
}

/** @brief Add a decision to this run's path (the oldest drops out when it is full). */
static void path_add(int chapter, int choice) {
    if (app.adv.path_n == CYOA_PATH_MAX) memmove(app.adv.path, app.adv.path + 1, (CYOA_PATH_MAX - 1) * sizeof(int));
    else app.adv.path_n++;
    app.adv.path[app.adv.path_n - 1] = chapter * CYOA_MAX_CHOICES + choice;
}

/** @brief Chapter of a node name given by length (not NUL-terminated), or -1. */
static int chapter_named(const char *name, size_t len) {
    for (int i = 0; i < book_chapter_count(app.book); i++) {
        const char *n = book_node_name(app.book, i);
        if (strlen(n) == len && !memcmp(n, name, len)) return i;
    }
    return -1;
}

/** @brief Fill the open gamebook's runtime adventure from a saved one (its arrays already allocated). */
static void adv_restore(const Adventure *a) {
    snprintf(app.adv.items, sizeof(app.adv.items), "%s", a->items);
    snprintf(app.adv.found, sizeof(app.adv.found), "%s", a->found);
    app.adv.read = a->read;
    app.adv.decisions = a->decisions;
    app.adv.best = a->best;
    app.adv.path_n = 0;
    for (const char *p = a->path; *p;) { /* node/choice */
        const char *e = strchr(p, ','), *slash = memchr(p, '/', e ? (size_t)(e - p) : strlen(p));
        int c = slash ? chapter_named(p, (size_t)(slash - p)) : -1, k = slash ? atoi(slash + 1) : -1;
        if (c >= 0 && k >= 0 && k < CYOA_MAX_CHOICES) path_add(c, k);
        p = e ? e + 1 : p + strlen(p);
    }
    for (const char *p = a->victories; *p;) { /* node:score */
        const char *e = strchr(p, ','), *colon = memchr(p, ':', e ? (size_t)(e - p) : strlen(p));
        int c = colon ? chapter_named(p, (size_t)(colon - p)) : -1;
        if (c >= 0) app.adv.victory[c] = atoi(colon + 1);
        p = e ? e + 1 : p + strlen(p);
    }
    for (const char *p = a->marks; *p;) { /* node/choice/mark */
        const char *e = strchr(p, ','), *slash = memchr(p, '/', e ? (size_t)(e - p) : strlen(p));
        int c = slash ? chapter_named(p, (size_t)(slash - p)) : -1, k = 0, m = 0;
        if (c >= 0 && sscanf(slash + 1, "%d/%d", &k, &m) == 2 && k >= 0 && k < CYOA_MAX_CHOICES && m > 0 && m < MARK_COUNT)
            app.adv.marks[c * CYOA_MAX_CHOICES + k] = (uint8_t)m;
        p = e ? e + 1 : p + strlen(p);
    }
}

static void event_settle(Adventure *a);

/** @brief Remember where the open book is (in memory; written on exit). */
static void remember(void) {
    if (app.comic) pos_store(app.book_path, app.cpage, 0, percent()); /* comics: the page */
    if (!app.book || !app.layout.count) return;
    if (book_fmt(app.book) != FMT_CYOA) {
        pos_store(app.book_path, app.chapter, (long)app.layout.lines[app.top].off, percent());
        return;
    }
    static Adventure a; /* 3 KB: off the stack */
    memset(&a, 0, sizeof(a));
    a.book = (BookPos){ "", app.chapter, (long)app.layout.lines[app.top].off, percent() };
    if (app.adv.ref_from >= 0) { /* reading a special page: the story's place */
        a.book.chapter = app.adv.ref_from;
        a.book.offset = app.adv.ref_off;
    }
    snprintf(a.book.path, sizeof(a.book.path), "%s", app.book_path);
    flags_text(app.adv.unlocked, a.unlocked, sizeof(a.unlocked));
    a.decisions = app.adv.decisions;
    a.best = app.adv.best;
    victories_text(a.victories, sizeof(a.victories));
    marks_text(a.marks, sizeof(a.marks));
    path_text(a.path, sizeof(a.path));
    snprintf(a.items, sizeof(a.items), "%s", app.adv.items);
    a.read = app.adv.read;
    flags_text(app.adv.seen, a.seen, sizeof(a.seen));
    snprintf(a.found, sizeof(a.found), "%s", app.adv.found);
    event_settle(&a);
    adv_save(app.book, &a);
}

/** @brief Page geometry for the current settings. */
static void set_geometry(void) {
    app.geom = (PageGeom){ SCREEN_W, SCREEN_H, 40, 24, spacing[cfg.spacing], &img_source,
                           art_paper[paper_level(themes[theme_index()].name)] };
}

/** @brief Open the font set for the current settings. @return 1 on success. */
static int open_fonts(void) {
    rend_fonts_close(app.fonts);
    app.fonts = NULL;
    int fi = font_index();
    if (fi < 0) return 0;
    app.fonts = rend_fonts_open((const char *const *)families[fi].files, text_px[cfg.size]);
    return app.fonts != NULL;
}

/**
 * @brief Load and lay out a chapter.
 * @param offset Byte offset to show at the top, or -1 for the last page.
 * @return 1 on success.
 */
static int open_chapter(int chapter, long offset) {
    doc_free(&app.doc);
    layout_free(&app.layout);
    img_cache_clear(); /* only the open chapter's pictures are ever kept */
    img_ctx.book = app.book;
    img_ctx.chapter = chapter;
    int loaded = app.adv.ref_from >= 0 ? book_load_reference(app.book, chapter, &app.doc)
                                   : book_load_chapter(app.book, chapter, &app.doc);
    if (!loaded || !rend_layout(app.fonts, &app.doc, &app.geom, &app.layout))
        return 0;
    app.chapter = chapter;
    app.empty = !doc_has_text(&app.doc);
    app.top = offset < 0 ? layout_max_top(&app.layout) : layout_line_at(&app.layout, (uint32_t)offset);
    app.choice = 0;
    app.page_dirty = app.dirty = 1;
    return 1;
}

/** @brief Lay the current chapter out again (text settings changed), keeping the place. */
static void relayout(void) {
    long off = app.layout.count ? (long)app.layout.lines[app.top].off : 0;
    open_fonts();
    set_geometry();
    open_chapter(app.chapter, off);
    counter_start();
}

/**
 * @brief Move to the next / previous chapter with text (covers are skipped).
 * @param dir    +1 or -1.
 * @param at_end Land on the chapter's last page (going back).
 * @return 1 when it moved.
 */
static int step_chapter(int dir, int at_end) {
    int n = book_chapter_count(app.book), from = app.chapter;
    long from_off = app.layout.count ? (long)app.layout.lines[app.top].off : 0;
    for (int c = app.chapter + dir; c >= 0 && c < n; c += dir) {
        if (!open_chapter(c, at_end ? -1 : 0)) continue;
        if (!app.empty) return 1;
    }
    open_chapter(from, from_off); /* nothing further: stay */
    return 0;
}

/**
 * @brief The layout lines of a gamebook choice.
 * @param k     Choice (0-based).
 * @param first Out: its first line.
 * @param last  Out: its last line.
 * @return 0 when the node has no such choice.
 */
static int choice_lines(int k, int *first, int *last) {
    *first = *last = -1;
    for (int i = 0; i < app.layout.count; i++)
        if (app.layout.lines[i].choice == k + 1) {
            if (*first < 0) *first = i;
            *last = i;
        }
    return *first >= 0;
}

/** @brief Gamebook: can the reader take choice k of the page shown ("needs" met; a special page's back: always)? */
static int choice_open(int k) {
    return app.adv.ref_from >= 0 || book_choice_open(app.book, app.chapter, k, app.adv.items);
}

/**
 * @brief Gamebook choices the page shows whole: a choice can only be selected
 *        on screen, so the selection moves onto the nearest of them.
 * @return How many choices the node has, or 0 when none is whole on this page.
 */
static int choices_visible(void) {
    if (!app.book || book_fmt(app.book) != FMT_CYOA) return 0;
    int targets[CYOA_MAX_CHOICES] = { 0 };
    int n = app.adv.ref_from >= 0 ? 1 : book_choices(app.book, app.chapter, targets);
    int end = layout_page_end(&app.layout, app.top), lo = -1, hi = -1, first, last;
    for (int k = 0; k < n; k++)
        if (choice_lines(k, &first, &last) && first >= app.top && last < end) {
            if (lo < 0) lo = k;
            hi = k;
        }
    if (lo < 0) return 0;
    if (app.choice < lo) app.choice = lo;
    if (app.choice > hi) app.choice = hi;
    for (int d = 1; !choice_open(app.choice) && d <= hi - lo; d++) { /* off a locked one: the nearest open */
        if (app.choice + d <= hi && choice_open(app.choice + d)) app.choice += d;
        else if (app.choice - d >= lo && choice_open(app.choice - d)) app.choice -= d;
    }
    return n;
}

/**
 * @brief Gamebook: the next choice the reader can take from the selected one.
 * @param dir -1 up, 1 down.
 * @param n   Choices of the node.
 * @return Its index, or -1 when there is none that way.
 */
static int choice_step(int dir, int n) {
    for (int k = app.choice + dir; k >= 0 && k < n; k += dir)
        if (choice_open(k)) return k;
    return -1;
}

/** @brief Scroll so the selected choice is whole on screen. */
static void choice_reveal(void) {
    int first, last, max = layout_max_top(&app.layout);
    if (!choice_lines(app.choice, &first, &last)) return;
    while (app.top < max && layout_page_end(&app.layout, app.top) <= last) app.top++;
    if (first < app.top) app.top = first;
    app.page_dirty = 1;
}

/* ---- NekoBit: a gamebook's milestones, told to MinUI's companion -------------------------
 * Facts only, through the journal (nekobit_events.h): an ending, the first death, a special
 * page or an item found for the first time. minui decides what they are worth and pays each
 * once, by its own ledger, so a deleted save or a copied book never pays twice. */

#define DWELL_MS_PER_WORD 120   /**< 500 words a minute: faster than anyone reads, so only skipping fails... */
#define DWELL_MIN_MS      2000  /**< ...with a floor for short pages and pictures... */
#define DWELL_MAX_MS      25000 /**< ...and a ceiling for long ones. */

/** @brief A key for one node of the open book (an ending, a special page): the book and the node's name. */
static uint64_t nb_node_key(int chapter) { return NB_keyStr(app.adv.key, book_node_name(app.book, chapter)); }

/**
 * @brief Tell NekoBit about a milestone of the open gamebook; its banner names the book.
 *        Every record carries the book's size (c), for minui's rules on small books.
 *        Nothing shows here: the event screen's trophy pill is the feedback.
 * @return 1 when the record was written.
 */
static int nb_tell(int kind, uint64_t key, int a, int b) {
    return !NB_report(NB_APP_READER, kind, key, a, b, app.adv.size, book_title(app.book));
}

/** @brief Words of a Doc's text, pictures' paths left out (paragraphs of BLK_IMAGE / BLK_FIGURE). */
static int doc_words(const Doc *d) {
    int words = 0, in_word = 0, kind = BLK_P;
    for (size_t i = 0; d->text && i < d->len; i++) {
        uint8_t c = (uint8_t)d->text[i];
        if (c >= DOC_BLOCK && c < DOC_BLOCK + BLK_COUNT) {
            kind = c - DOC_BLOCK;
            in_word = 0;
        } else if (c > DOC_STYLE + STYLE_COUNT - 1 && c <= ' ') {
            in_word = 0; /* a space or a line break (style switches don't end a word) */
        } else if (c > ' ' && kind != BLK_IMAGE && kind != BLK_FIGURE && !in_word) {
            words++;
            in_word = 1;
        }
    }
    return words;
}

/** @brief The story has just reached the node on screen: the time its page is read from starts now. */
static void dwell_start(void) {
    app.adv.node_at = SDL_GetTicks();
    app.adv.node_words = doc_words(&app.doc);
}

/**
 * @brief The node on screen has been read, not skimmed: it stayed long enough for its words
 *        (DWELL_MS_PER_WORD each, between DWELL_MIN_MS and DWELL_MAX_MS). Only decisions
 *        taken after reading count toward an ending's reward.
 */
static int dwell_read(void) {
    long need = (long)app.adv.node_words * DWELL_MS_PER_WORD;
    need = need < DWELL_MIN_MS ? DWELL_MIN_MS : need > DWELL_MAX_MS ? DWELL_MAX_MS : need;
    return (long)(SDL_GetTicks() - app.adv.node_at) >= need;
}

/** @brief Is a name in a list of names separated by ','? */
static int name_listed(const char *list, const char *name, size_t len) {
    for (const char *p = list; *p;) {
        size_t n = strcspn(p, ",");
        if (n == len && !memcmp(p, name, len)) return 1;
        p += n + (p[n] == ',');
    }
    return 0;
}

/** @brief Set the flag of each node named in a list (names separated by ','). */
static void flags_restore(uint8_t *flags, const char *names) {
    for (int i = 0; flags && i < book_chapter_count(app.book); i++) {
        const char *name = book_node_name(app.book, i);
        if (name && name_listed(names, name, strlen(name))) flags[i] = 1;
    }
}

/** @brief A special page unlocked for the first time in this book: the page, and how many of the book's are found. */
static void nb_page(int chapter) {
    nb_tell(NB_RD_PAGE, nb_node_key(chapter), 0, 0);
    int seen = 0, total = 0;
    for (int i = 0; i < book_chapter_count(app.book); i++)
        if (book_special_locked(app.book, i)) {
            total++;
            seen += app.adv.seen[i] != 0;
        }
    nb_tell(NB_RD_PAGES, app.adv.key, seen, total);
}

/** @brief After a "give": each item this book never gave before joins its found list and is reported with its count. */
static void nb_items(void) {
    for (const char *p = app.adv.items; *p;) {
        size_t len = strcspn(p, ","), n = strlen(app.adv.found);
        if (len && !name_listed(app.adv.found, p, len) && n + len + 2 <= sizeof(app.adv.found)) {
            snprintf(app.adv.found + n, sizeof(app.adv.found) - n, "%s%.*s", n ? "," : "", (int)len, p);
            int count = 1;
            for (const char *q = app.adv.found; (q = strchr(q, ',')); q++) count++;
            nb_tell(NB_RD_ITEM, app.adv.key, count, 0);
        }
        p += len + (p[len] == ',');
    }
}

/** @brief Gamebook: mark the special pages that reaching a node unlocks (NekoBit hears of new ones). */
static void visit(int chapter) {
    for (int i = 0; app.adv.unlocked && i < book_chapter_count(app.book); i++) {
        if (!book_special_unlocked_by(app.book, i, chapter)) continue;
        app.adv.unlocked[i] = 1;
        if (app.adv.seen && !app.adv.seen[i]) { /* the first time in this book: NekoBit hears of it */
            app.adv.seen[i] = 1;
            nb_page(i);
        }
    }
}

/** @brief Gamebook: the story goes on to a node (its special pages unlock, its reading time starts). */
static void arrive(int chapter) {
    if (!open_chapter(chapter, 0)) return;
    visit(chapter);
    dwell_start();
}

/** @brief Gamebook: leave a special page for the place in the story it was opened from. */
static void story_return(void) {
    int to = app.adv.ref_from;
    long off = app.adv.ref_off;
    app.adv.ref_from = -1;
    open_chapter(to, off);
}

/**
 * @brief Gamebook: read a special page out of the story; the story's place is kept
 *        (opening another one from a special page still goes back to the story).
 */
static void open_reference(int chapter) {
    int from = app.adv.ref_from;
    if (from < 0) {
        app.adv.ref_off = app.layout.count ? (long)app.layout.lines[app.top].off : 0;
        from = app.chapter;
    }
    app.adv.ref_from = from;
    if (!open_chapter(chapter, 0)) story_return();
}

/* ---- events: the death / victory screen and the run's score ---- */

#define DOT_MS    110 /**< Each decision dot of the event's pill fills in this long... */
#define BONUS_MS  600 /**< ...then the event's own points join the score. */
#define REVEAL_MS 420 /**< The choices glide up into view. */

/** The event screen shown (over the reader: the page waits under it). */
static struct {
    int      active;
    char     name[64];
    int      outcome;
    int      from;        /**< The node that triggered it. */
    int      then;        /**< Where A goes next: a chapter, or -1 to start again. */
    Uint32   at;          /**< When it appeared (the pill's animation). */
    int      dots, points;
    uint8_t *art;         /**< Its picture's colour indices, or NULL. */
    int      art_w, art_h, art_inv;
    uint8_t *jumps;       /**< The run's path: one MARK_* per dot (the choice taken, with its mark), or NULL. */
} event;

/** A smooth scroll that brings all of a node's choices into view; the cursor waits for it. */
static struct {
    int    active;
    int    from_top;      /**< Top line it starts from (app.top is already the end). */
    int    dy;            /**< Pixels it travels. */
    Uint32 at;
} reveal;

/** @brief Leave the event screen (its picture freed). */
static void event_end(void) {
    free(event.art);
    event.art = NULL;
    free(event.jumps);
    event.jumps = NULL;
    event.active = 0;
}

/** @brief Good endings of the book (story nodes whose event is a victory) and how many were found. */
static void good_endings(int *found, int *total, int *score) {
    *found = *total = *score = 0;
    for (int i = 0; i < book_chapter_count(app.book); i++) {
        const char *ev = book_node_event(app.book, i);
        if (ev && book_event_outcome(app.book, ev) == EVENT_VICTORY) (*total)++;
        if (app.adv.victory && app.adv.victory[i] >= 0) {
            (*found)++;
            *score += app.adv.victory[i];
        }
    }
}

/** @brief Score of the run when the event shows: 10 points per decision, plus the event's points. */
static int event_score(void) { return event.dots * 10 + event.points; }

/**
 * @brief Show an event: its picture, title and the run's progress; the victory
 *        ending and the best score are recorded now, and NekoBit hears of a victory
 *        this save hasn't found yet or the first death since the book opened.
 * @param name Event name (the node's "event").
 * @param then Where A goes after it: a chapter, or -1 to start again.
 */
static void event_start(const char *name, int then) {
    event_end();
    snprintf(event.name, sizeof(event.name), "%s", name);
    event.outcome = book_event_outcome(app.book, name);
    event.points = book_event_points(app.book, name);
    event.dots = app.adv.decisions;
    if (event.dots > 0 && (event.jumps = malloc((size_t)event.dots))) { /* the path's icons (diamonds before it, if cut) */
        int lead = event.dots - app.adv.path_n;
        for (int i = 0; i < event.dots; i++) {
            int m = i < lead || !app.adv.marks ? MARK_NONE : app.adv.marks[app.adv.path[i - lead]]; /* the newest path_n */
            event.jumps[i] = (uint8_t)(m < MARK_COUNT ? m : MARK_NONE);
        }
    }
    event.from = app.chapter;
    event.then = then;
    int fresh = event.outcome == EVENT_VICTORY && app.adv.victory && app.adv.victory[event.from] < 0;
    int score = event_score();
    if (event.outcome == EVENT_VICTORY && app.adv.victory && score > app.adv.victory[event.from])
        app.adv.victory[event.from] = score;
    if (score > app.adv.best) app.adv.best = score;
    /* every victory: NekoBit pays an ending once, and only once reached reading (minui's rules), so a
     * skimmed first run doesn't use it up; a fresh one also moves the book's victories forward */
    if (event.outcome == EVENT_VICTORY) nb_tell(NB_RD_ENDING, nb_node_key(event.from), app.adv.read, NB_RD_BOOK32(app.adv.key));
    if (fresh) {
        int found, total, sum;
        good_endings(&found, &total, &sum);
        nb_tell(NB_RD_VICTORIES, app.adv.key, found, total);
    } else if (event.outcome == EVENT_DEATH && !app.adv.death_told) /* NekoBit pays a book's first death only */
        app.adv.death_told = nb_tell(NB_RD_DEATH, app.adv.key, 0, 0);

    /* one of its own pictures, else one of the built-in ones: at random */
    int c = book_event_chapter(app.book, name), w = 0, h = 0, inv = 1, arts = book_node_art_count(app.book, c);
    const char *cmd = arts ? book_node_art_pick(app.book, c, rand() % arts, &w, &h, &inv) : NULL;
    if (!cmd && (arts = event_builtin_count(event.outcome))) {
        cmd = event_builtin_art(event.outcome, rand() % arts, &w, &h);
        inv = 1;
    }
    if (cmd && (event.art = malloc((size_t)w * (size_t)h)) && vecart_draw(cmd, w, h, event.art)) {
        event.art_w = w;
        event.art_h = h;
        event.art_inv = inv;
    } else {
        free(event.art);
        event.art = NULL;
    }
    uint16_t notes[SND_MAX_NOTES][3];
    int n = book_event_sound(app.book, name, notes, SND_MAX_NOTES);
    if (n) {
        SndNote sn[SND_MAX_NOTES];
        for (int i = 0; i < n; i++) sn[i] = (SndNote){ notes[i][0], notes[i][1], notes[i][2] };
        SND_playNotes(sn, n);
    } else if (event.outcome == EVENT_DEATH) SND_playSFX(SFX_DEATH);
    else if (event.outcome == EVENT_VICTORY) SND_playSFX(SFX_WIN);
    event.active = 1;
    event.at = SDL_GetTicks();
    reveal.active = 0;
    app.page_dirty = app.dirty = 1;
}

/** @brief The event screen's pill is still filling in. */
static int event_animating(Uint32 now) {
    return event.active && now - event.at < (Uint32)(event.dots * DOT_MS + BONUS_MS);
}

/**
 * @brief The adventure as saved while the event screen shows: the event is over,
 *        the book reopens where A leads (its score was recorded when it appeared).
 * @param a The adventure being saved; after an ending, a new run from the story's start.
 */
static void event_settle(Adventure *a) {
    if (!event.active) return;
    a->book.offset = 0;
    if (event.then >= 0) {
        visit(event.then); /* the special pages it unlocks, as A would */
        a->book.chapter = event.then;
        flags_text(app.adv.unlocked, a->unlocked, sizeof(a->unlocked));
        flags_text(app.adv.seen, a->seen, sizeof(a->seen)); /* and the pages it unlocks for the first time */
        snprintf(a->items, sizeof(a->items), "%s", app.adv.items);
    } else {
        a->book.chapter = book_story_start(app.book);
        a->decisions = a->read = 0;
        a->unlocked[0] = '\0';
        a->path[0] = '\0';
        a->items[0] = '\0';
    }
}

/** @brief Start the adventure again: a new run from the story's start, past the introduction (marks, endings found and best score stay). */
static void adventure_restart(void) {
    event_end();
    reveal.active = 0;
    app.adv.ref_from = -1;
    app.adv.decisions = app.adv.read = 0;
    app.adv.path_n = 0;
    app.adv.items[0] = '\0';
    if (app.adv.unlocked) memset(app.adv.unlocked, 0, (size_t)book_chapter_count(app.book));
    arrive(book_story_start(app.book));
}

/** @brief A on the event screen: on to where the story goes, or start again after an ending. */
static void event_continue(void) {
    int to = event.then;
    event_end();
    if (to < 0) adventure_restart();
    else arrive(to);
    app.page_dirty = app.dirty = 1;
}

static void page_compose(int top, int sel, int tex);

/**
 * @brief After a move down: when the choices have started to show but not all of
 *        them, glide on until the last one is whole; the cursor appears after.
 */
static void reveal_choices(void) {
    if (!app.book || book_fmt(app.book) != FMT_CYOA || event.active) return;
    int targets[CYOA_MAX_CHOICES], n = app.adv.ref_from >= 0 ? 1 : book_choices(app.book, app.chapter, targets);
    int first, last, f0, l0, end = layout_page_end(&app.layout, app.top), max = layout_max_top(&app.layout);
    if (!choice_lines(0, &f0, &l0) || !choice_lines(n - 1, &first, &last)) return;
    if (f0 >= end || last < end) return; /* not on screen yet, or already whole */
    int t = app.top;
    while (t < max && layout_page_end(&app.layout, t) <= last) t++;
    if (t == app.top || t > end) return; /* nothing to do, or more than a page away */
    reveal.from_top = app.top;
    reveal.dy = app.layout.lines[t].y - app.layout.lines[app.top].y;
    reveal.at = SDL_GetTicks();
    page_compose(app.top, -1, 0);
    page_compose(t, -1, 1);
    app.top = t;
    reveal.active = 1;
    app.dirty = 1;
}

/**
 * @brief Gamebook: follow the selected choice (always forward: there is no way back).
 *        A real decision counts as read when its page stayed long enough (dwell_read());
 *        items given for the first time in this book are reported to NekoBit.
 */
static void follow_choice(void) {
    if (app.adv.ref_from >= 0) {
        story_return();
        return;
    }
    int targets[CYOA_MAX_CHOICES] = { 0 };
    int n = book_choices(app.book, app.chapter, targets);
    if (app.choice >= n || !choice_open(app.choice)) return; /* a locked choice can't be taken */
    int to = targets[app.choice];
    if (n > 1) { /* a real decision: one more dot, and a step on the contents' trail */
        app.adv.decisions++;
        app.adv.read += dwell_read(); /* NekoBit: taken after reading its page, not skimming it */
        path_add(app.chapter, app.choice);
    }
    const char *ev = book_node_event(app.book, app.chapter);
    int kind = book_event_item_kind(app.book, ev); /* "give" / "take": the page's items; nothing changed, no screen */
    if (kind && !book_node_apply_items(app.book, app.chapter, kind > 0, app.adv.items, sizeof(app.adv.items))) ev = NULL;
    else if (kind) ev = book_item_event(app.book, app.chapter, ev); /* the book's own screen for the item, if any */
    if (kind > 0 && ev) nb_items();
    if (ev) event_start(ev, to); /* the event first, then on (an ending: start again) */
    else if (to < 0) adventure_restart();
    else arrive(to);
}

/**
 * @brief Gamebook: past the last page of a picture page with nothing to decide
 *        (book_node_passthrough), go on to the next node as its only choice would.
 * @return 1 when it went on.
 */
static int pass_on(void) {
    if (!app.book || app.adv.ref_from >= 0 || !book_node_passthrough(app.book, app.chapter)) return 0;
    if (layout_page_end(&app.layout, app.top) < app.layout.count) return 0; /* more of the picture first */
    app.choice = 0;
    follow_choice();
    return 1;
}

/** @brief Next page (or chapter). */
static void next_page(void) {
    int end = layout_page_end(&app.layout, app.top);
    if (end < app.layout.count) {
        app.top = end;
        app.page_dirty = 1;
    } else if (book_fmt(app.book) != FMT_CYOA) step_chapter(1, 0);
}

/** @brief Previous page (or chapter; a gamebook stays in its node). */
static void prev_page(void) {
    if (app.top > 0) {
        app.top = layout_page_back(&app.layout, app.top);
        app.page_dirty = 1;
    } else if (book_fmt(app.book) != FMT_CYOA) step_chapter(-1, 1);
}

/** @brief Scroll by lines (clamped to the chapter). */
static void scroll_lines(int n) {
    int t = app.top + n, max = layout_max_top(&app.layout);
    if (t > max) t = max;
    if (t < 0) t = 0;
    if (t != app.top) { app.top = t; app.page_dirty = 1; }
}

/** @brief Scroll by half a page. */
static void scroll_half(int dir) {
    const Layout *l = &app.layout;
    int target = l->lines[app.top].y + dir * l->page_h / 2, t = app.top;
    if (dir > 0) while (t < l->count - 1 && l->lines[t + 1].y <= target) t++;
    else while (t > 0 && l->lines[t].y > target) t--;
    if (t == app.top) t += dir; /* always move at least a line */
    scroll_lines(t - app.top);
}

/** @brief Jump to a book page (1-based; needs counted()). */
static void goto_page(int page) {
    int c = 0, before = 0, n = book_chapter_count(app.book);
    while (c < n - 1 && before + app.counter->pages[c] < page) before += app.counter->pages[c++];
    if (c != app.chapter && !open_chapter(c, 0)) return;
    int k = clampi(page - before - 1, app.layout.page_count);
    app.top = app.layout.pages[k];
    app.page_dirty = app.dirty = 1;
}

/** @brief Free the textures of the comic page shown. */
static void comic_free_page(void) {
    for (int i = 0; i < app.ctiles; i++) SDL_DestroyTexture(app.ctex[i]);
    app.ctiles = 0;
}

/** @brief Largest pan of the comic page shown, in screen pixels. */
static float pan_max_x(void) { return app.cp.dw > SCREEN_W ? (float)(app.cp.dw - SCREEN_W) : 0; }
static float pan_max_y(void) { return app.cp.dh > SCREEN_H ? (float)(app.cp.dh - SCREEN_H) : 0; }

/**
 * @brief Show a comic page: the previous one is freed first, the new one is
 *        decoded for the fit mode, uploaded in strips and its pixels freed.
 * @param at_end Start at the bottom (going back a page).
 */
static void comic_show(int page, int at_end) {
    comic_free_page();
    ComicPage p;
#ifdef NEKOREADER_TEST
    Uint64 t0 = SDL_GetPerformanceCounter();
#endif
    int ok = comic_load(app.comic, page, (ComicFit)app.cfit, SCREEN_W, SCREEN_H, &p);
#ifdef NEKOREADER_TEST
    SDL_Log("comic page %d: %.1f ms, stored %dx%d, shown %dx%d", page + 1,
            (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency(), p.bw, p.bh, p.dw, p.dh);
#endif
    if (!ok) {
        SDL_Log("comic: page %d can't be decoded", page + 1);
        memset(&app.cp, 0, sizeof(app.cp));
    } else {
        for (int y = 0; y < p.bh && app.ctiles < COMIC_TILES; y += COMIC_TILE_H) {
            int h = p.bh - y < COMIC_TILE_H ? p.bh - y : COMIC_TILE_H;
            SDL_Texture *t = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STATIC, p.bw, h);
            if (!t) break;
            SDL_UpdateTexture(t, NULL, p.px + (size_t)y * p.bw, p.bw * 2);
            app.ctex[app.ctiles++] = t;
        }
        free(p.px);
        p.px = NULL;
        app.cp = p;
    }
    app.cpage = page;
    app.panx = cfg.rtl ? pan_max_x() : 0; /* manga starts on the right */
    app.pany = at_end ? pan_max_y() : 0;
    app.hpan = 0;
    app.vx = app.vy = 0;
    app.dirty = 1;
}

/** @brief Next / previous comic page (dir +1 / -1). */
static void comic_step(int dir) {
    int p = app.cpage + dir;
    if (p >= 0 && p < app.cpages) comic_show(p, 0);
}

/** @brief Close the book or comic (position remembered), back to the library. */
static void close_book(void) {
    remember();
    img_cache_clear();
    counter_stop();
    doc_free(&app.doc);
    layout_free(&app.layout);
    book_close(app.book);
    app.book = NULL;
    free(app.adv.unlocked);
    free(app.adv.victory);
    free(app.adv.marks);
    free(app.adv.seen);
    app.adv.unlocked = app.adv.marks = app.adv.seen = NULL;
    app.adv.victory = NULL;
    app.adv.ref_from = -1;
    app.adv.path_n = 0;
    app.adv.items[0] = app.adv.found[0] = '\0';
    app.adv.read = app.adv.death_told = 0;
    event_end();
    reveal.active = 0;
    SND_quit();
    rend_fonts_close(app.fonts);
    app.fonts = NULL;
    comic_free_page();
    comic_close(app.comic);
    app.comic = NULL;
    app.overlay = OV_NONE;
    app.pill = PILL_HIDDEN;
}

static void draw(void);
static void library_load(void);

/** @brief Show an error and go back to the library on a key press. */
static void show_error(StrId id) {
    snprintf(app.message, sizeof(app.message), "%s", T(id));
    app.screen = SCR_MESSAGE;
    app.dirty = 1;
}

/**
 * @brief Open a .cbz at its saved page and fit mode.
 */
static void open_comic(const char *path) {
    static int img_ready;
    if (!img_ready) { /* SDL2_image loads its format libraries only for comics */
        IMG_Init(IMG_INIT_JPG | IMG_INIT_PNG | IMG_INIT_WEBP);
        img_ready = 1;
    }
    app.comic = comic_open(path);
    if (!app.comic) {
        SDL_Log("open %s: not a readable CBZ", path);
        show_error(S_CANT_OPEN);
        return;
    }
    snprintf(app.book_path, sizeof(app.book_path), "%s", path);
    snprintf(cfg.last, sizeof(cfg.last), "%s", path);
    app.cpages = comic_pages(app.comic);
    const BookPos *p = pos_find(path);
    app.cfit = cfg.fit; /* L1/R1 zoom is only for this reading: every comic opens with the Options fit */
    app.screen = SCR_COMIC;
    app.overlay = OV_NONE;
    comic_show(p ? clampi(p->chapter, app.cpages) : 0, 0);
}

/**
 * @brief Open a book or comic at its saved position (or its start).
 */
static void open_book(const char *book) {
    char path[512]; /* own copy: the caller may pass cfg.last, which is rewritten below */
    snprintf(path, sizeof(path), "%s", book);
    snprintf(app.message, sizeof(app.message), "%s", T(S_OPENING));
    app.screen = SCR_MESSAGE;
    draw();
    SDL_RenderPresent(renderer);
    if (book_format(path) == FMT_CBZ) {
        open_comic(path);
        return;
    }

    const char *err;
    app.book = book_open(path, &err);
    if (!app.book || !open_fonts()) {
        SDL_Log("open %s: %s", path, err);
        book_close(app.book);
        app.book = NULL;
        show_error(S_CANT_OPEN);
        if (!strncmp(err, BOOK_ERR_NEWER, strlen(BOOK_ERR_NEWER))) /* a newer format or feature: say which */
            snprintf(app.message, sizeof(app.message), T(S_NEEDS_NEWER), err + strlen(BOOK_ERR_NEWER));
        return;
    }
    snprintf(app.book_path, sizeof(app.book_path), "%s", path);
    snprintf(cfg.last, sizeof(cfg.last), "%s", path);
    book_set_restart_label(T(S_RESTART));
    book_set_back_label(T(S_BACK_STORY));
    book_set_continue_label(T(S_CONTINUE));
    set_geometry();
    app.adv.ref_from = -1;
    const BookPos *p = pos_find(path);
    static Adventure saved;
    if (book_fmt(app.book) == FMT_CYOA) { /* the adventure from its save file: place, unlocks, score, marks */
        adv_load(app.book, path, &saved);
        p = saved.book.chapter >= 0 ? &saved.book : NULL;
        int n = book_chapter_count(app.book);
        app.adv.unlocked = calloc((size_t)n, 1);
        app.adv.victory = malloc((size_t)n * sizeof(int));
        app.adv.marks = calloc((size_t)n * CYOA_MAX_CHOICES, 1);
        app.adv.seen = calloc((size_t)n, 1);
        if (!app.adv.unlocked || !app.adv.victory || !app.adv.marks || !app.adv.seen) {
            close_book();
            show_error(S_CANT_OPEN);
            return;
        }
        for (int i = 0; i < n; i++) app.adv.victory[i] = -1;
        adv_restore(&saved);
        app.adv.key = book_fingerprint(app.book);
        int nodes, words;
        book_size(app.book, &nodes, &words);
        app.adv.size = NB_RD_SIZE(nodes, words);
        if (cfg.sound && SND_init()) SND_setEnabled(1); /* the audio device is open only while a gamebook is */
        if (p) flags_restore(app.adv.unlocked, saved.unlocked);
        flags_restore(app.adv.seen, saved.seen);
    }
    int ok = p && open_chapter(p->chapter, p->offset);
    if (!ok) {
        ok = open_chapter(book_start_chapter(app.book), 0);
        if (ok && book_fmt(app.book) == FMT_CYOA) visit(app.chapter);
        if (ok && app.empty && book_fmt(app.book) != FMT_CYOA) step_chapter(1, 0);
    }
    if (!ok) {
        close_book();
        show_error(S_CANT_OPEN);
        return;
    }
    if (book_fmt(app.book) == FMT_CYOA) dwell_start(); /* a page read before closing the book is read again */
    counter_start();
    app.screen = SCR_READER;
    app.overlay = OV_NONE;
    app.dirty = app.page_dirty = 1;
}

/* ------------------------------------------------------------------ */
/* library                                                              */
/* ------------------------------------------------------------------ */

/** @brief Free the library entries. */
static void library_free(void) {
    for (int i = 0; i < app.entry_count; i++) {
        free(app.entries[i].name);
        free(app.entries[i].path);
        if (app.values) free(app.values[i]);
    }
    free(app.entries);
    free(app.values);
    app.entries = NULL;
    app.values = NULL;
    app.entry_count = 0;
}

/** @brief Folders first, then names (case-insensitive). */
static int entry_cmp(const void *a, const void *b) {
    const Entry *x = a, *y = b;
    if (x->is_dir != y->is_dir) return y->is_dir - x->is_dir;
    return strcasecmp(x->name, y->name);
}

/** @brief Does a format belong in the library filter? */
static int filter_match(BookFormat f) {
    switch (app.filter) {
    case LIB_EBOOKS: return f == FMT_EPUB || f == FMT_TXT || f == FMT_HTML || f == FMT_FB2;
    case LIB_COMICS: return f == FMT_CBZ;
    case LIB_EVENTURE: return f == FMT_CYOA;
    default: return f != FMT_NONE;
    }
}

/**
 * @brief Does a folder hold anything for the filter (searched a few levels deep)?
 */
static int dir_has_match(const char *dir, int depth) {
    DIR *d = opendir(dir);
    struct dirent *e;
    int found = 0;
    while (d && !found && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        if (filter_match(book_format(e->d_name))) { found = 1; break; }
        if (depth > 0) {
            char path[1100];
            struct stat st;
            snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
            if (!stat(path, &st) && S_ISDIR(st.st_mode)) found = dir_has_match(path, depth - 1);
        }
    }
    if (d) closedir(d);
    return found;
}

/** @brief List the current folder (books and sub-folders) for the filter. */
static void library_load(void) {
    library_free();
    DIR *d = opendir(app.dir);
    struct dirent *e;
    int cap = 0;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char path[1100];
        snprintf(path, sizeof(path), "%s/%s", app.dir, e->d_name);
        struct stat st;
        if (stat(path, &st)) continue;
        int is_dir = S_ISDIR(st.st_mode);
        if (is_dir ? !dir_has_match(path, 3) : !filter_match(book_format(e->d_name))) continue;
        if (app.entry_count == cap) {
            cap = cap ? cap * 2 : 64;
            Entry *n = realloc(app.entries, (size_t)cap * sizeof(Entry));
            if (!n) break;
            app.entries = n;
        }
        Entry *en = &app.entries[app.entry_count++];
        en->name = strdup(e->d_name);
        en->path = strdup(path);
        en->is_dir = is_dir;
        char *dot = is_dir ? NULL : strrchr(en->name, '.');
        if (dot && dot != en->name) *dot = '\0';
    }
    if (d) closedir(d);
    if (app.entry_count) qsort(app.entries, (size_t)app.entry_count, sizeof(Entry), entry_cmp);
    app.values = calloc((size_t)(app.entry_count ? app.entry_count : 1), sizeof(char *));
    for (int i = 0; i < app.entry_count && app.values; i++) {
        if (!app.entries[i].is_dir && book_format(app.entries[i].path) == FMT_CYOA) { /* endings and score */
            app.values[i] = adv_progress(app.entries[i].path);
            continue;
        }
        const BookPos *p = app.entries[i].is_dir ? NULL : pos_find(app.entries[i].path);
        if (p) {
            char v[8];
            snprintf(v, sizeof(v), "%d%%", p->percent);
            app.values[i] = strdup(v);
        }
    }
    app.selected = clampi(app.selected, app.entry_count ? app.entry_count : 1);
    app.dirty = 1;
}

/** @brief Select the entry with this path, if listed. */
static void library_select(const char *path) {
    for (int i = 0; i < app.entry_count; i++)
        if (!strcmp(app.entries[i].path, path)) app.selected = i;
}

/* ------------------------------------------------------------------ */
/* menus                                                                */
/* ------------------------------------------------------------------ */

/** @brief A book (text or comic) is open. */
static int book_is_open(void) { return app.book || app.comic; }

/** @brief The open book is a gamebook. */
static int is_cyoa(void) { return app.book && book_fmt(app.book) == FMT_CYOA; }

#define ROW_BACK (-2) /**< Gamebook contents row: back to the adventure. */

/**
 * @brief Gamebook contents: the introduction (a special start node), "Back to the
 *        Adventure", then the other special pages listed now, in book order (with
 *        only items held, just "Back to the Adventure": the contents show them).
 * @param row A row, or -1.
 * @return The row's chapter (ROW_BACK for that row, -1 past the end), or with row -1
 *         how many rows there are (0 when there are no special pages to list nor items).
 */
static int special_row(int row) {
    int n = 0, start = book_start_chapter(app.book), pages = 0;
    if (!app.adv.unlocked) return row < 0 ? 0 : -1;
    int intro = book_special_listed(app.book, start, app.adv.unlocked);
    if (intro && n++ == row) return start;
    if (n++ == row) return ROW_BACK;
    for (int i = 0; i < book_chapter_count(app.book); i++)
        if (i != start && book_special_listed(app.book, i, app.adv.unlocked)) {
            pages++;
            if (n++ == row) return i;
        }
    return row >= 0 ? -1 : intro || pages || app.adv.items[0] ? n : 0;
}

/** @brief Open the pause menu (MENU while reading). */
static void pause_open(void) {
    int n = 0;
    app.pause_rows[n++] = P_CONTINUE;
    if (app.book && (!is_cyoa() || special_row(-1))) app.pause_rows[n++] = P_CONTENTS;
    if (!is_cyoa()) app.pause_rows[n++] = P_GOTO;
    if (is_cyoa()) app.pause_rows[n++] = P_RESTART;
    app.pause_rows[n++] = P_OPTIONS;
    app.pause_rows[n++] = P_LIBRARY;
    app.pause_count = n;
    app.pause_sel = 0;
    app.overlay = OV_PAUSE;
    app.pill = PILL_HIDDEN;
    app.dirty = 1;
}

/**
 * @brief Open the options: from the pause menu (over the page, the open book's
 *        own settings) or from the main menu (every setting, on black).
 */
static void options_open(int from_book) {
    int n = 0;
    int text = !from_book || app.book, comic = !from_book || app.comic;
    if (text) {
        app.opt_rows[n++] = O_SIZE;
        app.opt_rows[n++] = O_SPACING;
        app.opt_rows[n++] = O_THEME;
        if (family_count > 1) app.opt_rows[n++] = O_FONT;
        if (!from_book || !is_cyoa()) app.opt_rows[n++] = O_SHOULDER;
        if (!from_book || is_cyoa()) app.opt_rows[n++] = O_PAPER;
        if (!from_book || is_cyoa()) app.opt_rows[n++] = O_SOUND;
    }
    if (comic) {
        app.opt_rows[n++] = O_FIT;
        app.opt_rows[n++] = O_DIRECTION;
        app.opt_rows[n++] = O_SCROLL;
    }
    if (bright.lib) app.opt_rows[n++] = O_BRIGHTNESS;
    app.opt_count = n;
    app.opt_sel = 0;
    if (from_book) app.overlay = OV_OPTIONS;
    else app.screen = SCR_OPTIONS;
    app.dirty = 1;
}

/** @brief Change an option by dir (-1 / +1). */
static void option_change(int row, int dir) {
    switch (row) {
    case O_SIZE: {
        int v = clampi(cfg.size + dir, 3);
        if (v != cfg.size) { cfg.size = v; if (app.book) relayout(); }
        break;
    }
    case O_SPACING: {
        int v = clampi(cfg.spacing + dir, 3);
        if (v != cfg.spacing) { cfg.spacing = v; if (app.book) relayout(); }
        break;
    }
    case O_THEME: {
        int i = (theme_index() + (dir > 0 ? 1 : -1) + theme_count) % theme_count;
        snprintf(cfg.theme, sizeof(cfg.theme), "%s", themes[i].name);
        app.geom.art_paper = art_paper[paper_level(themes[i].name)]; /* each theme has its own */
        app.page_dirty = 1;
        break;
    }
    case O_FONT: {
        int i = (font_index() + (dir > 0 ? 1 : -1) + family_count) % family_count;
        snprintf(cfg.font, sizeof(cfg.font), "%s", families[i].name);
        if (app.book) relayout();
        break;
    }
    case O_SHOULDER: cfg.shoulder = !cfg.shoulder; break;
    case O_SOUND:
        cfg.sound = !cfg.sound;
        SND_setEnabled(cfg.sound);
        SND_playSFX(SFX_MOVE);
        break;
    case O_PAPER: { /* for the theme in use */
        const char *name = themes[theme_index()].name;
        paper_set(name, clampi(paper_level(name) + dir, 3));
        app.geom.art_paper = art_paper[paper_level(name)];
        app.page_dirty = 1;
        break;
    }
    case O_FIT: /* the setting: every comic opens this way (and the open one switches now) */
        cfg.fit = (cfg.fit + (dir > 0 ? 1 : FIT_COUNT - 1)) % FIT_COUNT;
        if (app.comic) {
            app.cfit = cfg.fit;
            comic_show(app.cpage, 0);
        }
        break;
    case O_SCROLL: cfg.scroll = clampi(cfg.scroll + dir, 3); break;
    case O_DIRECTION:
        cfg.rtl = !cfg.rtl;
        if (app.comic) app.panx = cfg.rtl ? pan_max_x() : 0;
        break;
    case O_BRIGHTNESS:
        if (bright.lib) bright.set(clampi(bright.get() + dir, 11));
        break;
    default: break;
    }
    app.dirty = 1;
}

/** @brief Pages of the open book for the page selector (0 while a text book is still being counted). */
static int total_pages(void) {
    if (app.comic) return app.cpages;
    return counted() ? app.counter->total : 0;
}

/** @brief Open the page selector on the current page. */
static void goto_open(Overlay from) {
    app.goto_page = app.comic ? app.cpage + 1 : book_page();
    app.goto_from = from;
    app.overlay = OV_GOTO;
    app.pill = PILL_HIDDEN;
    app.dirty = 1;
}

/* ------------------------------------------------------------------ */
/* contents                                                             */
/* ------------------------------------------------------------------ */

/** @brief Contents entries: the book's TOC, or one row per chapter (a gamebook's: its special pages). */
static int toc_rows(const TocItem **toc) {
    int n;
    *toc = book_toc(app.book, &n);
    if (is_cyoa()) return special_row(-1);
    return n ? n : book_chapter_count(app.book);
}

/** @brief Chapter of a contents row. */
static int toc_chapter(int row) {
    int real;
    const TocItem *toc = book_toc(app.book, &real);
    if (is_cyoa()) return special_row(row);
    return real ? toc[row].chapter : row;
}

/** @brief Open the contents on the entry of the current chapter. */
static void toc_open(void) {
    const TocItem *toc;
    int n = toc_rows(&toc);
    if (!n) return; /* a gamebook without special pages */
    app.toc_sel = 0;
    for (int i = 0; i < n; i++) /* a gamebook: the special page open, else "Back to the Adventure" */
        if (is_cyoa() ? toc_chapter(i) == (app.adv.ref_from >= 0 ? app.chapter : ROW_BACK) : toc_chapter(i) <= app.chapter)
            app.toc_sel = i;
    app.overlay = OV_TOC;
    app.pill = PILL_HIDDEN;
    app.dirty = 1;
}

/* ------------------------------------------------------------------ */
/* drawing                                                              */
/* ------------------------------------------------------------------ */

/**
 * @brief Compose a page of the open chapter into one of the two page textures.
 * @param top First line.
 * @param sel Choice to highlight, or -1.
 * @param tex 0 or 1.
 */
static void page_compose(int top, int sel, int tex) {
    const Theme *t = &themes[theme_index()];
    uint8_t marks[CYOA_MAX_CHOICES] = { 0 }; /* the reader's marks, and MARK_LOCKED on choices it can't take */
    int cyoa = app.book && book_fmt(app.book) == FMT_CYOA && app.adv.ref_from < 0;
    for (int k = 0; cyoa && k < CYOA_MAX_CHOICES; k++)
        marks[k] = (uint8_t)((app.adv.marks ? app.adv.marks[app.chapter * CYOA_MAX_CHOICES + k] : MARK_NONE) |
                             (choice_open(k) ? 0 : MARK_LOCKED));
    rend_draw(app.fonts, &app.doc, &app.layout, top, t, sel, cyoa ? marks : NULL, &app.geom, app.pixels);
    SDL_UpdateTexture(app.page_tex[tex], NULL, app.pixels, SCREEN_W * 4);
}

/** @brief Compose the event screen at its animation's time into the pixel buffer. */
static void event_compose(Uint32 now) {
    char score[32], endings[96];
    int found, total, sum, elapsed = (int)(now - event.at);
    good_endings(&found, &total, &sum);
    int on = elapsed * 256 / DOT_MS, full = event.dots * 256;
    if (on > full) on = full;
    int shown = on * 10 / 256 + (elapsed >= event.dots * DOT_MS + BONUS_MS / 2 ? event.points : 0);
    snprintf(score, sizeof(score), T(S_SCORE), shown);
    snprintf(endings, sizeof(endings), T(S_ENDINGS), found, total, sum);
    const char *title = book_event_str(app.book, event.name, "title");
    static char got[CYOA_ITEMS_MAX + 256];
    char names[CYOA_ITEMS_MAX];
    int kind = book_event_item_kind(app.book, event.name);
    if (kind && book_node_item_list(app.book, event.from, names, sizeof(names)) && (!title || book_event_item_kind(NULL, event.name))) {
        /* "give" / "take": the page's items, after the title of the book's "give" / "take" node if it has one
           (an item's own screen keeps its own title) */
        if (title) snprintf(got, sizeof(got), "%s %s", title, names);
        else snprintf(got, sizeof(got), T(kind > 0 ? S_GOT : S_LOST), names);
        title = got;
    }
    if (!title) title = event.outcome == EVENT_DEATH ? T(S_DIED) : event.outcome == EVENT_VICTORY ? T(S_WON) : event.name;
    RendEvent e = { event.art, event.art_w, event.art_h, event.art_inv, title, book_event_str(app.book, event.name, "text"),
                    event.outcome, event.dots, on, score, found, total, endings, event.jumps };
    rend_event(app.fonts, &themes[theme_index()], &app.geom, &e, app.pixels);
}

/** @brief Compose the text page (or the event screen) and upload it into the texture not used by the last frame. */
static void page_upload(void) {
#ifdef NEKOREADER_TEST
    Uint64 t0 = SDL_GetPerformanceCounter();
#endif
    app.page_cur ^= 1;
    if (event.active) {
        event_compose(SDL_GetTicks());
        SDL_UpdateTexture(app.page_tex[app.page_cur], NULL, app.pixels, SCREEN_W * 4);
    } else page_compose(app.top, choices_visible() ? app.choice : -1, app.page_cur);
    app.page_dirty = 0;
#ifdef NEKOREADER_TEST
    SDL_Log("page: %.1f ms", (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency());
#endif
}

/** @brief Draw the comic page at its pan position, on black. */
static void draw_comic(void) {
    ui_clear();
    if (!app.ctiles) {
        ui_draw_message(T(S_BAD_PAGE));
        return;
    }
    const ComicPage *p = &app.cp;
    int ox = p->dw <= SCREEN_W ? (SCREEN_W - p->dw) / 2 : -(int)(app.panx + 0.5f);
    int oy = p->dh <= SCREEN_H ? (SCREEN_H - p->dh) / 2 : -(int)(app.pany + 0.5f);
    for (int i = 0; i < app.ctiles; i++) {
        int y0 = i * COMIC_TILE_H, y1 = y0 + COMIC_TILE_H < p->bh ? y0 + COMIC_TILE_H : p->bh;
        int sy0 = oy + (int)((int64_t)y0 * p->dh / p->bh), sy1 = oy + (int)((int64_t)y1 * p->dh / p->bh);
        if (sy1 <= 0 || sy0 >= SCREEN_H) continue; /* off screen */
        SDL_RenderCopy(renderer, app.ctex[i], NULL, &(SDL_Rect){ ox, sy0, p->dw, sy1 - sy0 });
    }
}

/** @brief The page pill's text: book page / total, or the chapter's own pages until counted. */
static void pill_text(char *out, size_t size) {
    if (app.comic) {
        snprintf(out, size, "%d / %d", app.cpage + 1, app.cpages);
    } else if (is_cyoa()) {
        const char *title = book_special_title(app.book, app.chapter);
        if (title) snprintf(out, size, "%s", title);
        else snprintf(out, size, "§ %s", book_node_name(app.book, app.chapter));
    } else if (counted()) {
        snprintf(out, size, "%d / %d", book_page(), app.counter->total);
    } else {
        snprintf(out, size, T(S_CH_PAGE), app.chapter + 1, layout_page_of(&app.layout, app.top) + 1,
                 app.layout.page_count);
    }
}

/** @brief How far below its place the pill is now (NekoBit's ease-out-back up, ease-in down). */
static int pill_offset(Uint32 now) {
    int travel = ui_page_pill_travel();
    float t;
    switch (app.pill) {
    case PILL_PEEK: {
        t = (float)(now - app.pill_at) / PILL_PEEK_MS;
        if (t > 1) t = 1;
        const float c1 = 1.70158f, c3 = c1 + 1;
        float u = t - 1, p = 1 + c3 * u * u * u + c1 * u * u;
        return (int)((1 - p) * travel);
    }
    case PILL_SINK:
        t = (float)(now - app.pill_at) / PILL_SINK_MS;
        if (t > 1) t = 1;
        return app.pill_from + (int)(t * t * (travel - app.pill_from));
    default: return 0;
    }
}

/** @brief The format of the open book for the pause menu's badge ("EPUB", "CBZ"). */
static const char *format_badge(void) {
    static char ext[12];
    const char *dot = strrchr(app.book_path, '.');
    size_t i = 0;
    for (const char *s = dot ? dot + 1 : ""; *s && i + 1 < sizeof(ext); s++) ext[i++] = (char)toupper((unsigned char)*s);
    ext[i] = '\0';
    return ext;
}

/** @brief The title shown in the pause menu. */
static const char *open_title(void) {
    if (app.book) return book_title(app.book);
    const char *slash = strrchr(app.book_path, '/');
    static char name[512];
    snprintf(name, sizeof(name), "%s", slash ? slash + 1 : app.book_path);
    char *dot = strrchr(name, '.');
    if (dot && dot != name) *dot = '\0';
    return name;
}

/** @brief Draw the options list (over the page, or on black from the main menu). */
static void draw_options(int opaque) {
    static char vals[O_COUNT][64];
    static const StrId sizes[3] = { S_SMALL, S_MEDIUM, S_LARGE }, gaps[3] = { S_COMPACT, S_NORMAL, S_RELAXED };
    static const StrId fits[FIT_COUNT] = { S_FIT_SCREEN, S_FIT_WIDTH, S_FIT_ZOOM };
    static const StrId labels[O_COUNT] = { S_SIZE, S_SPACING, S_THEME, S_FONT, S_SHOULDER, S_PAPER, S_SOUND, S_FIT,
                                           S_DIRECTION, S_SCROLL, S_BRIGHTNESS };
    static const StrId paper_levels[3] = { S_SOFT, S_MID, S_NORMAL };
    MenuView v = { .title = T(S_OPTIONS), .count = app.opt_count, .selected = app.opt_sel, .opaque = opaque,
                   .hints = { "B", T(S_BACK), NULL } };
    for (int i = 0; i < app.opt_count; i++) {
        int row = app.opt_rows[i];
        v.labels[i] = T(labels[row]);
        switch (row) {
        case O_SIZE: snprintf(vals[i], 64, "‹ %s ›", T(sizes[cfg.size])); break;
        case O_SPACING: snprintf(vals[i], 64, "‹ %s ›", T(gaps[cfg.spacing])); break;
        case O_THEME: snprintf(vals[i], 64, "‹ %s ›", themes[theme_index()].name); break;
        case O_FONT: snprintf(vals[i], 64, "‹ %s ›", families[font_index()].name); break;
        case O_SHOULDER: snprintf(vals[i], 64, "‹ %s ›", T(cfg.shoulder ? S_CHAPTER_JUMP : S_HALF_PAGE)); break;
        case O_SOUND: snprintf(vals[i], 64, "‹ %s ›", T(cfg.sound ? S_ON : S_OFF)); break;
        case O_PAPER: snprintf(vals[i], 64, "‹ %s ›", T(paper_levels[paper_level(themes[theme_index()].name)])); break;
        case O_FIT: snprintf(vals[i], 64, "‹ %s ›", T(fits[cfg.fit])); break;
        case O_SCROLL: snprintf(vals[i], 64, "‹ %s ›", T(cfg.scroll == 0 ? S_SLOW : cfg.scroll == 1 ? S_NORMAL : S_FAST)); break;
        case O_DIRECTION: snprintf(vals[i], 64, "‹ %s ›", T(cfg.rtl ? S_RTL : S_LTR)); break;
        case O_BRIGHTNESS: snprintf(vals[i], 64, "‹ %d ›", bright.get()); break;
        default: vals[i][0] = '\0'; break;
        }
        v.values[i] = vals[i];
    }
    ui_draw_menu(&v);
}

/** @brief The overlays over a page (text or comic). */
static void draw_overlay(void) {
    switch (app.overlay) {
    case OV_PAUSE: {
        static const StrId labels[P_COUNT] = { S_CONTINUE, S_CONTENTS, S_GOTO, S_RESTART_ADV, S_OPTIONS, S_BACK_LIBRARY };
        PauseView v = { .title = open_title(), .badge = format_badge(), .count = app.pause_count,
                        .selected = app.pause_sel, .hints = { "B", T(S_BACK), "A", T(S_OK), NULL } };
        for (int i = 0; i < app.pause_count; i++) v.items[i] = T(labels[app.pause_rows[i]]);
        ui_draw_pause(&v);
        break;
    }
    case OV_OPTIONS: draw_options(0); break;
    case OV_CONFIRM: {
        const char *hints[] = { "B", T(S_BACK), "A", T(S_OK), NULL };
        ui_draw_confirm(T(S_RESTART_ADV), T(S_RESTART_WARN), hints);
        break;
    }
    case OV_GOTO: {
        char value[64];
        int total = total_pages();
        if (total) snprintf(value, sizeof(value), "‹  %d / %d  ›", app.goto_page, total);
        else snprintf(value, sizeof(value), "%s", T(S_COUNTING));
        const char *hints[] = { "B", T(S_BACK), "A", T(S_JUMP), NULL };
        ui_draw_goto(T(S_GOTO), value, hints);
        break;
    }
    case OV_TOC: {
        static MenuView v;
        static char pages[MENU_MAX][16], labels[MENU_MAX][96];
        const TocItem *toc;
        int n = toc_rows(&toc), real;
        book_toc(app.book, &real);
        memset(&v, 0, sizeof(v));
        v.title = T(S_CONTENTS);
        int first = app.toc_sel - MENU_MAX / 2; /* a window of rows around the selection */
        if (first > n - MENU_MAX) first = n - MENU_MAX;
        if (first < 0) first = 0;
        for (int i = first; i < n && v.count < MENU_MAX; i++) {
            int k = v.count++, ch = toc_chapter(i);
            if (is_cyoa()) {
                v.labels[k] = ch == ROW_BACK ? T(S_BACK_ADV) : book_special_title(app.book, ch);
            } else if (real) {
                v.labels[k] = toc[i].title;
                v.indent[k] = (uint8_t)(toc[i].depth > 3 ? 3 : toc[i].depth);
            } else {
                snprintf(labels[k], sizeof(labels[k]), T(S_CHAPTER_N), i + 1);
                v.labels[k] = labels[k];
            }
            if (counted()) {
                snprintf(pages[k], sizeof(pages[k]), "%d", pages_before(ch) + 1);
                v.values[k] = pages[k];
            }
        }
        v.selected = app.toc_sel - first;
        v.hints[0] = "B"; v.hints[1] = T(S_BACK); v.hints[2] = "A"; v.hints[3] = T(S_OPEN);
        static UiProgress prog; /* a gamebook: this run's path, and the endings found */
        static char endings[64];
        static uint8_t jumps[CYOA_PATH_MAX];
        if (is_cyoa()) {
            int found, total, sum;
            good_endings(&found, &total, &sum);
            snprintf(endings, sizeof(endings), T(S_PROGRESS), found, total, sum);
            strcat(endings, UI_TROPHY);
            for (int i = 0; i < app.adv.path_n; i++) { /* each decision with the mark its choice has now */
                int m = app.adv.marks ? app.adv.marks[app.adv.path[i]] : MARK_NONE;
                jumps[i] = (uint8_t)(m < MARK_COUNT ? m : MARK_NONE);
            }
            static char carrying[CYOA_ITEMS_MAX * 2 + 32]; /* "Carrying: lantern, key" */
            char names[CYOA_ITEMS_MAX * 2];
            size_t k = 0;
            for (const char *p = app.adv.items; *p && k + 3 < sizeof(names); p++) {
                names[k++] = *p;
                if (*p == ',') names[k++] = ' ';
            }
            names[k] = '\0';
            snprintf(carrying, sizeof(carrying), T(S_CARRYING), names);
            prog = (UiProgress){ jumps, app.adv.path_n, found, total, endings, k ? carrying : NULL };
            v.progress = &prog;
        }
        ui_draw_menu(&v);
        break;
    }
    case OV_NONE:
        if (app.pill != PILL_HIDDEN) {
            char text[64];
            pill_text(text, sizeof(text));
            const Theme *t = &themes[theme_index()];
            uint32_t bg = app.comic ? 0x000000 : t->bg, fg = app.comic ? 0xFFFFFF : t->fg;
            ui_draw_page_pill(text, pill_offset(SDL_GetTicks()), bg, fg);
        }
        break;
    }
}

/** @brief Draw the whole screen. */
static void draw(void) {
    switch (app.screen) {
    case SCR_MESSAGE: ui_draw_message(app.message); break;
    case SCR_MAIN: {
        const char *items[MM_COUNT] = { T(S_LIB_ALL), T(S_LIB_EBOOKS), T(S_LIB_COMICS), T(S_LIB_EVENTURE),
                                        T(S_OPTIONS), T(S_QUIT) };
        ListView v = { items, NULL, MM_COUNT, app.main_sel, { NULL }, { "A", T(S_OPEN), NULL }, NULL };
        ui_draw_main(&v);
        break;
    }
    case SCR_OPTIONS: draw_options(1); break;
    case SCR_LIBRARY: {
        if (!app.entry_count) {
            ui_draw_message(T(S_EMPTY));
            break;
        }
        const char **names = malloc((size_t)app.entry_count * sizeof(char *));
        if (!names) break;
        for (int i = 0; i < app.entry_count; i++) names[i] = app.entries[i].name;
        static const StrId sections[4] = { S_LIB_ALL, S_LIB_EBOOKS, S_LIB_COMICS, S_LIB_EVENTURE };
        const char *slash = strrchr(app.dir, '/');
        ListView v = { names, (const char *const *)app.values, app.entry_count, app.selected,
                       { NULL }, { "B", T(S_BACK), "A", T(S_OPEN), NULL },
                       app.depth && slash ? slash + 1 : T(sections[app.filter]) }; /* the section, or the folder */
        ui_draw_list(&v);
        free(names);
        break;
    }
    case SCR_READER:
        if (reveal.active) { /* the old page glides up, the new one follows under it (no cursor yet) */
            Uint32 now = SDL_GetTicks();
            float k = (float)(now - reveal.at) / REVEAL_MS;
            if (k >= 1) {
                reveal.active = 0;
                app.page_dirty = 1; /* now with the cursor */
            } else {
                k = 1 - (1 - k) * (1 - k) * (1 - k); /* ease out */
                int sft = (int)(k * reveal.dy + 0.5f), my = app.geom.margin_y;
                uint32_t bg = themes[theme_index()].bg;
                SDL_SetRenderDrawColor(renderer, bg >> 16 & 0xFF, bg >> 8 & 0xFF, bg & 0xFF, 255);
                SDL_RenderClear(renderer);
                SDL_RenderSetClipRect(renderer, &(SDL_Rect){ 0, my, SCREEN_W, SCREEN_H - 2 * my });
                SDL_RenderCopy(renderer, app.page_tex[0], NULL, &(SDL_Rect){ 0, -sft, SCREEN_W, SCREEN_H });
                SDL_RenderCopy(renderer, app.page_tex[1], &(SDL_Rect){ 0, my, SCREEN_W, SCREEN_H - my },
                               &(SDL_Rect){ 0, reveal.dy - sft + my, SCREEN_W, SCREEN_H - my });
                SDL_RenderSetClipRect(renderer, NULL);
                draw_overlay();
                break;
            }
        }
        if (app.page_dirty) page_upload();
        SDL_RenderCopy(renderer, app.page_tex[app.page_cur], NULL, NULL);
        draw_overlay();
        break;
    case SCR_COMIC:
        draw_comic();
        draw_overlay();
        break;
    }
}

/* ------------------------------------------------------------------ */
/* buttons                                                              */
/* ------------------------------------------------------------------ */

/** @brief Back to the main menu (library left). */
static void to_main(void) {
    app.screen = SCR_MAIN;
    app.overlay = OV_NONE;
    app.dirty = 1;
}

/**
 * @brief Into a library list, on the last book read. Another filter starts at
 *        the top folder; the same one stays where it was.
 */
static void to_library(LibFilter filter) {
    if (filter != app.filter) {
        app.filter = filter;
        snprintf(app.dir, sizeof(app.dir), "%s", books_dir);
        app.depth = 0;
        app.selected = 0;
    }
    app.screen = SCR_LIBRARY;
    app.overlay = OV_NONE;
    library_load();
    library_select(cfg.last);
}

/** @brief A press in the main menu (B only moves to Quit: quitting always takes A). */
static void main_button(Button b) {
    switch (b) {
    case BTN_UP: app.main_sel = (app.main_sel + MM_COUNT - 1) % MM_COUNT; break;
    case BTN_DOWN: app.main_sel = (app.main_sel + 1) % MM_COUNT; break;
    case BTN_B: app.main_sel = MM_QUIT; break;
    case BTN_A:
        if (app.main_sel <= MM_EVENTURE) to_library((LibFilter)(app.main_sel - MM_ALL));
        else if (app.main_sel == MM_OPTIONS) options_open(0);
        else app.running = 0;
        break;
    default: break;
    }
    app.dirty = 1;
}

/** @brief A press in the library. */
static void library_button(Button b) {
    int n = app.entry_count;
    switch (b) {
    case BTN_UP: if (n) app.selected = (app.selected + n - 1) % n; break;
    case BTN_DOWN: if (n) app.selected = (app.selected + 1) % n; break;
    case BTN_LEFT: case BTN_L1: if (n) app.selected = clampi(app.selected - 6, n); break;
    case BTN_RIGHT: case BTN_R1: if (n) app.selected = clampi(app.selected + 6, n); break;
    case BTN_A:
        if (!n) break;
        if (app.entries[app.selected].is_dir) {
            if (app.depth < 16) {
                snprintf(app.stack[app.depth].dir, sizeof(app.stack[0].dir), "%s", app.dir);
                app.stack[app.depth++].selected = app.selected;
                snprintf(app.dir, sizeof(app.dir), "%s", app.entries[app.selected].path);
                app.selected = 0;
                library_load();
            }
        } else {
            char path[1024];
            snprintf(path, sizeof(path), "%s", app.entries[app.selected].path);
            open_book(path);
        }
        break;
    case BTN_B:
        if (app.depth) {
            app.depth--;
            snprintf(app.dir, sizeof(app.dir), "%s", app.stack[app.depth].dir);
            app.selected = app.stack[app.depth].selected;
            library_load();
        } else to_main();
        break;
    default: break;
    }
    app.dirty = 1;
}

/** @brief SELECT held: the page pill slides up; released, it slides away. */
static void pill_hold(int down) {
    Uint32 now = SDL_GetTicks();
    if (down) {
        if (app.overlay != OV_NONE || event.active) return; /* no page pill over the event screen */
        app.pill = PILL_PEEK;
    } else {
        if (app.pill == PILL_HIDDEN || app.pill == PILL_SINK) return;
        app.pill_from = pill_offset(now);
        if (app.pill_from < 0) app.pill_from = 0;
        app.pill = PILL_SINK;
    }
    app.pill_at = now;
    app.dirty = 1;
}

#define EVENT_FADE_STEPS 12 /**< Frames of each half of the fade after an event (as the exit fade). */

/**
 * @brief A on the event screen: fade it to black, go on (after an ending, the
 *        story's start, not the introduction), then fade the new page in.
 */
static void event_continue_faded(void) {
    for (int i = 1; i <= EVENT_FADE_STEPS; i++) {
        draw();
        ui_dim(255 * i / EVENT_FADE_STEPS);
        SDL_RenderPresent(renderer);
    }
    event_continue();
    for (int i = EVENT_FADE_STEPS - 1; i >= 0; i--) {
        draw();
        ui_dim(255 * i / EVENT_FADE_STEPS);
        SDL_RenderPresent(renderer);
    }
}

/** @brief A press while reading a text book (no overlay). */
static void reader_button(Button b) {
    if (event.active) { /* the event screen: only A, which goes on (no menus over it) */
        if (b == BTN_A) event_continue_faded();
        app.dirty = 1;
        return;
    }
    if (reveal.active) { /* a press ends the glide where it was going */
        reveal.active = 0;
        app.page_dirty = 1;
    }
    int choices = choices_visible(), was = app.choice;
    switch (b) {
    case BTN_A:
        if (choices) follow_choice();
        else if (!pass_on()) {
            next_page();
            reveal_choices();
        }
        break;
    case BTN_RIGHT:
        if (pass_on()) break;
        next_page();
        reveal_choices();
        break;
    case BTN_X: case BTN_Y: /* gamebooks: mark the selected choice (X: cross, skull; Y: torch, sword; again: none) */
        if (choices && app.adv.ref_from < 0 && app.adv.marks) {
            uint8_t *m = &app.adv.marks[app.chapter * CYOA_MAX_CHOICES + app.choice];
            if (b == BTN_X) *m = *m == MARK_CROSS ? MARK_SKULL : *m == MARK_SKULL ? MARK_NONE : MARK_CROSS;
            else *m = *m == MARK_TORCH ? MARK_SWORD : *m == MARK_SWORD ? MARK_NONE : MARK_TORCH;
            SND_playSFX(SFX_MOVE);
            app.page_dirty = 1;
        }
        break;
    case BTN_LEFT: prev_page(); break;
    case BTN_B: /* a gamebook only goes forward: B opens its special pages (or leaves one) */
        if (!is_cyoa()) prev_page();
        else if (app.adv.ref_from >= 0) story_return();
        else toc_open();
        break;
    case BTN_UP: /* locked choices are skipped */
        if (choices && choice_step(-1, choices) >= 0) { app.choice = choice_step(-1, choices); choice_reveal(); }
        else scroll_lines(-1);
        break;
    case BTN_DOWN:
        if (choices && choice_step(1, choices) >= 0) { app.choice = choice_step(1, choices); choice_reveal(); }
        else if (!choices && !pass_on()) {
            scroll_lines(1);
            reveal_choices();
        }
        break;
    case BTN_L1:
        if (cfg.shoulder && !is_cyoa()) step_chapter(-1, 0);
        else scroll_half(-1);
        break;
    case BTN_R1:
        if (cfg.shoulder && !is_cyoa()) step_chapter(1, 0);
        else if (!pass_on()) {
            scroll_half(1);
            reveal_choices();
        }
        break;
    case BTN_START: toc_open(); break;
    case BTN_MENU: pause_open(); break;
    default: break;
    }
    if (is_cyoa() && app.choice != was && (b == BTN_UP || b == BTN_DOWN)) SND_playSFX(SFX_MOVE); /* another choice */
    app.dirty = 1;
}

/**
 * @brief A press while reading a comic (no overlay). LEFT / RIGHT pan a zoomed
 *        page while there's room that way, else turn the page (swapped for
 *        right-to-left reading); UP / DOWN pan in tick() while held.
 */
static void comic_button(Button b) {
    switch (b) {
    case BTN_A: comic_step(1); break;
    case BTN_B: comic_step(-1); break;
    case BTN_LEFT:
    case BTN_RIGHT: {
        int dir = b == BTN_RIGHT ? 1 : -1;
        if ((dir > 0 && app.panx < pan_max_x()) || (dir < 0 && app.panx > 0)) {
            app.hpan = dir;
            app.pan_last = SDL_GetTicks();
        } else comic_step(cfg.rtl ? -dir : dir);
        break;
    }
    case BTN_UP: case BTN_DOWN: app.pan_last = SDL_GetTicks(); break;
    case BTN_L1: case BTN_R1:
        app.cfit = (app.cfit + (b == BTN_R1 ? 1 : FIT_COUNT - 1)) % FIT_COUNT; /* this reading only */
        comic_show(app.cpage, 0);
        break;
    case BTN_START: goto_open(OV_NONE); break;
    case BTN_MENU: pause_open(); break;
    default: break;
    }
    app.dirty = 1;
}

/** @brief A press in the pause menu. */
static void pause_button(Button b) {
    switch (b) {
    case BTN_UP: app.pause_sel = (app.pause_sel + app.pause_count - 1) % app.pause_count; break;
    case BTN_DOWN: app.pause_sel = (app.pause_sel + 1) % app.pause_count; break;
    case BTN_B: case BTN_MENU: app.overlay = OV_NONE; break;
    case BTN_A:
        switch (app.pause_rows[app.pause_sel]) {
        case P_CONTINUE: app.overlay = OV_NONE; break;
        case P_CONTENTS: toc_open(); break;
        case P_GOTO: goto_open(OV_PAUSE); break;
        case P_RESTART: app.overlay = OV_CONFIRM; break; /* asks first: the run is lost */
        case P_OPTIONS: options_open(1); break;
        case P_LIBRARY: close_book(); to_library(app.filter); break;
        default: break;
        }
        break;
    default: break;
    }
    app.dirty = 1;
}

/** @brief A press in the options (B goes back to the pause menu or the main menu). */
static void options_button(Button b) {
    int row = app.opt_rows[app.opt_sel];
    switch (b) {
    case BTN_UP: app.opt_sel = (app.opt_sel + app.opt_count - 1) % app.opt_count; break;
    case BTN_DOWN: app.opt_sel = (app.opt_sel + 1) % app.opt_count; break;
    case BTN_LEFT: option_change(row, -1); break;
    case BTN_RIGHT: case BTN_A: option_change(row, 1); break;
    case BTN_B: case BTN_MENU:
        if (app.screen == SCR_OPTIONS) to_main();
        else app.overlay = OV_PAUSE;
        break;
    default: break;
    }
    app.dirty = 1;
}

/** @brief A press in the page selector. */
static void goto_button(Button b) {
    int total = total_pages(), step = 0;
    switch (b) {
    case BTN_LEFT: step = -1; break;
    case BTN_RIGHT: step = 1; break;
    case BTN_L1: case BTN_DOWN: step = -10; break;
    case BTN_R1: case BTN_UP: step = 10; break;
    case BTN_B: case BTN_START: case BTN_MENU: app.overlay = app.goto_from; break;
    case BTN_A:
        if (!total) break;
        app.overlay = OV_NONE;
        if (app.comic) comic_show(app.goto_page - 1, 0);
        else goto_page(app.goto_page);
        break;
    default: break;
    }
    if (step && total) { /* wraps around at the ends */
        app.goto_page += step;
        if (app.goto_page < 1) app.goto_page = step == -1 ? total : 1;
        if (app.goto_page > total) app.goto_page = step == 1 ? 1 : total;
    }
    app.dirty = 1;
}

/** @brief A press in the contents. */
static void toc_button(Button b) {
    const TocItem *toc;
    int n = toc_rows(&toc);
    switch (b) {
    case BTN_UP: app.toc_sel = (app.toc_sel + n - 1) % n; break;
    case BTN_DOWN: app.toc_sel = (app.toc_sel + 1) % n; break;
    case BTN_LEFT: case BTN_L1: app.toc_sel = clampi(app.toc_sel - 8, n); break;
    case BTN_RIGHT: case BTN_R1: app.toc_sel = clampi(app.toc_sel + 8, n); break;
    case BTN_B: case BTN_START: case BTN_MENU: app.overlay = OV_NONE; break;
    case BTN_A: {
        int ch = toc_chapter(app.toc_sel);
        app.overlay = OV_NONE;
        if (is_cyoa() && ch == ROW_BACK) {
            if (app.adv.ref_from >= 0) story_return();
        } else if (is_cyoa()) open_reference(ch);
        else if (open_chapter(ch, 0) && app.empty) step_chapter(1, 0);
        break;
    }
    default: break;
    }
    app.dirty = 1;
}

/** @brief Dispatch a press to the current screen. */
static void on_button(Button b) {
    switch (app.screen) {
    case SCR_MESSAGE:
        if (b == BTN_A || b == BTN_B) to_library(app.filter);
        return;
    case SCR_MAIN: main_button(b); return;
    case SCR_OPTIONS: options_button(b); return;
    case SCR_LIBRARY: library_button(b); return;
    default: break;
    }
    switch (app.overlay) {
    case OV_PAUSE: pause_button(b); break;
    case OV_OPTIONS: options_button(b); break;
    case OV_GOTO: goto_button(b); break;
    case OV_TOC: toc_button(b); break;
    case OV_CONFIRM: /* Restart Adventure: A confirms, B goes back to the pause menu */
        if (b == BTN_A) {
            adventure_restart();
            app.overlay = OV_NONE;
        } else if (b == BTN_B || b == BTN_MENU) app.overlay = OV_PAUSE;
        app.dirty = 1;
        break;
    case OV_NONE:
        if (app.screen == SCR_COMIC) comic_button(b);
        else reader_button(b);
        break;
    }
}

/** @brief The comic page is shown with nothing over it (D-pad pans instead of repeating). */
static int comic_bare(void) { return app.screen == SCR_COMIC && app.overlay == OV_NONE; }

/** @brief Press / release with D-pad auto-repeat; SELECT is held for the page pill. */
static void button_event(Button b, int down) {
    if (b == BTN_COUNT) return;
    if (b <= BTN_RIGHT) {
        rep[b].held = down;
        rep[b].next = SDL_GetTicks() + REPEAT_DELAY_MS;
        if (!down && (b == BTN_LEFT || b == BTN_RIGHT)) app.hpan = 0;
    }
    if (b == BTN_SELECT) {
        if (app.screen == SCR_READER || app.screen == SCR_COMIC) pill_hold(down);
        return;
    }
    if (down) on_button(b);
}

/* ------------------------------------------------------------------ */
/* quitting                                                             */
/* ------------------------------------------------------------------ */

static int faded; /**< Already faded out (power off). */

/**
 * @brief Fade the last picture to black, as minarch does (PLAT_fadeVideo): 12
 *        steps, then black into every buffer the display rotates through.
 */
static void fade_out(void) {
    if (faded) return;
    faded = 1;
    for (int i = 1; i <= 12; i++) {
        draw();
        ui_dim(255 * i / 12);
        SDL_RenderPresent(renderer);
    }
    for (int i = 0; i < 3; i++) {
        ui_clear();
        SDL_RenderPresent(renderer);
    }
}

/* ---- NekoBit's view of the gamebooks, for its "find a new ending" missions ---- */

/** A growing text. */
typedef struct {
    char  *buf;
    size_t len, cap;
} NbText;

/** @brief Append a line to a growing text (left out when memory runs out). */
static void nb_text_put(NbText *t, const char *s) {
    size_t n = strlen(s);
    if (t->len + n + 1 > t->cap) {
        size_t cap = (t->len + n + 1) * 2;
        char *b = realloc(t->buf, cap);
        if (!b) return;
        t->buf = b;
        t->cap = cap;
    }
    memcpy(t->buf + t->len, s, n + 1);
    t->len += n;
}

/**
 * @brief A gamebook's line in the last NB_SD_READER_BOOKS, if the book hasn't changed since.
 * @param old   That file's text.
 * @param path  The book's path.
 * @param mtime Its modification time now.
 * @param bytes Its size now.
 * @return The start of its line, or NULL (not there, or the book changed).
 */
static const char *nb_books_cached(const char *old, const char *path, long long mtime, long long bytes) {
    size_t path_len = strlen(path);
    for (const char *line = old; *line;) {
        size_t len = strcspn(line, "\n");
        const char *p = memchr(line, '\t', len);
        if (p) {
            p++;
            const char *end = memchr(p, '\t', len - (size_t)(p - line));
            size_t n = end ? (size_t)(end - p) : len - (size_t)(p - line);
            unsigned long long key;
            int size, endings, found;
            long long m, b;
            if (n == path_len && !memcmp(p, path, n) &&
                sscanf(line, "%llx %d %d %d %lld %lld", &key, &size, &endings, &found, &m, &b) == 6 && m == mtime && b == bytes)
                return line;
        }
        line += len + (line[len] == '\n');
    }
    return NULL;
}

/**
 * @brief One gamebook's line for NB_SD_READER_BOOKS: its key, size and victory endings (from
 *        the last file when the book is unchanged, else from the book itself), and how many
 *        of them its save has reached.
 * @param t    Where the line goes.
 * @param old  The last file's text ("" when none).
 * @param path The book.
 */
static void nb_books_add(NbText *t, const char *old, const char *path) {
    struct stat st;
    if (stat(path, &st)) return;
    unsigned long long key = 0;
    int size = 0, endings = 0, found = 0;
    char title[NB_EVENT_LABEL] = "";
    const char *cached = nb_books_cached(old, path, (long long)st.st_mtime, (long long)st.st_size);
    if (cached) {
        sscanf(cached, "%llx %d %d", &key, &size, &endings);
        const char *p = strchr(cached, '\t');
        p = p ? strchr(p + 1, '\t') : NULL;
        if (p) snprintf(title, sizeof(title), "%.*s", (int)strcspn(p + 1, "\n"), p + 1);
    } else {
        const char *err;
        Book *b = book_open(path, &err);
        if (!b) return;
        int nodes, words;
        key = book_fingerprint(b);
        book_size(b, &nodes, &words);
        size = NB_RD_SIZE(nodes, words);
        endings = victory_endings(b);
        snprintf(title, sizeof(title), "%s", book_title(b));
        book_close(b);
    }
    for (char *c = title; *c; c++)
        if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
    char *text = adv_read(path); /* victories=node:score,... */
    for (char *line = text; line && *line; line += strcspn(line, "\n") + (line[strcspn(line, "\n")] != '\0'))
        if (!strncmp(line, "victories=", 10))
            for (const char *p = line + 10; (p = strpbrk(p, ":\n")) && *p == ':'; p++) found++;
    free(text);
    char line[1600];
    snprintf(line, sizeof(line), "%016llx %d %d %d %lld %lld\t%s\t%s\n", key, size, endings, found,
             (long long)st.st_mtime, (long long)st.st_size, path, title);
    nb_text_put(t, line);
}

/** @brief Every gamebook under a folder (and its subfolders, a few levels down), in name order. */
static void nb_books_walk(NbText *t, const char *old, const char *dir, int depth) {
    struct dirent **list;
    int n = scandir(dir, &list, NULL, alphasort);
    for (int i = 0; i < n; i++) {
        const char *name = list[i]->d_name;
        char path[1100];
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        if (name[0] != '.' && !stat(path, &st)) {
            if (S_ISDIR(st.st_mode)) {
                if (depth < 4) nb_books_walk(t, old, path, depth + 1);
            } else if (book_format(name) == FMT_CYOA)
                nb_books_add(t, old, path);
        }
        free(list[i]);
    }
    if (n >= 0) free(list);
}

/**
 * @brief Tell NekoBit which gamebooks still have endings to find (NB_SD_READER_BOOKS): on
 *        exit, written only when it changed. Books unchanged since the last time aren't opened.
 */
static void nb_books_save(void) {
    FILE *f = fopen(NB_SD_READER_BOOKS, "rb");
    char *old = NULL;
    size_t old_len = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        rewind(f);
        if (n > 0 && n < (1 << 20) && (old = malloc((size_t)n + 1))) old_len = fread(old, 1, (size_t)n, f);
        fclose(f);
    }
    if (old) old[old_len] = '\0';
    NbText t = { 0 };
    nb_books_walk(&t, old ? old : "", books_dir, 0);
    const char *now = t.buf ? t.buf : "";
    if (strcmp(now, old ? old : "")) { /* also when every book went: an empty list */
        mkdir(SDCARD_PATH, 0755); /* there already on the console; test builds use a folder in /tmp */
        mkdir(SDCARD_PATH "/Profile", 0755);
        mkdir(SHARED_USERDATA_PATH, 0755);
        mkdir(NB_SD_DIR, 0755);
        if (NB_writeFile(NB_SD_READER_BOOKS, now, t.len, 1)) SDL_Log("NekoBit: %s not written", NB_SD_READER_BOOKS);
    }
    free(t.buf);
    free(old);
}

/**
 * @brief Save everything that changed (one write each, only if needed).
 * @param resume 1 = leaving with a book open on a power-off or a signal: the
 *               next start goes straight back into it.
 */
static void save_all(int resume) {
    cfg.resume = resume && book_is_open();
    if (book_is_open()) remember();
    cfg_save();
    nb_books_save();
    brightness_quit();
}

/**
 * @brief Power key held: save, show "Powering off" 2 s, fade, flush NekoBit and
 *        shut down, as minarch's PLAT_powerOff().
 */
static void power_off(void) {
    power_pressed_at = 0;
    save_all(1);
    snprintf(app.message, sizeof(app.message), "%s", T(S_POWER_OFF));
    app.screen = SCR_MESSAGE;
    app.overlay = OV_NONE;
    draw();
    SDL_RenderPresent(renderer);
#if defined(RG35XX) && !defined(NEKOREADER_TEST)
    NB_flushToCard();
    if (system("sync") != 0) SDL_Log("sync failed");
    SDL_Delay(2000);
    fade_out();
    FILE *bl = fopen(BACKLIGHT_POWER, "w");
    if (bl) { fputs("4", bl); fclose(bl); }
    if (system("shutdown") != 0) SDL_Log("shutdown failed");
#else
    SDL_Log("power off (test build: no shutdown)");
    fade_out();
#endif
    app.running = 0;
}

/** @brief SIGTERM / SIGINT: leave the loop and save as on a normal exit. */
static void on_signal(int sig) {
    (void)sig;
    got_signal = 1;
}

/* ------------------------------------------------------------------ */
/* main loop                                                            */
/* ------------------------------------------------------------------ */

/**
 * @brief Comic pan: the velocity eases towards the chosen speed while the
 *        D-pad is held and back to zero when it is let go (a short glide), so
 *        starts and stops are soft.
 * @return 1 while it moves.
 */
static int comic_pan(Uint32 now) {
    if (!comic_bare()) {
        app.vx = app.vy = 0;
        return 0;
    }
    float dt = (float)(now - app.pan_last);
    app.pan_last = now;
    if (dt <= 0) return app.vx != 0 || app.vy != 0;
    if (dt > 50) dt = 50; /* after a pause: no jump */
    float speed = pan_speed[cfg.scroll];
    float ty = (rep[BTN_DOWN].held ? speed : 0) - (rep[BTN_UP].held ? speed : 0);
    float tx = app.hpan && rep[app.hpan > 0 ? BTN_RIGHT : BTN_LEFT].held ? app.hpan * speed : 0;
    float kx = dt / (tx ? PAN_EASE_MS : PAN_STOP_MS), ky = dt / (ty ? PAN_EASE_MS : PAN_STOP_MS);
    if (kx > 1) kx = 1;
    if (ky > 1) ky = 1;
    app.vx += (tx - app.vx) * kx;
    app.vy += (ty - app.vy) * ky;
    if (!tx && app.vx > -0.01f && app.vx < 0.01f) app.vx = 0;
    if (!ty && app.vy > -0.01f && app.vy < 0.01f) app.vy = 0;
    float x = app.panx + app.vx * dt, y = app.pany + app.vy * dt;
    if (y < 0) { y = 0; app.vy = 0; }
    if (y > pan_max_y()) { y = pan_max_y(); app.vy = 0; }
    if (x < 0) { x = 0; app.vx = 0; }
    if (x > pan_max_x()) { x = pan_max_x(); app.vx = 0; }
    if (x != app.panx || y != app.pany) {
        app.panx = x;
        app.pany = y;
        app.dirty = 1;
    }
    return app.vx != 0 || app.vy != 0;
}

/** @brief Timers: D-pad repeat, comic panning, the pill, the power key, the counter finishing. */
static void tick(Uint32 now) {
    if (!comic_bare())
        for (int d = 0; d <= BTN_RIGHT; d++)
            if (rep[d].held && (int32_t)(now - rep[d].next) >= 0) {
                rep[d].next = now + REPEAT_RATE_MS;
                on_button((Button)d);
            }
    comic_pan(now);
    if (reveal.active) app.dirty = 1;
    if (event.active && now - event.at < (Uint32)(event.dots * DOT_MS + BONUS_MS) + 100)
        app.page_dirty = app.dirty = 1; /* the pill fills in (and one more frame after the end) */
    if (app.pill == PILL_PEEK) {
        app.dirty = 1;
        if (now - app.pill_at >= PILL_PEEK_MS) app.pill = PILL_SHOWN;
    } else if (app.pill == PILL_SINK) {
        app.dirty = 1;
        if (now - app.pill_at >= PILL_SINK_MS) app.pill = PILL_HIDDEN;
    }
    static int was_counted;
    int c = counted();
    if (c != was_counted) { /* new numbers for the pill and the menus */
        was_counted = c;
        if (app.screen == SCR_READER && (app.pill != PILL_HIDDEN || app.overlay != OV_NONE)) {
            if (app.overlay == OV_GOTO && !app.goto_page) app.goto_page = book_page();
            app.dirty = 1;
        }
    }
    if (power_pressed_at && now - power_pressed_at >= POWER_HOLD_MS) power_off();
    if (got_signal) app.running = 0;
}

/** @brief Open joysticks / controllers as they appear. */
static void open_joystick(int index) {
#ifndef RG35XX
    if (SDL_IsGameController(index)) {
        SDL_GameControllerOpen(index);
        return;
    }
#endif
    SDL_JoystickOpen(index);
}

/** @brief Translate one SDL event. */
static void handle_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_QUIT: app.running = 0; break;
    case SDL_KEYDOWN:
        if (e->key.keysym.scancode == SDL_SCANCODE_POWER) { /* MinUI's CODE_POWER */
            if (!e->key.repeat) power_pressed_at = SDL_GetTicks() | 1;
            break;
        }
        if (!e->key.repeat) button_event(key_button(e->key.keysym.sym), 1);
        break;
    case SDL_KEYUP:
        if (e->key.keysym.scancode == SDL_SCANCODE_POWER) { power_pressed_at = 0; break; }
        button_event(key_button(e->key.keysym.sym), 0);
        break;
#ifndef RG35XX
    case SDL_CONTROLLERBUTTONDOWN: button_event(pad_button(e->cbutton.button), 1); break;
    case SDL_CONTROLLERBUTTONUP: button_event(pad_button(e->cbutton.button), 0); break;
#endif
    case SDL_JOYBUTTONDOWN:
    case SDL_JOYBUTTONUP:
#ifndef RG35XX
        if (SDL_GameControllerFromInstanceID(e->jbutton.which)) break;
#endif
        button_event(joy_button(e->jbutton.button), e->type == SDL_JOYBUTTONDOWN);
        break;
    case SDL_JOYHATMOTION: {
#ifndef RG35XX
        if (SDL_GameControllerFromInstanceID(e->jhat.which)) break;
#endif
        int v = e->jhat.value;
        static int last;
        if ((v ^ last) & SDL_HAT_UP) button_event(BTN_UP, (v & SDL_HAT_UP) != 0);
        if ((v ^ last) & SDL_HAT_DOWN) button_event(BTN_DOWN, (v & SDL_HAT_DOWN) != 0);
        if ((v ^ last) & SDL_HAT_LEFT) button_event(BTN_LEFT, (v & SDL_HAT_LEFT) != 0);
        if ((v ^ last) & SDL_HAT_RIGHT) button_event(BTN_RIGHT, (v & SDL_HAT_RIGHT) != 0);
        last = v;
        break;
    }
    case SDL_JOYDEVICEADDED: open_joystick(e->jdevice.which); break;
    case SDL_WINDOWEVENT: app.dirty = 1; break;
    default: break;
    }
}

#ifdef NEKOREADER_TEST
/**
 * @brief Test-only scripted input: NEKOREADER_SCRIPT holds space-separated
 *        steps: button names (UP DOWN LEFT RIGHT A B X Y L1 R1 SELECT START MENU),
 *        a name with "+" / "-" to only press / release it (holds), "wait=<ms>",
 *        "count" (wait for the page counter), "shot=<file.bmp>", "stat" (log
 *        memory use), "quit" and "term" (SIGTERM).
 * @return 1 while the script has steps left.
 */
static int test_idle; /**< A wait= step is running: no forced redraws (CPU can be measured). */

static int test_step(void) {
    static const char *names[BTN_COUNT] = { "UP", "DOWN", "LEFT", "RIGHT", "A", "B", "X", "Y", "L1", "R1",
                                            "SELECT", "START", "MENU" };
    static char *next;
    static int started;
    static Uint32 wait_until;
    test_idle = (int32_t)(SDL_GetTicks() - wait_until) < 0;
    if (!started) {
        started = 1;
        const char *env = getenv("NEKOREADER_SCRIPT");
        next = env ? strdup(env) : NULL;
    }
    if (!next || test_idle) return next != NULL;
    if (app.pill == PILL_PEEK || app.pill == PILL_SINK) return 1; /* let the slide finish */
    while (*next == ' ') next++;
    if (!*next) return 0;
    if (!strncmp(next, "count", 5) && app.counter && !counted()) return 1;
    char *tok = next;
    next += strcspn(next, " ");
    if (*next) *next++ = '\0';
    SDL_Log("step %u ms: %s", SDL_GetTicks(), tok);
    if (!strncmp(tok, "shot=", 5)) {
        draw();
        SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, SCREEN_W, SCREEN_H, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_RenderReadPixels(renderer, NULL, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch);
        SDL_SaveBMP(s, tok + 5);
        SDL_FreeSurface(s);
        SDL_RenderPresent(renderer);
    } else if (!strncmp(tok, "wait=", 5)) {
        wait_until = SDL_GetTicks() + (Uint32)atoi(tok + 5);
    } else if (!strcmp(tok, "stat")) {
        FILE *f = fopen("/proc/self/status", "r");
        char line[128];
        while (f && fgets(line, sizeof(line), f))
            if (!strncmp(line, "VmRSS", 5) || !strncmp(line, "VmHWM", 5)) SDL_Log("%s", strtok(line, "\n"));
        if (f) fclose(f);
        if (app.counter) SDL_Log("pages: %d (counted %d)", app.counter->total, counted());
    } else if (!strcmp(tok, "quit")) {
        app.running = 0;
        return 0;
    } else if (!strcmp(tok, "term")) { /* as MinUI / the system stopping the app */
        raise(SIGTERM);
        return 0;
    } else if (!strcmp(tok, "count")) {
        /* the counter is done */
    } else {
        size_t len = strlen(tok);
        int mode = len > 1 && tok[len - 1] == '+' ? 1 : len > 1 && tok[len - 1] == '-' ? 2 : 0;
        if (mode) tok[len - 1] = '\0';
        for (int b = 0; b < BTN_COUNT; b++) {
            if (strcmp(tok, names[b])) continue;
            if (mode != 2) button_event((Button)b, 1);
            if (mode != 1) button_event((Button)b, 0);
        }
    }
    return 1;
}
#endif

/**
 * @brief Entry point. Data (fonts/, themes/) is found next to the executable.
 *        Environment: NEKOREADER_BOOKS (library folder), NEKOREADER_DATA (folder
 *        for nekoreader.cfg), both for tests.
 */
int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    Uint32 init = SDL_INIT_VIDEO | SDL_INIT_JOYSTICK;
#ifndef RG35XX
    init |= SDL_INIT_GAMECONTROLLER;
#endif
    if (SDL_Init(init) < 0 || TTF_Init() < 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    srand((unsigned)time(NULL)); /* event pictures are picked at random */

    char *bp = SDL_GetBasePath();
    snprintf(base_dir, sizeof(base_dir), "%s", bp ? bp : "./");
    SDL_free(bp);
    const char *env = getenv("NEKOREADER_DATA");
    snprintf(data_dir, sizeof(data_dir), "%s%s", env ? env : base_dir, env && env[strlen(env) - 1] != '/' ? "/" : "");
    snprintf(cfg_path, sizeof(cfg_path), "%snekoreader.cfg", data_dir);
    env = getenv("NEKOREADER_BOOKS");
#ifdef BOOKS_DIR
    snprintf(books_dir, sizeof(books_dir), "%s", env ? env : BOOKS_DIR);
#else
    snprintf(books_dir, sizeof(books_dir), "%s", env ? env : "books");
#endif
    choose_language();
    cfg_load();
    themes_load();
    fonts_load();
    brightness_init();

#ifdef RG35XX
    /* lightest window config: 565 requested, no depth or stencil */
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 5);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 6);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 5);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengles2");
    Uint32 wflags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_SHOWN;
#else
    Uint32 wflags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN;
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1"); /* comic pages the GPU scales up are filtered */
    SDL_Window *win = SDL_CreateWindow("NekoReader", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, SCREEN_W,
                                       SCREEN_H, wflags);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    renderer = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) renderer = SDL_CreateRenderer(win, -1, 0);
    if (!renderer) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_RenderSetLogicalSize(renderer, SCREEN_W, SCREEN_H);
    SDL_RenderSetIntegerScale(renderer, SDL_TRUE);
    SDL_ShowCursor(SDL_DISABLE);

    char path[1200];
#ifdef SYSTEM_FONT
    snprintf(path, sizeof(path), "%s", SYSTEM_FONT);
#else
    snprintf(path, sizeof(path), "%sassets/BPreplayBold-unhinted.otf", base_dir);
#endif
    if (!ui_init(renderer, path)) return 1;
    if (family_count == 0) {
        SDL_Log("no fonts in %sfonts", base_dir);
        return 1;
    }
    app.pixels = malloc(SCREEN_W * SCREEN_H * 4);
    for (int i = 0; i < 2; i++)
        app.page_tex[i] = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, SCREEN_W,
                                            SCREEN_H);
    if (!app.pixels || !app.page_tex[0] || !app.page_tex[1]) return 1;

    for (int i = 0; i < SDL_NumJoysticks(); i++) open_joystick(i);

    /* the library opens on the last book read (its folder if it was in one) */
    snprintf(app.dir, sizeof(app.dir), "%s", books_dir);
    if (cfg.last[0] && !strncmp(cfg.last, books_dir, strlen(books_dir))) {
        const char *rest = cfg.last + strlen(books_dir);
        while (*rest == '/') rest++;
        for (const char *s = rest; (s = strchr(s, '/')) && app.depth < 16; s++) {
            snprintf(app.stack[app.depth].dir, sizeof(app.stack[0].dir), "%s", app.dir);
            app.stack[app.depth++].selected = 0;
            snprintf(app.dir, sizeof(app.dir), "%s/%.*s", books_dir, (int)(s - rest), rest);
        }
    }
    app.screen = SCR_MAIN;
    app.running = 1;
    app.dirty = 1;
    if (cfg.resume && cfg.last[0] && access(cfg.last, R_OK) == 0) open_book(cfg.last); /* after a power-off */
    cfg.resume = 0;

    while (app.running) {
        int held = rep[0].held || rep[1].held || rep[2].held || rep[3].held;
        int moving = app.pill == PILL_PEEK || app.pill == PILL_SINK || power_pressed_at || app.vx || app.vy ||
                     reveal.active || event_animating(SDL_GetTicks());
        SDL_Event e;
        int got = 0;
        while (SDL_PollEvent(&e)) { handle_event(&e); got = 1; }
        if (!got) SDL_Delay(held || moving ? 8 : IDLE_DELAY_MS);
        tick(SDL_GetTicks());
        if (app.dirty) {
            app.dirty = 0;
            draw();
            SDL_RenderPresent(renderer);
        }
#ifdef NEKOREADER_TEST
        static int scripted = 1;
        if (scripted) scripted = test_step();
#endif
    }

    fade_out();
    save_all(got_signal);
    if (book_is_open()) close_book();
    library_free();
    for (int i = 0; i < family_count; i++)
        for (int s = 0; s < STYLE_COUNT; s++) free(families[i].files[s]);
    free(app.pixels);
    free(cfg_loaded);
    for (int i = 0; i < 2; i++) SDL_DestroyTexture(app.page_tex[i]);
    ui_quit();
    IMG_Quit();
    TTF_Quit();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
