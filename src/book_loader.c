/**
 * @file book_loader.c
 * @brief Book formats to chapters and Docs (see book_loader.h).
 *
 * Text decoding is forgiving everywhere: bytes that are not valid UTF-8 are
 * read as Windows-1252 (a superset of Latin-1), so old Spanish .txt files show
 * their accents without any setting.
 */
#define _POSIX_C_SOURCE 200809L
#include "book_loader.h"
#include "epub.h"
#include "json.h"
#include "vecart.h"
#include "zip.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SCAN_CHUNK   65536u            /**< Plain files are scanned in pieces this big. */
#define SCAN_LOOK    2048u             /**< ...with this much look-ahead for titles. */
#define SPLIT_SIZE   (160u * 1024)     /**< A chapter without headings is cut near this size. */
#define MAX_RANGE    (8u * 1024 * 1024)/**< Largest chapter range ever read from a plain file. */
#define TITLE_MAX    200

/* ------------------------------------------------------------------ */
/* text decoding                                                        */
/* ------------------------------------------------------------------ */

/** Windows-1252 0x80..0x9F (0 = unused). */
static const unsigned short cp1252[32] = {
    0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178
};

/**
 * @brief Decode one character: UTF-8 when valid, else the byte as Windows-1252.
 * @param p      In/out position.
 * @param end    End of the text.
 * @param latin1 1 = never try UTF-8.
 * @return The code point.
 */
static unsigned next_cp(const unsigned char **p, const unsigned char *end, int latin1) {
    const unsigned char *s = *p;
    unsigned c = *s;
    if (c >= 0x80 && !latin1) {
        int n = c >= 0xF0 && c < 0xF5 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : -1;
        if (n > 0 && s + n < end) {
            unsigned cp = c & (0x3F >> n);
            int ok = 1;
            for (int i = 1; i <= n && ok; i++) {
                if (s + i >= end || (s[i] & 0xC0) != 0x80) ok = 0;
                else cp = cp << 6 | (s[i] & 0x3F);
            }
            if (ok && cp >= (n == 1 ? 0x80u : n == 2 ? 0x800u : 0x10000u) && cp < 0x110000 && (cp < 0xD800 || cp > 0xDFFF)) {
                *p = s + n + 1;
                return cp;
            }
        }
    }
    *p = s + 1;
    if (c >= 0x80 && c < 0xA0) return cp1252[c - 0x80] ? cp1252[c - 0x80] : '?';
    return c;
}

/** @brief Encode a code point as UTF-8. @return Bytes written. */
static int put_utf8(char *o, unsigned cp) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | cp >> 6); o[1] = (char)(0x80 | (cp & 63)); return 2; }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | cp >> 12); o[1] = (char)(0x80 | ((cp >> 6) & 63)); o[2] = (char)(0x80 | (cp & 63));
        return 3;
    }
    o[0] = (char)(0xF0 | cp >> 18); o[1] = (char)(0x80 | ((cp >> 12) & 63));
    o[2] = (char)(0x80 | ((cp >> 6) & 63)); o[3] = (char)(0x80 | (cp & 63));
    return 4;
}

/** Named entities: the common typographic ones (Latin-1 letters are in latin_names). */
static const struct { const char *name; unsigned short cp; } entities[] = {
    { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", 0xA0 },
    { "ndash", 0x2013 }, { "mdash", 0x2014 }, { "hellip", 0x2026 }, { "lsquo", 0x2018 }, { "rsquo", 0x2019 },
    { "sbquo", 0x201A }, { "ldquo", 0x201C }, { "rdquo", 0x201D }, { "bdquo", 0x201E }, { "laquo", 0xAB },
    { "raquo", 0xBB }, { "iexcl", 0xA1 }, { "iquest", 0xBF }, { "copy", 0xA9 }, { "reg", 0xAE },
    { "trade", 0x2122 }, { "deg", 0xB0 }, { "middot", 0xB7 }, { "bull", 0x2022 }, { "shy", 0xAD },
    { "times", 0xD7 }, { "divide", 0xF7 }, { "euro", 0x20AC }, { "pound", 0xA3 }, { "cent", 0xA2 },
    { "yen", 0xA5 }, { "sect", 0xA7 }, { "para", 0xB6 }, { "ordf", 0xAA }, { "ordm", 0xBA },
    { "sup1", 0xB9 }, { "sup2", 0xB2 }, { "sup3", 0xB3 }, { "frac12", 0xBD }, { "frac14", 0xBC },
    { "frac34", 0xBE }, { "thinsp", 0x2009 }, { "ensp", 0x2002 }, { "emsp", 0x2003 }, { "zwnj", 0x200C },
    { "zwj", 0x200D }, { "dagger", 0x2020 }, { "Dagger", 0x2021 }, { "prime", 0x2032 }, { "Prime", 0x2033 },
    { "lsaquo", 0x2039 }, { "rsaquo", 0x203A }, { "oelig", 0x153 }, { "OElig", 0x152 }, { "acute", 0xB4 },
    { "uml", 0xA8 }, { "macr", 0xAF }, { "plusmn", 0xB1 }, { "micro", 0xB5 }, { "not", 0xAC },
};

/** Latin-1 letters 0xC0..0xFF by entity name. */
static const char *const latin_names[64] = {
    "Agrave", "Aacute", "Acirc", "Atilde", "Auml", "Aring", "AElig", "Ccedil", "Egrave", "Eacute", "Ecirc", "Euml",
    "Igrave", "Iacute", "Icirc", "Iuml", "ETH", "Ntilde", "Ograve", "Oacute", "Ocirc", "Otilde", "Ouml", "times",
    "Oslash", "Ugrave", "Uacute", "Ucirc", "Uuml", "Yacute", "THORN", "szlig", "agrave", "aacute", "acirc", "atilde",
    "auml", "aring", "aelig", "ccedil", "egrave", "eacute", "ecirc", "euml", "igrave", "iacute", "icirc", "iuml",
    "eth", "ntilde", "ograve", "oacute", "ocirc", "otilde", "ouml", "divide", "oslash", "ugrave", "uacute", "ucirc",
    "uuml", "yacute", "thorn", "yuml"
};

/**
 * @brief Decode an entity at p ('&').
 * @param cp Out: the code point.
 * @return Bytes consumed, or 0 when it isn't an entity (the '&' is literal).
 */
static int decode_entity(const char *p, const char *end, unsigned *cp) {
    const char *s = p + 1;
    char name[12];
    int n = 0;
    if (s < end && *s == '#') {
        s++;
        int hex = s < end && (*s == 'x' || *s == 'X');
        if (hex) s++;
        unsigned v = 0;
        const char *d = s;
        while (s < end && (isdigit((unsigned char)*s) || (hex && isxdigit((unsigned char)*s))) && s - d < 8) {
            int c = (unsigned char)*s++;
            v = v * (hex ? 16u : 10u) + (unsigned)(isdigit(c) ? c - '0' : (tolower(c) - 'a' + 10));
        }
        if (s == d || s >= end || *s != ';') return 0;
        if (v == 0 || v >= 0x110000) v = '?';
        if (v >= 0x80 && v < 0xA0 && cp1252[v - 0x80]) v = cp1252[v - 0x80]; /* &#150; in old HTML */
        *cp = v;
        return (int)(s + 1 - p);
    }
    while (s < end && n < 10 && isalnum((unsigned char)*s)) name[n++] = *s++;
    if (!n || s >= end || *s != ';') return 0;
    name[n] = '\0';
    for (size_t i = 0; i < sizeof(entities) / sizeof(entities[0]); i++)
        if (!strcmp(entities[i].name, name)) { *cp = entities[i].cp; return (int)(s + 1 - p); }
    for (int i = 0; i < 64; i++)
        if (!strcmp(latin_names[i], name)) { *cp = 0xC0u + (unsigned)i; return (int)(s + 1 - p); }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Doc builder                                                          */
/* ------------------------------------------------------------------ */

/** Builds a Doc: paragraphs, lazy style bytes, collapsed whitespace. */
typedef struct {
    char  *buf;
    size_t len, cap;
    size_t block_at;     /**< Offset of the current paragraph's kind byte. */
    int    has_text;     /**< The current paragraph has visible text. */
    int    space;        /**< A space is pending before the next character. */
    int    style_out;    /**< Style last written into the paragraph. */
    int    style;        /**< Style wanted for the next text. */
    int    ok;
} DocBuilder;

/** @brief Make room for n more bytes. */
static int db_reserve(DocBuilder *d, size_t n) {
    if (d->len + n + 1 <= d->cap) return 1;
    size_t cap = d->cap ? d->cap : 4096;
    while (cap < d->len + n + 1) cap *= 2;
    char *b = realloc(d->buf, cap);
    if (!b) { d->ok = 0; return 0; }
    d->buf = b;
    d->cap = cap;
    return 1;
}

/** @brief Kind of the current paragraph. */
static int db_kind(const DocBuilder *d) { return d->len ? (unsigned char)d->buf[d->block_at] - DOC_BLOCK : -1; }

/**
 * @brief Finish the current paragraph: drop it when it's empty, and centre
 *        short lines made only of symbols ("* * *", "#").
 */
static void db_close(DocBuilder *d) {
    if (!d->len) return;
    int kind = db_kind(d);
    if (!d->has_text && kind != BLK_RULE && kind != BLK_BLANK) { d->len = d->block_at; return; }
    while (d->len > d->block_at + 1 && (d->buf[d->len - 1] == '\n')) d->len--;
    if (kind == BLK_P && d->len - d->block_at <= 16) {
        int symbols = 1;
        for (size_t i = d->block_at + 1; i < d->len && symbols; i++) {
            unsigned char c = (unsigned char)d->buf[i];
            symbols = c < 0x20 || c == ' ' || c == '*' || c == '#' || c == '~' || c == '-' || c == '_' || c >= 0x80;
            if (c >= 0x80) { /* only the middle dot / bullet / dashes / asterism */
                symbols = (c == 0xC2 && i + 1 < d->len && (unsigned char)d->buf[i + 1] == 0xB7) ||
                          (c == 0xE2 && i + 2 < d->len && (unsigned char)d->buf[i + 1] == 0x80);
                i += c == 0xC2 ? 1 : 2;
            }
        }
        if (symbols) d->buf[d->block_at] = DOC_BLOCK + BLK_CENTER;
    }
}

/**
 * @brief Start a paragraph of a kind (an empty current one is just retyped).
 *        Two blank lines in a row are kept as one.
 */
static void db_block(DocBuilder *d, int kind) {
    if (d->len && !d->has_text && db_kind(d) != BLK_RULE && db_kind(d) != BLK_BLANK) {
        d->buf[d->block_at] = (char)(DOC_BLOCK + kind);
        return;
    }
    db_close(d);
    if (kind == BLK_BLANK && d->len && db_kind(d) == BLK_BLANK) return;
    if (!db_reserve(d, 1)) return;
    d->block_at = d->len;
    d->buf[d->len++] = (char)(DOC_BLOCK + kind);
    d->has_text = 0;
    d->space = 0;
    d->style_out = STYLE_REGULAR;
}

/** @brief Add one character (whitespace collapses; invisible characters are dropped). */
static void db_cp(DocBuilder *d, unsigned cp) {
    if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == 0x0B || cp == 0x0C || cp == 0x2028) {
        if (d->has_text) d->space = 1;
        return;
    }
    if (cp < 0x20 || cp == 0x7F || cp == 0xAD || cp == 0x200B || cp == 0xFEFF || cp == 0x200C || cp == 0x200D) return;
    if (!d->len) db_block(d, BLK_P);
    if (!db_reserve(d, 8)) return;
    if (d->space) {
        d->buf[d->len++] = ' ';
        d->space = 0;
    }
    if (d->style != d->style_out) {
        d->buf[d->len++] = (char)(DOC_STYLE + d->style);
        d->style_out = d->style;
    }
    d->len += (size_t)put_utf8(d->buf + d->len, cp);
    d->has_text = 1;
}

/**
 * @brief A picture paragraph holding its path (control bytes dropped), then the
 *        text goes on in a paragraph of the given kind.
 */
static void db_image_kind(DocBuilder *d, const char *src, int kind, int resume_kind) {
    if (!*src) return;
    db_block(d, kind);
    size_t n = strlen(src);
    if (!db_reserve(d, n)) return;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)src[i] >= 0x20) d->buf[d->len++] = src[i];
    d->has_text = 1;
    db_block(d, resume_kind);
}

