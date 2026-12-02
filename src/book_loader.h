/**
 * @file book_loader.h
 * @brief Books of every format as a list of chapters, each loaded on demand
 *        into a compact styled-text Doc.
 *
 * Formats: .epub (spine items), .txt / .md (split at chapter headings or by
 * size), .fb2 (top-level sections), .html / .htm (split at h1/h2), .cyoa
 * (JSON gamebook: one chapter per node, with choices).
 *
 * Only the chapter being read is ever held in memory. Plain files are scanned
 * once in small chunks when the book is opened, to find the byte range of
 * each chapter; a chapter is then read and converted when it is needed.
 */
#ifndef BOOK_LOADER_H
#define BOOK_LOADER_H

#include <stddef.h>
#include <stdint.h>

/* ---- Doc: one chapter as styled text ---------------------------------------
 * UTF-8 text with control bytes:
 *   DOC_BLOCK + kind  starts a paragraph (every paragraph starts with one)
 *   DOC_STYLE + style switches the face for the following text
 *   '\n'              a forced line break inside a paragraph
 * No other byte below 0x20 ever appears, and the text is NUL-terminated.
 */
#define DOC_STYLE 0x01 /**< 0x01..0x04: STYLE_REGULAR..STYLE_BOLD_ITALIC. */
#define DOC_BLOCK 0x10 /**< 0x10..0x1F: DOC_BLOCK + BlockKind. */

/** Text faces. */
typedef enum { STYLE_REGULAR = 0, STYLE_ITALIC, STYLE_BOLD, STYLE_BOLD_ITALIC, STYLE_COUNT } TextStyle;

/** Paragraph kinds. */
typedef enum {
    BLK_P = 0,    /**< Body paragraph (first-line indent after another paragraph). */
    BLK_H1,       /**< Chapter title: large, bold, centred. */
    BLK_H2,       /**< Section heading: bold, centred. */
    BLK_CENTER,   /**< Centred paragraph. */
    BLK_QUOTE,    /**< Indented on both sides. */
    BLK_LIST,     /**< List item with a bullet. */
    BLK_RULE,     /**< Scene break (drawn as a short centred line). */
    BLK_BLANK,    /**< An empty line. */
    BLK_CHOICE,   /**< Gamebook choice (selectable). */
    BLK_IMAGE,    /**< A picture: the paragraph text is its path as written in the book (not drawn). */
    BLK_FIGURE,   /**< A smaller picture inside the text flow (<img:N flow>): at most half a page tall. */
    BLK_COUNT
} BlockKind;

/** One chapter's text. */
typedef struct {
    char  *text;
    size_t len;
} Doc;

/** @brief Free a Doc's text. */
void doc_free(Doc *d);

/* ---- books ------------------------------------------------------------------ */

/** Supported formats. */
typedef enum { FMT_NONE = 0, FMT_EPUB, FMT_TXT, FMT_HTML, FMT_FB2, FMT_CYOA, FMT_CBZ } BookFormat;

/** A table-of-contents entry. */
typedef struct {
    char *title;
    int   chapter;  /**< Chapter it opens. */
    int   depth;    /**< Nesting level, 0 = top. */
} TocItem;

#define CYOA_MAX_CHOICES 8

typedef struct Book Book;

/**
 * @brief The format of a file from its extension.
 * @return FMT_NONE when it isn't a book. FMT_CBZ files are opened with comic.h, not book_open().
 */
BookFormat book_format(const char *path);

/**
 * @brief Open a book: read its metadata, chapter list and table of contents.
 * @param path File path.
 * @param err  Out: a short reason on failure (static string), may be NULL.
 * @return The book, or NULL.
 */
Book *book_open(const char *path, const char **err);

/** @brief Close a book and free everything it holds. NULL is fine. */
void book_close(Book *b);

/** @brief Title (metadata, else the file name without extension). */
const char *book_title(const Book *b);

/** @brief Format. */
BookFormat book_fmt(const Book *b);

/** @brief Number of chapters (always >= 1 for an open book). */
int book_chapter_count(const Book *b);

/** @brief Table of contents (entries in reading order). */
const TocItem *book_toc(const Book *b, int *count);

/**
 * @brief Load one chapter into a Doc.
 * @return 1 on success (an empty chapter still gets one empty paragraph).
 */