/** @brief A page-sized picture paragraph (db_image_kind with BLK_IMAGE). */
static void db_image(DocBuilder *d, const char *src, int resume_kind) { db_image_kind(d, src, BLK_IMAGE, resume_kind); }

/** @brief A forced line break (ignored at the start of a paragraph). */
static void db_break(DocBuilder *d) {
    if (!d->has_text || !db_reserve(d, 1)) return;
    if (d->buf[d->len - 1] != '\n') d->buf[d->len++] = '\n';
    d->space = 0;
}

/** @brief Add UTF-8 / Windows-1252 text. */
static void db_text(DocBuilder *d, const char *s, size_t len, int latin1) {
    const unsigned char *p = (const unsigned char *)s, *end = p + len;
    while (p < end) db_cp(d, next_cp(&p, end, latin1));
}

/**
 * @brief Finish the Doc (an empty one still gets one empty paragraph).
 * @return 1 on success.
 */
static int db_finish(DocBuilder *d, Doc *out) {
    db_close(d);
    if (!d->len) {
        db_block(d, BLK_BLANK);
    }
    if (!d->ok || !db_reserve(d, 1)) { free(d->buf); return 0; }
    d->buf[d->len] = '\0';
    char *shrunk = realloc(d->buf, d->len + 1);
    out->text = shrunk ? shrunk : d->buf;
    out->len = d->len;
    return 1;
}

void doc_free(Doc *d) {
    free(d->text);
    d->text = NULL;
    d->len = 0;
}

/* ------------------------------------------------------------------ */
/* markup                                                               */
/* ------------------------------------------------------------------ */

const char *xml_next_tag(const char *p, const char *end, char name[32], const char **attrs, const char **tagend) {
    for (;;) {
        while (p < end && *p != '<') p++;
        if (p + 1 >= end) return NULL;
        if (p + 3 < end && !strncmp(p, "<!--", 4)) { /* comment */
            const char *c = p + 4;
            while (c + 2 < end && strncmp(c, "-->", 3)) c++;
            p = c + 3;
            continue;
        }
        const char *s = p + 1;
        int n = 0;
        if (*s == '/') name[n++] = *s++;
        const char *start = s;
        while (s < end && !isspace((unsigned char)*s) && *s != '>' && *s != '/') s++;
        const char *colon = memchr(start, ':', (size_t)(s - start)); /* drop a namespace prefix */
        if (colon) start = colon + 1;
        for (const char *c = start; c < s && n < 31; c++) name[n++] = (char)tolower((unsigned char)*c);
        name[n] = '\0';
        *attrs = s;
        const char *q = s;
        char quote = 0;
        while (q < end && (quote || *q != '>')) { /* '>' inside quoted attribute values doesn't end the tag */
            if (quote) { if (*q == quote) quote = 0; }
            else if (*q == '"' || *q == '\'') quote = *q;
            q++;
        }
        if (q >= end) return NULL;
        *tagend = q;
        return p;
    }
}

int xml_attr(const char *attrs, const char *end, const char *name, char *out, size_t size) {
    size_t nl = strlen(name);
    for (const char *p = attrs; p < end; p++) {
        if (strncasecmp(p, name, nl) || (p > attrs && !isspace((unsigned char)p[-1]) && p[-1] != ':')) continue;
        const char *q = p + nl;
        while (q < end && isspace((unsigned char)*q)) q++;
        if (q >= end || *q != '=') continue;
        q++;
        while (q < end && isspace((unsigned char)*q)) q++;
        char quote = (q < end && (*q == '"' || *q == '\'')) ? *q++ : 0;
        size_t o = 0;
        while (q < end && (quote ? *q != quote : !isspace((unsigned char)*q) && *q != '>' && *q != '/') && o + 5 < size) {
            unsigned cp;
            int k = *q == '&' ? decode_entity(q, end, &cp) : 0;
            if (k) { o += (size_t)put_utf8(out + o, cp); q += k; }
            else out[o++] = *q++;
        }
        out[o] = '\0';
        return 1;
    }
    return 0;
}

void xml_text(const char *s, size_t len, char *out, size_t size) {
    const char *end = s + len;
    size_t o = 0;
    int space = 0;
    while (s < end && o + 5 < size) {
        if (*s == '<') {
            while (s < end && *s != '>') s++;
            s++;
            space = o > 0;
            continue;
        }
        unsigned cp;
        int k = *s == '&' ? decode_entity(s, end, &cp) : 0;
        if (k) s += k;
        else cp = next_cp((const unsigned char **)&s, (const unsigned char *)end, 0);
        if (cp <= ' ' || cp == 0xA0) { space = o > 0; continue; }
        if (space) out[o++] = ' ';
        space = 0;
        o += (size_t)put_utf8(out + o, cp);
    }
    out[o] = '\0';
}

/** Tags whose whole content is skipped. */
static int skip_tag(const char *n) {
    return !strcmp(n, "head") || !strcmp(n, "style") || !strcmp(n, "script") || !strcmp(n, "binary") ||
           !strcmp(n, "description") || !strcmp(n, "svg") || !strcmp(n, "noscript") || !strcmp(n, "math");
}

/**
 * @brief Block kind a tag opens, or -1 for inline / unknown tags.
 * @param n Lowercase local tag name.
 */
static int block_tag(const char *n) {
    static const char *const p_tags[] = { "p", "div", "tr", "dd", "dt", "v", "text-author", "section", "body",
                                          "ul", "ol", "table", "figure", "figcaption", "pre", "stanza", "poem",
                                          "article", "aside", "header", "footer", "main", "nav", "dl", "td-block" };
    if (!strcmp(n, "h1") || !strcmp(n, "h2") || !strcmp(n, "title")) return BLK_H1;
    if ((n[0] == 'h' && n[1] >= '3' && n[1] <= '6' && !n[2]) || !strcmp(n, "subtitle")) return BLK_H2;
    if (!strcmp(n, "li")) return BLK_LIST;
    if (!strcmp(n, "blockquote") || !strcmp(n, "epigraph") || !strcmp(n, "annotation"))
        return BLK_QUOTE;
    if (!strcmp(n, "center")) return BLK_CENTER;
    for (size_t i = 0; i < sizeof(p_tags) / sizeof(p_tags[0]); i++)
        if (!strcmp(n, p_tags[i])) return BLK_P;
    return -1;
}