int book_load_chapter(Book *b, int chapter, Doc *out);

/* ---- gamebooks (.cyoa) ------------------------------------------------------ */

/*
 * Format metadata (all optional; a book without them is version 1 with no
 * requirements): "format_version" (a number), "generator" (the tool that wrote
 * it, informative) and "requires", the feature tags the book uses. book_open()
 * refuses a newer version or a tag this build doesn't know, with an error that
 * starts with BOOK_ERR_NEWER and names them ("format 2", "items").
 */
#define CYOA_FORMAT_VERSION 1                            /**< Newest .cyoa format this build reads. */
#define CYOA_FEATURES "special_pages events images vector_art plates items" /**< Tags it supports. */
#define BOOK_ERR_NEWER "Needs a newer NekoReader: "      /**< Prefix of book_open()'s error then. */

#define BOOK_SAMPLE 4 /**< Story pages book_fingerprint() samples. */

/**
 * @brief A gamebook's identity from its structure, never its metadata or file name: the
 *        BOOK_SAMPLE story pages (not special pages, not event nodes) whose names hash
 *        lowest are sampled, and their names, events and where their choices lead are
 *        hashed. Editing the title, author, language or any text, renaming the file, or
 *        adding a page that doesn't land in the sample keeps the same identity.
 * @return The identity, or 0 when b isn't a gamebook.
 */
uint64_t book_fingerprint(const Book *b);

/**
 * @brief A gamebook's size, for NekoBit (NB_RD_SIZE): its story pages (as
 *        book_fingerprint() counts them) and the words of their text.
 * @param b     The book.
 * @param nodes Out: story pages (0 when b isn't a gamebook).
 * @param words Out: words of their text, split at blanks.
 */
void book_size(const Book *b, int *nodes, int *words);

/**
 * @brief The signature of a gamebook save's text: FNV-1a 32 over a salt and the text.
 *        NekoReader writes it as the save's last line ("check=%08x") and ignores a save
 *        whose line doesn't match, so a save edited by hand is never believed; the
 *        eVenture reader core writes and checks the same line.
 * @param text The save's text before its check line.
 * @param len  Its length.
 * @return The value the check line must hold.
 */
uint32_t book_save_check(const char *text, size_t len);

/** @brief Chapter of the start node (0 for other formats). */
int book_start_chapter(const Book *b);

/**
 * @brief Where the adventure itself begins: when the start node is a special page
 *        (the introduction), the node its first choice leads to; else the start node.
 *        A new run (after an ending, or restarting) begins here.
 */
int book_story_start(const Book *b);

/**
 * @brief Where the choices of a node lead.
 * @param targets Out: chapter of each choice, in the order of the BLK_CHOICE
 *                paragraphs of the node's Doc (-1: restart from the start node).
 * @return Number of choices.
 */
int book_choices(const Book *b, int chapter, int targets[CYOA_MAX_CHOICES]);

/**
 * @brief A picture page with nothing to decide: a story node with a picture, no text
 *        and a single way on. Its Doc has no choice (nor the rule over it); the reader
 *        goes on to the next node when the reader moves past its last page.
 * @return 1 for such a node (never the start node nor a special page).
 */
int book_node_passthrough(const Book *b, int chapter);

/*
 * Items: a page whose "event" is the built-in "give" or "take" gives its "item"
 * (a name or a list of names) to the adventure, or takes it away, when the reader
 * leaves it; a choice's "needs" (a name or a list; "!name" = must NOT have it)
 * shows it dimmed, and it can't be taken, until the adventure meets every one.
 * Books without them behave as before. The adventure holds its items as names
 * separated by ',' (CYOA_ITEMS_MAX bytes).
 */
#define CYOA_ITEMS_MAX 256

/**
 * @brief An item event: 1 for "give", -1 for "take", 0 for any other event (or NULL).
 *        An event node of the book with "for": "give" / "take" is one too (b may be NULL:
 *        the name alone).
 */
int book_event_item_kind(const Book *b, const char *event);

/**
 * @brief The event to show for a page's "give" / "take": the book's own screen for one of
 *        its items (an event node with that "for" and an "item" the page names: the first
 *        page item that has one), else the event itself ("give" / "take": a node of that
 *        name, else the built-in screen).
 * @return An event name (valid while the book is open).
 */