int markup_to_doc(const char *src, size_t len, int latin1, Doc *out) {
    DocBuilder d = { .ok = 1 };
    const char *p = src, *end = src + len;
    int skip = 0, italic = 0, bold = 0, heading = 0, quote = 0, center = 0, list = 0;
    char skip_name[32] = "";

    while (p < end) {
        if (*p != '<') {
            if (skip) { p++; continue; }
            unsigned cp;
            int k = *p == '&' ? decode_entity(p, end, &cp) : 0;
            if (k) p += k;
            else cp = next_cp((const unsigned char **)&p, (const unsigned char *)end, latin1);
            d.style = (italic ? 1 : 0) | (bold ? 2 : 0);
            db_cp(&d, cp);
            continue;
        }
        if (p + 8 < end && !strncmp(p, "<![CDATA[", 9)) { /* CDATA: literal text */
            const char *c = p + 9, *e = c;
            while (e + 2 < end && strncmp(e, "]]>", 3)) e++;
            if (!skip) db_text(&d, c, (size_t)(e - c), latin1);
            p = e + 3;
            continue;
        }
        char name[32];
        const char *attrs, *te;
        const char *t = xml_next_tag(p, end, name, &attrs, &te);
        if (!t) break;
        if (t > p) { p = t; continue; } /* a comment was skipped: re-read from the tag */
        p = te + 1;
        int closing = name[0] == '/';
        const char *n = closing ? name + 1 : name;
        int self_close = te > attrs && te[-1] == '/';

        if (skip) { /* only the matching end tag matters while skipping */
            if (!strcmp(n, skip_name)) skip += closing ? -1 : (self_close ? 0 : 1);
            else if (!closing && !strcmp(skip_name, "svg") && !strcmp(n, "image")) { /* covers: <svg><image> */
                char href[512];
                if (xml_attr(attrs, te, "href", href, sizeof(href))) db_image(&d, href, BLK_P);
            }
            continue;
        }
        if (!closing && skip_tag(n)) {
            if (!self_close) { skip = 1; snprintf(skip_name, sizeof(skip_name), "%s", n); }
            continue;
        }
        if (!strcmp(n, "i") || !strcmp(n, "em") || !strcmp(n, "emphasis") || !strcmp(n, "var") || !strcmp(n, "dfn") ||
            !strcmp(n, "cite")) {
            if (!self_close) italic += closing ? (italic > 0 ? -1 : 0) : 1;
            continue;
        }
        if (!strcmp(n, "b") || !strcmp(n, "strong")) {
            if (!self_close) bold += closing ? (bold > 0 ? -1 : 0) : 1;
            continue;
        }
        if (!strcmp(n, "br")) { db_break(&d); continue; }
        if ((!strcmp(n, "img") || !strcmp(n, "image")) && !closing) {
            char href[512];
            if (xml_attr(attrs, te, "src", href, sizeof(href)) || xml_attr(attrs, te, "href", href, sizeof(href)))
                db_image(&d, href, heading ? heading : quote ? BLK_QUOTE : center ? BLK_CENTER : BLK_P);
            continue;
        }
        if (!strcmp(n, "hr")) { db_block(&d, BLK_RULE); db_block(&d, BLK_P); continue; }
        if (!strcmp(n, "empty-line")) { db_block(&d, BLK_BLANK); continue; }
        if (!strcmp(n, "td") || !strcmp(n, "th")) { if (d.has_text) d.space = 1; continue; }

        int kind = block_tag(n);
        if (kind < 0) continue;
        if (kind == BLK_H1 || kind == BLK_H2) heading = closing ? 0 : kind;
        else if (kind == BLK_QUOTE) quote += closing ? (quote > 0 ? -1 : 0) : 1;
        else if (kind == BLK_CENTER) center += closing ? (center > 0 ? -1 : 0) : 1;
        else if (kind == BLK_LIST) list = !closing;
        /* the paragraph that follows takes the innermost context */
        int k = heading ? heading : list ? BLK_LIST : quote ? BLK_QUOTE : center ? BLK_CENTER : BLK_P;
        if (closing && (kind == BLK_H1 || kind == BLK_H2 || kind == BLK_LIST)) {
            db_block(&d, quote ? BLK_QUOTE : center ? BLK_CENTER : BLK_P);
        } else if (!self_close || closing) db_block(&d, k);
    }
    return db_finish(&d, out);
}

/* ------------------------------------------------------------------ */
/* plain text                                                           */
/* ------------------------------------------------------------------ */

/**
 * @brief Is this line a chapter heading? ("CHAPTER IV", "Capítulo 3", "Prólogo", "# Title").
 * @param line Trimmed line (UTF-8 or Latin-1).
 */
static int is_heading_line(const char *line, size_t len) {
    static const char *const words[] = { "chapter", "capítulo", "capitulo", "cap\xedtulo", "part ", "parte ",
                                         "book ", "libro ", "prologue", "prólogo", "prologo", "pr\xf3logo",
                                         "epilogue", "epílogo", "epilogo", "ep\xedlogo", "introduction",
                                         "introducción", "chapitre", "kapitel", "act ", "CAPÍTULO", "PRÓLOGO",
                                         "EPÍLOGO", "INTRODUCCIÓN" };
    if (len >= 2 && line[0] == '#' && (line[1] == ' ' || (line[1] == '#' && len > 2 && line[2] == ' ')))
        return 1;
    if (len == 0 || len > 60) return 0;
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        size_t wl = strlen(words[i]);
        if (len < wl || strncasecmp(line, words[i], wl)) continue;
        if (len == wl) return 1;
        char c = line[wl];
        if (c == ' ' || c == '.' || c == ':' || isdigit((unsigned char)c) || words[i][wl - 1] == ' ') return 1;
    }
    return 0;
}

/**
 * @brief Inline Markdown: **bold**, *italic*, _italic_ (only in .md files).
 */
static void md_inline(DocBuilder *d, const char *s, size_t len) {
    int italic = 0, bold = 0;
    for (size_t i = 0; i < len;) {
        if (s[i] == '*' && i + 1 < len && s[i + 1] == '*') { bold = !bold; i += 2; continue; }
        int at_word = i == 0 || s[i - 1] == ' ' || (i + 1 < len && s[i + 1] == ' ') || i + 1 == len;
        if ((s[i] == '*' || s[i] == '_') && at_word) { italic = !italic; i++; continue; }
        const unsigned char *p = (const unsigned char *)s + i;
        d->style = (italic ? 1 : 0) | (bold ? 2 : 0);
        db_cp(d, next_cp(&p, (const unsigned char *)s + len, 0));
        i = (size_t)((const char *)p - s);
    }
    d->style = STYLE_REGULAR;
}

/**
 * @brief Plain text (or Markdown) to a Doc. Paragraphs: blank-line separated
 *        text has its hard-wrapped lines joined; otherwise every line (or
 *        every indented line) starts a paragraph.
 */
static int text_to_doc(const char *s, size_t len, int markdown, Doc *out) {
    DocBuilder d = { .ok = 1 };
    size_t lines = 0, blanks = 0, indented = 0;
    for (size_t i = 0; i < len;) { /* paragraph style of this chunk */
        size_t e = i;
        while (e < len && s[e] != '\n') e++;
        size_t a = i;
        while (a < e && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
        if (a == e) blanks++;
        else { lines++; if (a - i >= 2 || (a > i && s[i] == '\t')) indented++; }
        i = e + 1;
    }
    int joined = blanks * 8 >= lines;           /* hard-wrapped, blank lines between paragraphs */
    int by_indent = !joined && indented * 5 >= lines && indented * 10 < lines * 9;

    int in_para = 0;
    for (size_t i = 0; i < len;) {
        size_t e = i;
        while (e < len && s[e] != '\n') e++;
        size_t a = i, b = e;
        while (a < b && (s[a] == ' ' || s[a] == '\t')) a++;
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) b--;
        const char *t = s + a;
        size_t tl = b - a;
        if (!tl) {
            in_para = 0;
        } else if (is_heading_line(t, tl)) {
            int h2 = t[0] == '#' && t[1] == '#';
            while (tl && (*t == '#' || *t == ' ')) { t++; tl--; }
            db_block(&d, h2 ? BLK_H2 : BLK_H1);
            db_text(&d, t, tl, 0);
            db_block(&d, BLK_P);
            in_para = 0;
        } else if (markdown && tl >= 3 && (t[0] == '-' || t[0] == '*' || t[0] == '_') &&
                   strspn(t, "-*_ ") == tl) {
            db_block(&d, BLK_RULE);
            in_para = 0;
        } else {
            int list = markdown && tl > 2 && (t[0] == '-' || t[0] == '*' || t[0] == '+') && t[1] == ' ';
            int quote = markdown && t[0] == '>';
            if (list) { t += 2; tl -= 2; }
            if (quote) { t++; tl--; while (tl && *t == ' ') { t++; tl--; } }
            int new_para = !in_para || list || quote || !joined || (by_indent && a > i);
            if (by_indent && in_para && a == i) new_para = 0;
            if (new_para) db_block(&d, list ? BLK_LIST : quote ? BLK_QUOTE : BLK_P);
            else d.space = d.has_text;
            if (markdown) md_inline(&d, t, tl);
            else db_text(&d, t, tl, 0);
            in_para = 1;
        }
        i = e + 1;
    }
    return db_finish(&d, out);
}

/* ------------------------------------------------------------------ */
/* books                                                                */
/* ------------------------------------------------------------------ */

/** A chapter of a plain file: a byte range. */
typedef struct {
    long start, end;
} Range;

/** A gamebook node. */
typedef struct {
    const char      *name;
    const JsonValue *node;
} CyoaNode;

struct Book {
    BookFormat fmt;
    char      *path;
    char      *title;
    int        chapters;
    TocItem   *toc;
    int        toc_count, toc_cap;
    Epub      *epub;
    Range     *ranges;      /**< TXT / HTML / FB2. */
    int        ranges_cap;
    int        markdown;    /**< .md */
    int        latin1;      /**< Declared single-byte encoding (HTML / FB2). */
    JsonValue *json;        /**< CYOA. */
    Zip       *zip;         /**< CYOA package (book.json + images/), or NULL for a plain-JSON book. */
    CyoaNode  *nodes;
    int        start;
};

BookFormat book_format(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return FMT_NONE;
    if (!strcasecmp(dot, ".epub")) return FMT_EPUB;
    if (!strcasecmp(dot, ".txt") || !strcasecmp(dot, ".md") || !strcasecmp(dot, ".markdown")) return FMT_TXT;
    if (!strcasecmp(dot, ".html") || !strcasecmp(dot, ".htm") || !strcasecmp(dot, ".xhtml")) return FMT_HTML;
    if (!strcasecmp(dot, ".fb2")) return FMT_FB2;
    if (!strcasecmp(dot, ".cyoa") || !strcasecmp(dot, ".json")) return FMT_CYOA;
    if (!strcasecmp(dot, ".cbz")) return FMT_CBZ;
    return FMT_NONE;
}

/** @brief Add a TOC entry. */
static void toc_push(Book *b, const char *title, int chapter, int depth) {
    if (!title || !*title) return;
    if (b->toc_count == b->toc_cap) {
        int cap = b->toc_cap ? b->toc_cap * 2 : 32;
        TocItem *t = realloc(b->toc, (size_t)cap * sizeof(TocItem));
        if (!t) return;
        b->toc = t;
        b->toc_cap = cap;
    }
    b->toc[b->toc_count++] = (TocItem){ strdup(title), chapter, depth };
}

/** @brief Add a chapter byte range. */
static void range_push(Book *b, long start, long end) {
    if (end <= start) return;
    if (b->chapters == b->ranges_cap) {
        int cap = b->ranges_cap ? b->ranges_cap * 2 : 32;
        Range *r = realloc(b->ranges, (size_t)cap * sizeof(Range));
        if (!r) return;
        b->ranges = r;
        b->ranges_cap = cap;
    }
    b->ranges[b->chapters++] = (Range){ start, end };
}

/**
 * @brief Read a byte range of the book file.
 * @return malloc'd NUL-terminated bytes, or NULL.
 */
static char *read_range(const char *path, long start, long end, size_t *len) {
    if (end - start > (long)MAX_RANGE) end = start + (long)MAX_RANGE;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *buf = malloc((size_t)(end - start) + 1);
    size_t got = 0;
    if (buf && !fseek(f, start, SEEK_SET)) got = fread(buf, 1, (size_t)(end - start), f);
    fclose(f);
    if (!buf) return NULL;
    buf[got] = '\0';
    *len = got;
    return buf;
}

/**
 * @brief Scan a file in SCAN_CHUNK pieces with SCAN_LOOK bytes of look-ahead.
 * @param fn Called with the window, its file offset, and how many of its bytes
 *           are new (positions past that are only look-ahead). Return 0 to stop.
 * @return File size, or -1.
 */
static long scan_file(const char *path, int (*fn)(void *ctx, const char *w, size_t n, size_t fresh, long off),
                      void *ctx) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char *w = malloc(SCAN_CHUNK + SCAN_LOOK + 1);
    if (!w) { fclose(f); return -1; }
    long off = 0;
    size_t n = fread(w, 1, SCAN_CHUNK + SCAN_LOOK, f);
    for (;;) {
        size_t fresh = n > SCAN_CHUNK ? SCAN_CHUNK : n;
        w[n] = '\0';
        if (!n || !fn(ctx, w, n, fresh, off)) break;
        if (n <= SCAN_CHUNK) { off += (long)n; break; }
        memmove(w, w + SCAN_CHUNK, n - SCAN_CHUNK); /* the look-ahead becomes the start */
        n -= SCAN_CHUNK;
        off += SCAN_CHUNK;
        n += fread(w + n, 1, SCAN_CHUNK + SCAN_LOOK - n, f);
    }
    free(w);
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fclose(f);
    return size;
}

/* ---- txt ---- */

/** TXT scan state. */
typedef struct {
    Book *b;
    long  chapter_at;  /**< Start of the current chapter. */
    long  line_at;     /**< Start of the line being read (file offset). */
    char  line[256];   /**< Its first bytes. */
    size_t line_len;
    int   prev_blank;
} TxtScan;

/** @brief Look at one finished line: a heading starts a chapter; long chapters are cut at blank lines. */
static void txt_line(TxtScan *s, long next_line_at) {
    Book *b = s->b;
    char *t = s->line;
    size_t len = s->line_len;
    while (len && (*t == ' ' || *t == '\t' || *t == '\xEF' || *t == '\xBB' || *t == '\xBF')) { t++; len--; }
    while (len && (t[len - 1] == '\r' || t[len - 1] == ' ' || t[len - 1] == '\t')) len--;
    t[len] = '\0';
    int blank = len == 0;
    if (!blank && (s->prev_blank || s->line_at == 0) && is_heading_line(t, len) && s->line_at > s->chapter_at) {
        range_push(b, s->chapter_at, s->line_at);
        s->chapter_at = s->line_at;
    }
    if (!blank && (s->prev_blank || s->line_at == 0) && is_heading_line(t, len)) {
        char title[TITLE_MAX];
        while (*t == '#' || *t == ' ') t++;
        xml_text(t, strlen(t), title, sizeof(title)); /* decodes and tidies */
        toc_push(b, title, b->chapters, 0);
    }
    if (blank && next_line_at - s->chapter_at > (long)SPLIT_SIZE) { /* no headings for a long while */
        range_push(b, s->chapter_at, next_line_at);
        s->chapter_at = next_line_at;
    }
    s->prev_blank = blank;
}

/** @brief scan_file() callback for TXT: split into lines. */
static int txt_chunk(void *ctx, const char *w, size_t n, size_t fresh, long off) {
    TxtScan *s = ctx;
    (void)n;
    for (size_t i = 0; i < fresh; i++) {
        if (w[i] == '\n') {
            txt_line(s, off + (long)i + 1);
            s->line_at = off + (long)i + 1;
            s->line_len = 0;
        } else if (s->line_len < sizeof(s->line) - 1) s->line[s->line_len++] = w[i];
    }
    return 1;
}

/* ---- html / fb2 ---- */

/** Markup scan state (one tag event per chapter boundary). */
typedef struct {
    Book *b;
    int   fb2;
    long  body_at;        /**< Content start (after <body>), -1 before it. */
    long  body_end;
    int   depth;          /**< FB2 section depth. */
    long  starts[2048];   /**< Chapter starts (offset) with their titles. */
    char *titles[2048];
    int   level[2048];    /**< FB2: section depth of each start. */
    int   n;
    char  meta_title[TITLE_MAX];
    int   done;
} MarkScan;

/** @brief Case-insensitive prefix test. */
static int has(const char *w, const char *tag) { return !strncasecmp(w, tag, strlen(tag)); }

/** @brief Text of the first title element after a position in the window. */
static void title_after(const char *w, const char *end, const char *open, const char *close, char *out) {
    out[0] = '\0';
    const char *a = NULL;
    for (const char *p = w; p + strlen(open) < end; p++)
        if (*p == '<' && has(p, open)) { a = p; break; }
    if (!a) return;
    const char *gt = memchr(a, '>', (size_t)(end - a));
    if (!gt) return;
    for (const char *p = gt; p + strlen(close) < end; p++)
        if (*p == '<' && has(p, close)) { xml_text(gt + 1, (size_t)(p - gt - 1), out, TITLE_MAX); return; }
}