const char *book_item_event(const Book *b, int chapter, const char *event);

/**
 * @brief Give or take a page's items ("item"), for its "give" / "take" event.
 * @param give  1: add them; 0: remove them.
 * @param items In/out: names separated by ','; a name already there is not added twice,
 *              one that doesn't fit is dropped, one not there is not removed.
 * @param size  Size of items.
 * @return How many were added or removed (0: the event has nothing to show).
 */
int book_node_apply_items(const Book *b, int chapter, int give, char *items, size_t size);

/**
 * @brief A page's item names ("item"), for its event screen's title ("lantern, rope").
 * @param out  Out: the names separated by ", " ("" for none).
 * @param size Size of out.
 * @return How many names.
 */
int book_node_item_list(const Book *b, int chapter, char *out, size_t size);

/**
 * @brief Can the reader take a choice: its "needs" met by the adventure's items?
 * @param choice Choice index, as book_choices() counts them.
 * @param items  The adventure's items (names separated by ',').
 * @return 1 when it has no "needs" or they are all met (also out of range, other formats).
 */
int book_choice_open(const Book *b, int chapter, int choice, const char *items);

/**
 * @brief Read a picture a chapter refers to (BLK_IMAGE): EPUB entries resolved
 *        against the chapter's file, HTML files against the book's folder.
 * @param src     The path as in the Doc (not NUL-terminated).
 * @param src_len Its length.
 * @param max     Read at most this many bytes (0 = all): enough for the header.
 * @param len     Out: bytes read.
 * @return malloc'd bytes, or NULL (FB2 / unknown pictures are skipped).
 */
char *book_read_image(Book *b, int chapter, const char *src, size_t src_len, size_t max, size_t *len);

/** @brief Label of the extra choice an ending gets ("Start again"); the string must stay valid. */
void book_set_restart_label(const char *label);

/*
 * Special pages: a node with "type": "special" and a "title" (introduction,
 * glossary, map...) the reader can open at any time from the contents without
 * losing their place in the story. "unlocked_by" (a node name or a list) keeps
 * it hidden until the story reaches one of those nodes; "replaces" (a name or a
 * list) hides other special pages once this one is open (map 1 -> map 2).
 */

/** @brief Title of a special page, or NULL for a story node (and other formats). */
const char *book_special_title(const Book *b, int chapter);

/** @brief Is a chapter a special page that the story has to unlock ("unlocked_by")? */
int book_special_locked(const Book *b, int chapter);

/** @brief Does reaching node visited unlock the special page special ("unlocked_by")? */
int book_special_unlocked_by(const Book *b, int special, int visited);

/**
 * @brief Is a special page in the contents now: it needs no unlock or has been
 *        unlocked, and no open page replaces it.
 * @param unlocked One flag per chapter: the pages unlocked in this adventure.
 */
int book_special_listed(const Book *b, int chapter, const uint8_t *unlocked);

/**
 * @brief Load a special page as read out of the story: like book_load_chapter(),
 *        with one choice, the back label, instead of the node's own.
 * @return 0 when the chapter is not a special page.
 */
int book_load_reference(Book *b, int chapter, Doc *out);

/** @brief Label of a special page's only choice out of the story ("Back to the story"); must stay valid. */
void book_set_back_label(const char *label);

/*
 * Events: a story node's "event" names what happens when the reader leaves it
 * (through any of its choices; an ending, through its "Continue"). "death" and
 * "victory" are built in; a node with "type": "event" under that name replaces
 * one, or adds a new event: "title", "text" (a short line), "art", "sound"
 * ([[hz, end_hz, ms], ...]), "outcome" ("death" / "victory": counts as an
 * ending of that kind) and "points" (added to the run's score). Its "art" may be
 * a list of pictures, and so may the built-in ones: each time, one at random.
 */

/** Event outcomes. */
enum { EVENT_NONE = 0, EVENT_DEATH, EVENT_VICTORY };

/** @brief The event a story node triggers ("event"), or NULL. */
const char *book_node_event(const Book *b, int chapter);

/** @brief Chapter of the book's own event node of that name ("type": "event"), or -1 (built in, or none). */
int book_event_chapter(const Book *b, const char *event);