/** @brief scan_file() callback for HTML / FB2. */
static int mark_chunk(void *ctx, const char *w, size_t n, size_t fresh, long off) {
    MarkScan *s = ctx;
    const char *end = w + n;
    if (off == 0) {
        const char *open = s->fb2 ? "<book-title" : "<title", *close = s->fb2 ? "</book-title" : "</title";
        title_after(w, end, open, close, s->meta_title);
        char enc[64] = "";
        const char *e = strstr(w, "encoding=");
        if (!e) e = strstr(w, "charset=");
        if (e) {
            e = strchr(e, '=') + 1;
            while (*e == '"' || *e == '\'') e++;
            size_t k = 0;
            while (e[k] && e[k] != '"' && e[k] != '\'' && e[k] != '>' && e[k] != ' ' && k < 63) { enc[k] = e[k]; k++; }
            enc[k] = '\0';
            s->b->latin1 = !strncasecmp(enc, "iso-8859", 8) || !strncasecmp(enc, "windows-125", 11) ||
                           !strcasecmp(enc, "latin1") || !strcasecmp(enc, "cp1252");
        }
    }
    for (size_t i = 0; i < fresh && !s->done; i++) {
        if (w[i] != '<') continue;
        const char *t = w + i;
        long at = off + (long)i;
        if (has(t, "<body") && s->body_at < 0) {
            if (s->fb2 && strstr(t, "name=\"notes\"") && strstr(t, "name=\"notes\"") < strchr(t, '>')) { s->done = 1; break; }
            const char *gt = memchr(t, '>', (size_t)(end - t));
            s->body_at = at + (gt ? gt - t + 1 : 5);
        } else if (has(t, "</body") && s->body_at >= 0) {
            s->body_end = at;
            if (s->fb2) s->done = 1; /* the notes body and the binaries follow */
        } else if (s->body_at >= 0 && s->n < 2048) {
            int is_start = 0, lvl = 0;
            if (s->fb2) {
                if (has(t, "<section") && (t[8] == '>' || isspace((unsigned char)t[8]))) { lvl = ++s->depth; is_start = lvl <= 2; }
                else if (has(t, "</section")) s->depth--;
            } else if ((has(t, "<h1") || has(t, "<h2")) && (t[3] == '>' || isspace((unsigned char)t[3]))) is_start = 1;
            if (is_start) {
                char title[TITLE_MAX];
                if (s->fb2) title_after(t, end, "<title", "</title", title);
                else {
                    const char *gt = memchr(t, '>', (size_t)(end - t));
                    const char *close = gt ? strstr(gt, "</h") : NULL;
                    title[0] = '\0';
                    if (gt && close) xml_text(gt + 1, (size_t)(close - gt - 1), title, sizeof(title));
                }
                s->starts[s->n] = at;
                s->level[s->n] = lvl;
                s->titles[s->n++] = strdup(title);
            }
        }
    }
    return !s->done;
}

/**
 * @brief Chapters of an HTML / FB2 file. FB2 uses its top-level sections, or the
 *        second level when the whole book is one section.
 */
static int open_markup(Book *b, int fb2) {
    MarkScan *s = calloc(1, sizeof(MarkScan));
    if (!s) return 0;
    s->b = b;
    s->fb2 = fb2;
    s->body_at = s->body_end = -1;
    long size = scan_file(b->path, mark_chunk, s);
    if (size < 0) { free(s); return 0; }
    if (s->body_at < 0) s->body_at = 0;          /* a fragment without <body> */
    if (s->body_end < 0) s->body_end = size;
    if (s->meta_title[0]) b->title = strdup(s->meta_title);

    int top = 0, use = 1;
    for (int i = 0; i < s->n; i++) top += s->level[i] == 1;
    if (fb2 && top == 1) use = 2;
    int first = 1;
    for (int i = 0; i < s->n; i++) {
        if (fb2 && s->level[i] != use) continue;
        if (first && s->starts[i] - s->body_at > 512) range_push(b, s->body_at, s->starts[i]); /* front matter */
        first = 0;
        long next = s->body_end;
        for (int j = i + 1; j < s->n; j++)
            if (!fb2 || s->level[j] == use) { next = s->starts[j]; break; }
        toc_push(b, s->titles[i], b->chapters, 0);
        range_push(b, s->starts[i], next);
    }
    if (first) range_push(b, s->body_at, s->body_end);
    if (!b->chapters) range_push(b, 0, size);
    for (int i = 0; i < s->n; i++) free(s->titles[i]);
    free(s);
    return b->chapters > 0;
}

/* ---- cyoa ---- */

static const char *restart_label = "Start again";
static const char *back_label = "Back to the story";
static const char *continue_label = "Continue";

/** @brief Is tag one of CYOA_FEATURES (space-separated)? */
static int feature_known(const char *tag) {
    size_t len = strlen(tag);
    for (const char *p = CYOA_FEATURES; *p;) {
        size_t n = strcspn(p, " ");
        if (n == len && !memcmp(p, tag, len)) return 1;
        p += n + (p[n] == ' ');
    }
    return 0;
}

/**
 * @brief Can this build read the book: its "format_version" not newer than
 *        CYOA_FORMAT_VERSION and every "requires" tag in CYOA_FEATURES?
 * @param json The book's root.
 * @param err  Out, when it can't: BOOK_ERR_NEWER + what is missing (a static buffer).
 * @return 1 when it can (also when the book declares nothing).
 */
static int cyoa_supported(const JsonValue *json, const char **err) {
    static char why[160];
    const JsonValue *v = json_get(json, "format_version");
    if (v && v->type == JSON_NUMBER && v->num > CYOA_FORMAT_VERSION) {
        snprintf(why, sizeof(why), "%sformat %g (this one reads %d)", BOOK_ERR_NEWER, v->num, CYOA_FORMAT_VERSION);
        *err = why;
        return 0;
    }
    const JsonValue *req = json_get(json, "requires");
    size_t n = snprintf(why, sizeof(why), "%s", BOOK_ERR_NEWER), first = n;
    for (const JsonValue *c = req && req->type == JSON_ARRAY ? req->child : NULL; c; c = c->next) {
        if (c->type != JSON_STRING || !*c->str) continue;
        if (!feature_known(c->str) && n < sizeof(why)) /* unknown: named in the error, all of them */
            n += snprintf(why + n, sizeof(why) - n, "%s%s", n > first ? ", " : "", c->str);
    }
    if (n == first) return 1;
    *err = why;
    return 0;
}

/**
 * @brief Gamebook nodes in file order. The book is plain JSON, or a ZIP package
 *        holding book.json and the pictures its nodes name (images/12.jpg).
 * @param err Out: why it can't be read, when the format check refuses it.
 */
static int open_cyoa(Book *b, const char **err) {
    b->zip = zip_open(b->path); /* NULL for plain JSON */
    if (b->zip) {
        int i = zip_find(b->zip, "book.json");
        char *text = i >= 0 && zip_size(b->zip, i) <= 8u * 1024 * 1024 ? zip_read(b->zip, i, NULL) : NULL;
        const char *t = text && !memcmp(text, "\xEF\xBB\xBF", 3) ? text + 3 : text; /* UTF-8 BOM */
        b->json = t ? json_parse(t) : NULL;
        free(text);
    } else {
        b->json = json_parse_file(b->path, 8u * 1024 * 1024);
    }
    if (b->json && !cyoa_supported(b->json, err)) return 0;
    const JsonValue *nodes = json_get(b->json, "nodes");
    if (!nodes || nodes->type != JSON_OBJECT) return 0;
    int n = 0;
    for (const JsonValue *c = nodes->child; c; c = c->next) n++;
    b->nodes = calloc((size_t)(n ? n : 1), sizeof(CyoaNode));
    if (!b->nodes) return 0;
    for (const JsonValue *c = nodes->child; c; c = c->next) b->nodes[b->chapters++] = (CyoaNode){ c->key, c };
    const char *t = json_str(b->json, "title", NULL);
    if (t) b->title = strdup(t);
    const char *start = json_str(b->json, "start_node", NULL);
    for (int i = 0; start && i < b->chapters; i++)
        if (!strcmp(b->nodes[i].name, start)) b->start = i;
    return b->chapters > 0;
}

/** @brief Chapter index of a node name, or -1. */
static int cyoa_find(const Book *b, const char *name) {
    for (int i = 0; name && i < b->chapters; i++)
        if (!strcmp(b->nodes[i].name, name)) return i;
    return -1;
}

int book_node_index(const Book *b, const char *name, size_t len) {
    if (!b || b->fmt != FMT_CYOA) return -1;
    for (int i = 0; i < b->chapters; i++)
        if (strlen(b->nodes[i].name) == len && !memcmp(b->nodes[i].name, name, len)) return i;
    return -1;
}

/**
 * @brief One of a node's pictures: "art" is a picture or a list of them.
 * @param pick Which one (0 for a single picture).
 * @return Its JSON object, or NULL.
 */
static const JsonValue *art_item(const JsonValue *node, int pick) {
    const JsonValue *art = json_get(node, "art");
    if (!art || art->type != JSON_ARRAY) return pick == 0 ? art : NULL;
    for (const JsonValue *c = art->child; c; c = c->next)
        if (pick-- == 0) return c;
    return NULL;
}

/** @brief The vector picture pick of a node's JSON ("art"), or NULL. */
static const char *node_art(const JsonValue *node, int pick, int *w, int *h, int *invert) {
    const JsonValue *art = art_item(node, pick);
    const char *cmd = json_str(art, "cmd", NULL);
    const JsonValue *jw = json_get(art, "w"), *jh = json_get(art, "h"), *ji = json_get(art, "invert");
    if (invert) *invert = ji && ji->type == JSON_BOOL && ji->num != 0;
    int cw = jw && jw->type == JSON_NUMBER ? (int)jw->num : VECART_W;
    int ch = jh && jh->type == JSON_NUMBER ? (int)jh->num : VECART_H;
    if (!cmd || cw < 1 || ch < 1 || cw > VECART_MAX || ch > VECART_MAX) return NULL;
    if (w) *w = cw;
    if (h) *h = ch;
    return cmd;
}

const char *book_node_art(const Book *b, int chapter, int *w, int *h, int *invert) {
    return book_node_art_pick(b, chapter, 0, w, h, invert);
}

int book_node_art_count(const Book *b, int chapter) {
    if (b->fmt != FMT_CYOA || chapter < 0 || chapter >= b->chapters) return 0;
    int n = 0;
    while (node_art(b->nodes[chapter].node, n, NULL, NULL, NULL)) n++;
    return n;
}

const char *book_node_art_pick(const Book *b, int chapter, int pick, int *w, int *h, int *invert) {
    if (b->fmt != FMT_CYOA || chapter < 0 || chapter >= b->chapters) return NULL;
    return node_art(b->nodes[chapter].node, pick, w, h, invert);
}

/** @brief Is name one of a node's names (a string, or an array of strings)? */
static int json_names(const JsonValue *v, const char *name) {
    if (!v || !name) return 0;
    if (v->type == JSON_STRING) return !strcmp(v->str, name);
    for (const JsonValue *c = v->type == JSON_ARRAY ? v->child : NULL; c; c = c->next)
        if (c->type == JSON_STRING && !strcmp(c->str, name)) return 1;
    return 0;
}

int book_story_start(const Book *b) {
    int start = book_start_chapter(b), targets[CYOA_MAX_CHOICES];
    if (book_special_title(b, start) && book_choices(b, start, targets) > 0 && targets[0] >= 0) return targets[0];
    return start;
}

const char *book_special_title(const Book *b, int chapter) {
    if (b->fmt != FMT_CYOA || chapter < 0 || chapter >= b->chapters) return NULL;
    const JsonValue *node = b->nodes[chapter].node;
    const char *type = json_str(node, "type", "");
    return !strcmp(type, "special") ? json_str(node, "title", b->nodes[chapter].name) : NULL;
}

int book_special_locked(const Book *b, int chapter) {
    return book_special_title(b, chapter) && json_get(b->nodes[chapter].node, "unlocked_by");
}

int book_special_unlocked_by(const Book *b, int special, int visited) {
    if (!book_special_title(b, special) || visited < 0 || visited >= b->chapters) return 0;
    return json_names(json_get(b->nodes[special].node, "unlocked_by"), b->nodes[visited].name);
}

/** @brief A special page is open to the reader: it needs no unlock, or it has been unlocked. */
static int special_open(const Book *b, int chapter, const uint8_t *unlocked) {
    return book_special_title(b, chapter) && (!json_get(b->nodes[chapter].node, "unlocked_by") || unlocked[chapter]);
}

int book_special_listed(const Book *b, int chapter, const uint8_t *unlocked) {
    if (!special_open(b, chapter, unlocked)) return 0;
    for (int r = 0; r < b->chapters; r++) /* hidden by an open page that replaces it */
        if (r != chapter && special_open(b, r, unlocked) &&
            json_names(json_get(b->nodes[r].node, "replaces"), b->nodes[chapter].name))
            return 0;
    return 1;
}

/**
 * @brief A node as a Doc: the book's title over the start node, a special page's
 *        title, its picture (its vector "art", else its "image"), a centred caption
 *        in italics under it, its text, a rule and its choices (an ending offers the
 *        restart label; a special page read out of the story, only the back label).
 */
/**
 * @brief A node's picture and its caption: the vector art when it has one, else its image.
 * @param pic  The node holding the picture.
 * @param own  It is the page's own node ("#art"), else another one placed with <img:...> ("#art:<node>").
 * @param flow Inside the text flow (<img:N flow>: BLK_FIGURE, half a page at most), else page-sized.
 * @return 1 when the node has a picture.
 */
static int cyoa_picture(DocBuilder *d, const Book *b, int pic, int own, int flow) {
    const JsonValue *node = b->nodes[pic].node;
    char src[300];
    if (node_art(node, 0, NULL, NULL, NULL))
        snprintf(src, sizeof(src), own ? "%s" : "%s:%s", "#art", b->nodes[pic].name); /* RENDER_ART_SRC */
    else snprintf(src, sizeof(src), "%s", json_str(node, "image", ""));
    if (!*src) return 0;
    const char *caption = json_str(node, "caption", "");
    db_image_kind(d, src, flow ? BLK_FIGURE : BLK_IMAGE, BLK_CENTER);
    d->style = STYLE_ITALIC;
    db_text(d, caption, strlen(caption), 0);
    d->style = 0;
    return 1;
}

/**
 * @brief One line of a node's text as a paragraph; "<img:N>" in it places node N's
 *        picture (a plate) there, splitting the paragraph: page-sized with its caption
 *        under it, or "<img:N flow>" smaller, inside the text. An unknown node or one
 *        with no picture is left out.
 */
static void cyoa_text_line(DocBuilder *d, const Book *b, const char *p, size_t len) {
    const char *end = p + len;
    db_block(d, BLK_P);
    while (p < end) {
        const char *tag = NULL;
        for (const char *s = p; s + 5 <= end && !tag; s++)
            if (!memcmp(s, "<img:", 5)) tag = s;
        const char *close = tag ? memchr(tag, '>', (size_t)(end - tag)) : NULL;
        if (!close) {
            db_text(d, p, (size_t)(end - p), 0);
            return;
        }
        db_text(d, p, (size_t)(tag - p), 0);
        const char *name = tag + 5;
        while (name < close && *name == ' ') name++;
        size_t n = 0;
        while (name + n < close && name[n] != ' ') n++;
        const char *opt = name + n;
        while (opt < close && *opt == ' ') opt++;
        int flow = close - opt >= 4 && !memcmp(opt, "flow", 4);
        int pic = book_node_index(b, name, n);
        if (pic >= 0 && cyoa_picture(d, b, pic, 0, flow)) {
            if (flow && *json_str(b->nodes[pic].node, "caption", "")) db_block(d, BLK_BLANK); /* room before the text */
            db_block(d, BLK_P);
        }
        p = close + 1;
    }
}

static int cyoa_doc(const Book *b, int chapter, int reference, Doc *out) {
    DocBuilder d = { .ok = 1 };
    const JsonValue *node = b->nodes[chapter].node;
    const char *text = json_str(node, "text", "");
    if (chapter == b->start) { /* the book's title over the first node */
        db_block(&d, BLK_H1);
        db_text(&d, b->title, strlen(b->title), 0);
        const char *author = json_str(b->json, "author", NULL);
        if (author) { db_block(&d, BLK_CENTER); d.style = STYLE_ITALIC; db_text(&d, author, strlen(author), 0); d.style = 0; }
        db_block(&d, BLK_BLANK);
    }
    const char *title = book_special_title(b, chapter);
    if (title) {
        db_block(&d, BLK_H2);
        db_text(&d, title, strlen(title), 0);
    }
    if (cyoa_picture(&d, b, chapter, 1, 0) && *json_str(node, "caption", "") && *text) db_block(&d, BLK_BLANK);
    for (const char *p = text; *p;) { /* paragraphs at line breaks */
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        cyoa_text_line(&d, b, p, len);
        p += len + (e ? 1 : 0);
    }
    if (!reference && book_node_passthrough(b, chapter)) return db_finish(&d, out); /* nothing to choose */
    db_block(&d, BLK_RULE);
    if (reference) {
        db_block(&d, BLK_CHOICE);
        db_text(&d, back_label, strlen(back_label), 0);
        return db_finish(&d, out);
    }
    int targets[CYOA_MAX_CHOICES], n = book_choices(b, chapter, targets);
    const JsonValue *choices = json_get(node, "choices");
    int i = 0;
    for (const JsonValue *c = choices ? choices->child : NULL; c && i < n; c = c->next) {
        const char *label = json_str(c, "label", NULL);
        if (!label || cyoa_find(b, json_str(c, "target", NULL)) < 0) continue;
        db_block(&d, BLK_CHOICE);
        db_text(&d, label, strlen(label), 0);
        i++;
    }
    if (!i) { /* an ending: on to its event, or start again */
        const char *label = book_node_event(b, chapter) ? continue_label : restart_label;
        db_block(&d, BLK_CHOICE);
        db_text(&d, label, strlen(label), 0);
    }
    return db_finish(&d, out);
}

int book_node_passthrough(const Book *b, int chapter) {
    if (!b || b->fmt != FMT_CYOA || chapter < 0 || chapter >= b->chapters) return 0;
    if (chapter == b->start || book_special_title(b, chapter)) return 0;
    const JsonValue *node = b->nodes[chapter].node;
    for (const char *t = json_str(node, "text", ""); *t; t++)
        if (*t != ' ' && *t != '\n' && *t != '\r' && *t != '\t') return 0; /* it has text */
    if (!node_art(node, 0, NULL, NULL, NULL) && !*json_str(node, "image", "")) return 0;
    int targets[CYOA_MAX_CHOICES];
    return book_choices(b, chapter, targets) == 1;
}