/** @brief An event's outcome: its node's "outcome", else by name ("death", "victory"), else EVENT_NONE. */
int book_event_outcome(const Book *b, const char *event);

/** @brief An event's points: its node's "points", else 100 for a victory and 0 otherwise. */
int book_event_points(const Book *b, const char *event);

/** @brief A string of the event's node ("title", "text"), or NULL (built in, or missing). */
const char *book_event_str(const Book *b, const char *event, const char *key);

/**
 * @brief The event node's own sound; without one, item events (book_event_item_kind())
 *        get book_item_sound()'s chime (items gained, or lost).
 * @param notes Out: up to max notes as {hz, end_hz, ms}.
 * @return Notes read (0: none, the built-in sound for its outcome plays).
 */
int book_event_sound(const Book *b, const char *event, uint16_t notes[][3], int max);

/**
 * @brief The built-in chime of "give" / "take": a rising one for items gained, a falling one for items lost.
 * @param gained 1: items gained; 0: lost.
 * @param notes  Out: up to max notes as {hz, end_hz, ms}.
 * @return Notes written.
 */
int book_item_sound(int gained, uint16_t notes[][3], int max);

/** @brief Label of an ending's choice when it triggers an event ("Continue"); must stay valid. */
void book_set_continue_label(const char *label);

/**
 * @brief A gamebook node's vector picture ("art": {"w", "h", "invert", "cmd"}, see vecart.h;
 *        a list of them is allowed too, and this is the first one).
 * @param w      Out: canvas width (VECART_W when not given).
 * @param h      Out: canvas height (VECART_H when not given).
 * @param invert Out: a tonal picture (dark ink on paper) to show as a positive on dark themes. May be NULL.
 * @return Its command string, or NULL when the node has none.
 */
const char *book_node_art(const Book *b, int chapter, int *w, int *h, int *invert);

/** @brief How many pictures a node has: "art" may be a list (an event shows one at random). */
int book_node_art_count(const Book *b, int chapter);

/**
 * @brief A gamebook node's chapter by name.
 * @param name Node name (need not be NUL-terminated).
 * @param len  Its length.
 * @return The chapter, or -1.
 */
int book_node_index(const Book *b, const char *name, size_t len);

/** @brief Picture pick (0 .. book_node_art_count() - 1) of a node; as book_node_art(). */
const char *book_node_art_pick(const Book *b, int chapter, int pick, int *w, int *h, int *invert);

/** @brief The node's name ("14") for the page pill, or NULL for non-gamebooks. */
const char *book_node_name(const Book *b, int chapter);

/* ---- markup (shared with epub.c) --------------------------------------------- */

/**
 * @brief Convert HTML / XHTML / FB2 markup to a Doc.
 * @param src     Markup bytes (need not be NUL-terminated).
 * @param len     Length.
 * @param latin1  1 = the bytes are Windows-1252 / Latin-1, converted to UTF-8.
 * @param out     Doc to fill.
 * @return 1 on success.
 */
int markup_to_doc(const char *src, size_t len, int latin1, Doc *out);

/**
 * @brief The value of an attribute inside a tag's attribute text.
 * @param attrs Text after the tag name, up to '>'.
 * @param end   End of that text.
 * @param name  Attribute name (namespace prefixes on the attribute are ignored).
 * @param out   Value, entity-decoded.
 * @return 1 when found.
 */
int xml_attr(const char *attrs, const char *end, const char *name, char *out, size_t size);

/**
 * @brief Plain text of a markup fragment: tags dropped, entities decoded,
 *        whitespace collapsed and trimmed.
 */
void xml_text(const char *s, size_t len, char *out, size_t size);

/**
 * @brief Find the next tag at or after p.
 * @param p      Start.
 * @param end    End of the text.
 * @param name   Out: lowercase local name without namespace prefix ("p", "h1"); "/p" for end tags.
 * @param attrs  Out: start of the attribute text.
 * @param tagend Out: the '>' of the tag.
 * @return Start of the tag ('<'), or NULL when there's none.
 */
const char *xml_next_tag(const char *p, const char *end, char name[32], const char **attrs, const char **tagend);

#endif /* BOOK_LOADER_H */