int book_choices(const Book *b, int chapter, int targets[CYOA_MAX_CHOICES]) {
    if (b->fmt != FMT_CYOA || chapter < 0 || chapter >= b->chapters) return 0;
    const JsonValue *choices = json_get(b->nodes[chapter].node, "choices");
    int n = 0;
    for (const JsonValue *c = choices ? choices->child : NULL; c && n < CYOA_MAX_CHOICES; c = c->next) {
        int t = cyoa_find(b, json_str(c, "target", NULL));
        if (t >= 0) targets[n++] = t;
    }
    if (!n) targets[n++] = -1; /* an ending: start again */
    return n;
}

/** @brief Is name (len bytes) one of the items (names separated by ',')? */
static int item_has(const char *items, const char *name, size_t len) {
    for (const char *p = items; p && *p;) {
        const char *comma = strchr(p, ',');
        size_t n = comma ? (size_t)(comma - p) : strlen(p);
        if (n == len && !memcmp(p, name, len)) return 1;
        p = comma ? comma + 1 : p + n;
    }
    return 0;
}

/** @brief The names of a key that is a name or a list of names: the first, then each next (NULL at the end). */
static const JsonValue *name_first(const JsonValue *v) {
    return v && v->type == JSON_STRING ? v : v && v->type == JSON_ARRAY ? v->child : NULL;
}

/** @brief Is it an item name (a non-empty string with no ',')? */
static int item_name(const JsonValue *c) { return c->type == JSON_STRING && *c->str && !strchr(c->str, ','); }

/** @brief Remove an item from a list of names separated by ','. @return 1 when it was there. */
static int item_remove(char *items, const char *name, size_t len) {
    for (char *p = items; *p;) {
        char *comma = strchr(p, ',');
        size_t n = comma ? (size_t)(comma - p) : strlen(p);
        if (n == len && !memcmp(p, name, len)) {
            if (comma) memmove(p, comma + 1, strlen(comma + 1) + 1); /* "a,X,b" -> "a,b" */
            else if (p > items) p[-1] = '\0';                       /* "a,X" -> "a" */
            else *p = '\0';
            return 1;
        }
        p = comma ? comma + 1 : p + n;
    }
    return 0;
}

/** @brief "give" -> 1, "take" -> -1, else 0. */
static int verb_kind(const char *verb) { return !verb ? 0 : !strcmp(verb, "give") ? 1 : !strcmp(verb, "take") ? -1 : 0; }

int book_event_item_kind(const Book *b, const char *event) {
    int k = verb_kind(event), c = k || !b || !event ? -1 : book_event_chapter(b, event);
    return c >= 0 ? verb_kind(json_str(b->nodes[c].node, "for", NULL)) : k;
}

/** @brief Does a node's "item" (a name or a list) name this item? */
static int names_item(const JsonValue *v, const char *item) {
    for (const JsonValue *c = name_first(v); c; c = v->type == JSON_STRING ? NULL : c->next)
        if (c->type == JSON_STRING && !strcmp(c->str, item)) return 1;
    return 0;
}

const char *book_item_event(const Book *b, int chapter, const char *event) {
    if (b->fmt != FMT_CYOA || chapter < 0 || chapter >= b->chapters || !verb_kind(event)) return event;
    const JsonValue *v = json_get(b->nodes[chapter].node, "item");
    for (const JsonValue *it = name_first(v); it; it = v->type == JSON_STRING ? NULL : it->next) {
        if (!item_name(it)) continue;
        for (int i = 0; i < b->chapters; i++) { /* the book's own screen for this item */
            const JsonValue *n = b->nodes[i].node;
            if (!strcmp(json_str(n, "type", ""), "event") && !strcmp(json_str(n, "for", ""), event) &&
                names_item(json_get(n, "item"), it->str))
                return b->nodes[i].name;
        }
    }
    return event;
}

int book_node_apply_items(const Book *b, int chapter, int give, char *items, size_t size) {
    if (b->fmt != FMT_CYOA || chapter < 0 || chapter >= b->chapters || !items || !size) return 0;
    const JsonValue *v = json_get(b->nodes[chapter].node, "item");
    int changed = 0;
    for (const JsonValue *c = name_first(v); c; c = v->type == JSON_STRING ? NULL : c->next) {
        size_t len = item_name(c) ? strlen(c->str) : 0, used = strlen(items);
        if (!len) continue;
        if (!give) changed += item_remove(items, c->str, len);
        else if (!item_has(items, c->str, len) && used + (used > 0) + len + 1 <= size) { /* no room: dropped */
            snprintf(items + used, size - used, "%s%s", used ? "," : "", c->str);
            changed++;
        }
    }
    return changed;
}

int book_node_item_list(const Book *b, int chapter, char *out, size_t size) {
    int n = 0;
    size_t used = 0;
    if (!size) return 0;
    out[0] = '\0';
    if (b->fmt != FMT_CYOA || chapter < 0 || chapter >= b->chapters) return 0;
    const JsonValue *v = json_get(b->nodes[chapter].node, "item");
    for (const JsonValue *e = name_first(v); e; e = v->type == JSON_STRING ? NULL : e->next)
        if (item_name(e)) {
            used += (size_t)snprintf(out + used, used < size ? size - used : 0, "%s%s", n ? ", " : "", e->str);
            n++;
        }
    if (used >= size) out[size - 1] = '\0';
    return n;
}

int book_choice_open(const Book *b, int chapter, int choice, const char *items) {
    if (b->fmt != FMT_CYOA || chapter < 0 || chapter >= b->chapters) return 1;
    const JsonValue *choices = json_get(b->nodes[chapter].node, "choices"), *c = choices ? choices->child : NULL;
    for (int n = 0; c; c = c->next) /* the choice-th one book_choices() keeps (a bad target is skipped) */
        if (cyoa_find(b, json_str(c, "target", NULL)) >= 0 && n++ == choice) break;
    const JsonValue *v = c ? json_get(c, "needs") : NULL, *one = v && v->type == JSON_STRING ? v : NULL;
    for (const JsonValue *r = one ? one : v && v->type == JSON_ARRAY ? v->child : NULL; r; r = one ? NULL : r->next) {
        if (r->type != JSON_STRING || !*r->str) continue;
        int not = r->str[0] == '!';
        const char *name = r->str + not;
        if (item_has(items, name, strlen(name)) == not) return 0;
    }
    return 1;
}

void book_set_restart_label(const char *label) { restart_label = label; }

void book_set_back_label(const char *label) { back_label = label; }

void book_set_continue_label(const char *label) { continue_label = label; }

const char *book_node_event(const Book *b, int chapter) {
    if (b->fmt != FMT_CYOA || chapter < 0 || chapter >= b->chapters) return NULL;
    const char *ev = json_str(b->nodes[chapter].node, "event", NULL);
    return ev && *ev ? ev : NULL;
}

int book_event_chapter(const Book *b, const char *event) {
    int c = cyoa_find(b, event);
    return c >= 0 && !strcmp(json_str(b->nodes[c].node, "type", ""), "event") ? c : -1;
}

int book_event_outcome(const Book *b, const char *event) {
    int c = book_event_chapter(b, event);
    const char *o = c >= 0 ? json_str(b->nodes[c].node, "outcome", event) : event;
    return !o ? EVENT_NONE : !strcmp(o, "death") ? EVENT_DEATH : !strcmp(o, "victory") ? EVENT_VICTORY : EVENT_NONE;
}

int book_event_points(const Book *b, const char *event) {
    int c = book_event_chapter(b, event);
    const JsonValue *v = c >= 0 ? json_get(b->nodes[c].node, "points") : NULL;
    if (v && v->type == JSON_NUMBER) return (int)v->num;
    return book_event_outcome(b, event) == EVENT_VICTORY ? 100 : 0;
}

const char *book_event_str(const Book *b, const char *event, const char *key) {
    int c = book_event_chapter(b, event);
    return c >= 0 ? json_str(b->nodes[c].node, key, NULL) : NULL;
}

int book_event_sound(const Book *b, const char *event, uint16_t notes[][3], int max) {
    int c = book_event_chapter(b, event), n = 0;
    const JsonValue *s = c >= 0 ? json_get(b->nodes[c].node, "sound") : NULL;
    for (const JsonValue *e = s && s->type == JSON_ARRAY ? s->child : NULL; e && n < max; e = e->next) {
        const JsonValue *v = e->type == JSON_ARRAY ? e->child : NULL;
        int k = 0;
        uint16_t note[3] = { 0, 0, 0 };
        for (; v && k < 3; v = v->next, k++) note[k] = v->type == JSON_NUMBER && v->num > 0 && v->num < 65536 ? (uint16_t)v->num : 0;
        if (note[0] && note[2]) { memcpy(notes[n], note, sizeof(note)); n++; }
    }
    if (!n && !s && book_event_item_kind(b, event)) n = book_item_sound(book_event_item_kind(b, event) > 0, notes, max);
    return n;
}

int book_item_sound(int gained, uint16_t notes[][3], int max) {
    static const uint16_t up[3][3] = { { 784, 0, 70 }, { 1047, 0, 70 }, { 1568, 0, 160 } };   /* G5 C6 G6 */
    static const uint16_t down[3][3] = { { 523, 0, 90 }, { 392, 0, 90 }, { 262, 196, 260 } }; /* C5 G4, C4 sliding down */
    int n = 0;
    for (; n < 3 && n < max; n++) memcpy(notes[n], gained ? up[n] : down[n], sizeof(up[0]));
    return n;
}

int book_load_reference(Book *b, int chapter, Doc *out) {
    memset(out, 0, sizeof(*out));
    if (!book_special_title(b, chapter)) return 0;
    return cyoa_doc(b, chapter, 1, out);
}

const char *book_node_name(const Book *b, int chapter) {
    return b->fmt == FMT_CYOA && chapter >= 0 && chapter < b->chapters ? b->nodes[chapter].name : NULL;
}

int book_start_chapter(const Book *b) { return b->fmt == FMT_CYOA ? b->start : 0; }

/* ---- common ---- */

Book *book_open(const char *path, const char **err) {
    const char *dummy;
    if (!err) err = &dummy;
    *err = "Unsupported file";
    Book *b = calloc(1, sizeof(Book));
    if (!b) return NULL;
    b->fmt = book_format(path);
    b->path = strdup(path);
    int ok = 0;
    switch (b->fmt) {
    case FMT_EPUB:
        b->epub = epub_open(path);
        if (b->epub) {
            b->chapters = epub_spine_count(b->epub);
            if (epub_title(b->epub)) b->title = strdup(epub_title(b->epub));
            int n;
            const EpubToc *t = epub_toc(b->epub, &n);
            for (int i = 0; i < n; i++) toc_push(b, t[i].title, t[i].spine, t[i].depth);
            ok = b->chapters > 0;
        }
        if (!ok) *err = "Not a readable EPUB";
        break;
    case FMT_TXT: {
        const char *dot = strrchr(path, '.');
        b->markdown = dot && strcasecmp(dot, ".txt");
        TxtScan s = { .b = b, .prev_blank = 1 };
        long size = scan_file(path, txt_chunk, &s);
        if (size >= 0) {
            txt_line(&s, size);
            range_push(b, s.chapter_at, size);
            if (!b->chapters) range_push(b, 0, size > 0 ? size : 1);
            ok = 1;
        }
        break;
    }
    case FMT_HTML: ok = open_markup(b, 0); break;
    case FMT_FB2: ok = open_markup(b, 1); break;
    case FMT_CYOA:
        *err = "Not a valid gamebook";
        ok = open_cyoa(b, err);
        break;
    default: break;
    }
    if (!ok) {
        if (*err == dummy || !strcmp(*err, "Unsupported file")) *err = "Can't read this book";
        book_close(b);
        return NULL;
    }
    if (!b->title || !*b->title) { /* the file name */
        free(b->title);
        const char *slash = strrchr(path, '/');
        b->title = strdup(slash ? slash + 1 : path);
        char *dot = strrchr(b->title, '.');
        if (dot && dot != b->title) *dot = '\0';
    }
    return b;
}

void book_close(Book *b) {
    if (!b) return;
    epub_close(b->epub);
    for (int i = 0; i < b->toc_count; i++) free(b->toc[i].title);
    free(b->toc);
    free(b->ranges);
    free(b->nodes);
    json_free(b->json);
    zip_close(b->zip);
    free(b->title);
    free(b->path);
    free(b);
}

const char *book_title(const Book *b) { return b->title; }

/** @brief FNV-1a 64 of a string after h, then a separator (so "ab"+"c" and "a"+"bc" differ). */
static uint64_t fnv64_str(uint64_t h, const char *s) {
    for (const uint8_t *p = (const uint8_t *)(s ? s : ""); *p; p++) h = (h ^ *p) * 0x100000001b3ull;
    return (h ^ 0x1f) * 0x100000001b3ull;
}

/** @brief SplitMix64's finaliser: every bit of the input moves every bit of the output. */
static uint64_t mix64(uint64_t z) {
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

#define FP_SEED 0xcbf29ce484222325ull

uint64_t book_fingerprint(const Book *b) {
    if (!b || b->fmt != FMT_CYOA) return 0;
    /* the sample: the story pages whose mixed name hashes are lowest, kept sorted by that hash */
    uint64_t best_h[BOOK_SAMPLE];
    int best[BOOK_SAMPLE], n = 0;
    for (int i = 0; i < b->chapters; i++) {
        if (*json_str(b->nodes[i].node, "type", "")) continue; /* special pages and event nodes */
        uint64_t h = mix64(fnv64_str(fnv64_str(FP_SEED, "NekoReader book 1"), b->nodes[i].name));
        int at = n < BOOK_SAMPLE ? n++ : BOOK_SAMPLE;
        if (at == BOOK_SAMPLE && h >= best_h[BOOK_SAMPLE - 1]) continue;
        if (at == BOOK_SAMPLE) at = BOOK_SAMPLE - 1;
        for (; at > 0 && best_h[at - 1] > h; at--) {
            best_h[at] = best_h[at - 1];
            best[at] = best[at - 1];
        }
        best_h[at] = h;
        best[at] = i;
    }
    /* each sampled page: its name, its event and where its choices lead (not its text or labels) */
    uint64_t f = FP_SEED;
    for (int k = 0; k < n; k++) {
        const JsonValue *node = b->nodes[best[k]].node, *choices = json_get(node, "choices");
        f = fnv64_str(f, b->nodes[best[k]].name);
        f = fnv64_str(f, json_str(node, "event", ""));
        for (const JsonValue *c = choices && choices->type == JSON_ARRAY ? choices->child : NULL; c; c = c->next)
            f = fnv64_str(f, json_str(c, "target", ""));
        f = fnv64_str(f, ""); /* the end of its choices */
    }
    return mix64(f);
}

void book_size(const Book *b, int *nodes, int *words) {
    *nodes = *words = 0;
    if (!b || b->fmt != FMT_CYOA) return;
    for (int i = 0; i < b->chapters; i++) {
        if (*json_str(b->nodes[i].node, "type", "")) continue; /* special pages and event nodes */
        ++*nodes;
        int in_word = 0;
        for (const char *p = json_str(b->nodes[i].node, "text", ""); *p; p++) {
            int space = *p == ' ' || *p == '\n' || *p == '\t' || *p == '\r';
            *words += !space && !in_word;
            in_word = !space;
        }
    }
}

uint32_t book_save_check(const char *text, size_t len) {
    static const char salt[] = "NekoReader save 1";
    uint32_t sum = 2166136261u;
    for (size_t i = 0; i < sizeof(salt) - 1; i++) sum = (sum ^ (uint8_t)salt[i]) * 16777619u;
    for (size_t i = 0; i < len; i++) sum = (sum ^ (uint8_t)text[i]) * 16777619u;
    return sum;
}

BookFormat book_fmt(const Book *b) { return b->fmt; }

int book_chapter_count(const Book *b) { return b->chapters; }

const TocItem *book_toc(const Book *b, int *count) {
    *count = b->toc_count;
    return b->toc;
}

char *book_read_image(Book *b, int chapter, const char *src, size_t src_len, size_t max, size_t *len) {
    char href[512];
    snprintf(href, sizeof(href), "%.*s", (int)src_len, src);
    if (!href[0] || href[0] == '#' || !strncmp(href, "data:", 5) || strstr(href, "://")) return NULL;
    if (b->fmt == FMT_EPUB) return epub_read_href(b->epub, chapter, href, max, len);
    if (b->fmt == FMT_CYOA && b->zip) { /* a gamebook package: an entry of the ZIP */
        int i = zip_find(b->zip, href);
        if (i < 0) return NULL;
        return max ? zip_read_prefix(b->zip, i, max, len) : zip_read(b->zip, i, len);
    }
    if (b->fmt != FMT_HTML && b->fmt != FMT_CYOA) return NULL;
    char path[1200]; /* a single HTML file or a plain-JSON gamebook: relative to its folder */
    const char *slash = strrchr(b->path, '/');
    snprintf(path, sizeof(path), "%.*s%s", slash ? (int)(slash - b->path + 1) : 0, b->path, href);
    char *q = strchr(path, '#');
    if (q) *q = '\0';
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > 16L * 1024 * 1024) { fclose(f); return NULL; }
    size_t want = max && (size_t)size > max ? max : (size_t)size;
    char *buf = malloc(want + 1);
    size_t got = buf ? fread(buf, 1, want, f) : 0;
    fclose(f);
    if (!got) { free(buf); return NULL; }
    *len = got;
    return buf;
}

int book_load_chapter(Book *b, int chapter, Doc *out) {
    memset(out, 0, sizeof(*out));
    if (chapter < 0 || chapter >= b->chapters) return 0;
    if (b->fmt == FMT_CYOA) return cyoa_doc(b, chapter, 0, out);
    size_t len = 0;
    char *src = b->fmt == FMT_EPUB ? epub_read_spine(b->epub, chapter, &len)
                                   : read_range(b->path, b->ranges[chapter].start, b->ranges[chapter].end, &len);
    if (!src) return 0;
    int ok = b->fmt == FMT_TXT ? text_to_doc(src, len, b->markdown, out) : markup_to_doc(src, len, b->latin1, out);
    free(src);
    return ok;
}
