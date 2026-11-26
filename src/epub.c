/**
 * @file epub.c
 * @brief EPUB reading (see epub.h): the OPF package and the NCX / nav TOC,
 *        over zip.c.
 */
#define _POSIX_C_SOURCE 200809L
#include "epub.h"
#include "book_loader.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "zip.h"

/** An open EPUB. */
struct Epub {
    Zip      *zip;
    char     *title;
    int      *spine;        /**< Entry index of each spine item. */
    int       spine_count;
    EpubToc  *toc;
    int       toc_count, toc_cap;
};

/* ------------------------------------------------------------------ */
/* paths                                                                */
/* ------------------------------------------------------------------ */

/**
 * @brief Resolve an href relative to a base file's folder: URL-decoded, the
 *        "#fragment" dropped, "." and ".." segments folded.
 */
static void resolve(const char *base_file, const char *href, char *out, size_t size) {
    char tmp[1024], dec[512];
    size_t n = 0;
    for (const char *s = href; *s && *s != '#' && n + 1 < sizeof(dec); s++) {
        if (*s == '%' && s[1] && s[2]) {
            char hx[3] = { s[1], s[2], 0 };
            dec[n++] = (char)strtol(hx, NULL, 16);
            s += 2;
        } else dec[n++] = *s;
    }
    dec[n] = '\0';
    const char *slash = strrchr(base_file, '/');
    int dir = slash ? (int)(slash - base_file + 1) : 0;
    if (dec[0] == '/') snprintf(tmp, sizeof(tmp), "%s", dec + 1);
    else snprintf(tmp, sizeof(tmp), "%.*s%s", dir, base_file, dec);
    /* fold the segments */
    char *seg[64];
    int depth = 0;
    for (char *t = strtok(tmp, "/"); t && depth < 64; t = strtok(NULL, "/")) {
        if (!strcmp(t, ".")) continue;
        if (!strcmp(t, "..")) { if (depth) depth--; continue; }
        seg[depth++] = t;
    }
    out[0] = '\0';
    size_t o = 0;
    for (int i = 0; i < depth && o < size; i++)
        o += (size_t)snprintf(out + o, size - o, "%s%s", i ? "/" : "", seg[i]);
}

/* ------------------------------------------------------------------ */
/* package                                                              */
/* ------------------------------------------------------------------ */

/** A manifest item (only while opening). */
typedef struct {
    char id[128];
    char path[512];
    int  nav;  /**< properties="nav" (EPUB 3 TOC). */
    int  ncx;  /**< media-type application/x-dtbncx+xml. */
} Item;

/** @brief Spine index of an entry path, or -1. */
static int spine_of(const Epub *e, const char *path) {
    int idx = zip_find(e->zip, path);
    for (int i = 0; i < e->spine_count && idx >= 0; i++)
        if (e->spine[i] == idx) return i;
    return -1;
}

/** @brief Append a TOC entry (title copied). */
static void toc_add(Epub *e, const char *title, int spine, int depth) {
    if (spine < 0 || !*title) return;
    if (e->toc_count == e->toc_cap) {
        int cap = e->toc_cap ? e->toc_cap * 2 : 64;
        EpubToc *t = realloc(e->toc, (size_t)cap * sizeof(EpubToc));
        if (!t) return;
        e->toc = t;
        e->toc_cap = cap;
    }
    e->toc[e->toc_count++] = (EpubToc){ strdup(title), spine, depth };
}

/**
 * @brief NCX (EPUB 2): every navPoint's navLabel text and content src, nesting kept.
 */
static void parse_ncx(Epub *e, const char *ncx_path, const char *s, size_t len) {
    const char *p = s, *end = s + len, *attrs, *te;
    char name[32], title[256] = "", src[512];
    int depth = -1, in_label = 0;
    const char *label_start = NULL;
    while ((p = xml_next_tag(p, end, name, &attrs, &te))) {
        if (!strcmp(name, "navpoint")) { depth++; title[0] = '\0'; }
        else if (!strcmp(name, "/navpoint")) depth--;
        else if (!strcmp(name, "navlabel")) { in_label = 1; label_start = te + 1; }
        else if (!strcmp(name, "/navlabel") && in_label) {
            xml_text(label_start, (size_t)(p - label_start), title, sizeof(title));
            in_label = 0;
        } else if (!strcmp(name, "content") && depth >= 0 && xml_attr(attrs, te, "src", src, sizeof(src))) {
            char path[1024];
            resolve(ncx_path, src, path, sizeof(path));
            toc_add(e, title, spine_of(e, path), depth);
        }
        p = te + 1;
    }
}

/**
 * @brief EPUB 3 nav document: the links inside <nav epub:type="toc">, nesting from <ol>.
 */
static void parse_nav(Epub *e, const char *nav_path, const char *s, size_t len) {
    const char *p = s, *end = s + len, *attrs, *te, *a_start = NULL;
    char name[32], href[512] = "", type[64];
    int in_toc = 0, nav_depth = 0, depth = -1;
    while ((p = xml_next_tag(p, end, name, &attrs, &te))) {
        if (!strcmp(name, "nav")) {
            nav_depth++;
            if (!in_toc && xml_attr(attrs, te, "type", type, sizeof(type)) && strstr(type, "toc")) in_toc = nav_depth;
        } else if (!strcmp(name, "/nav")) {
            if (in_toc == nav_depth) in_toc = 0;
            nav_depth--;
        } else if (in_toc && !strcmp(name, "ol")) depth++;
        else if (in_toc && !strcmp(name, "/ol")) depth--;
        else if (in_toc && !strcmp(name, "a")) {
            if (!xml_attr(attrs, te, "href", href, sizeof(href))) href[0] = '\0';
            a_start = te + 1;
        } else if (in_toc && !strcmp(name, "/a") && a_start && href[0]) {
            char title[256], path[1024];
            xml_text(a_start, (size_t)(p - a_start), title, sizeof(title));
            resolve(nav_path, href, path, sizeof(path));
            toc_add(e, title, spine_of(e, path), depth < 0 ? 0 : depth);
            a_start = NULL;
        }
        p = te + 1;
    }
}

/**
 * @brief Read the OPF: title, manifest, spine and then the TOC it names.
 * @return 1 when there is at least one spine item.
 */
static int parse_opf(Epub *e, const char *opf_path) {
    size_t len;
    char *opf = zip_read(e->zip, zip_find(e->zip, opf_path), &len);
    if (!opf) return 0;
    const char *p = opf, *end = opf + len, *attrs, *te;
    char name[32], buf[512], toc_id[128] = "";
    Item *items = NULL;
    int n_items = 0, cap = 0, spine_cap = 0;
    while ((p = xml_next_tag(p, end, name, &attrs, &te))) {
        if (!strcmp(name, "title") && !e->title) { /* dc:title */
            const char *close = strstr(te + 1, "</");
            if (close) {
                char t[512];
                xml_text(te + 1, (size_t)(close - te - 1), t, sizeof(t));
                if (*t) e->title = strdup(t);
            }
        } else if (!strcmp(name, "item")) {
            if (n_items == cap) {
                cap = cap ? cap * 2 : 128;
                Item *ni = realloc(items, (size_t)cap * sizeof(Item));
                if (!ni) break;
                items = ni;
            }
            Item *it = &items[n_items];
            memset(it, 0, sizeof(*it));
            char href[512] = "";
            xml_attr(attrs, te, "id", it->id, sizeof(it->id));
            xml_attr(attrs, te, "href", href, sizeof(href));
            resolve(opf_path, href, it->path, sizeof(it->path));
            if (xml_attr(attrs, te, "properties", buf, sizeof(buf)) && strstr(buf, "nav")) it->nav = 1;
            if (xml_attr(attrs, te, "media-type", buf, sizeof(buf)) && strstr(buf, "dtbncx")) it->ncx = 1;
            n_items++;
        } else if (!strcmp(name, "spine")) {
            xml_attr(attrs, te, "toc", toc_id, sizeof(toc_id));
        } else if (!strcmp(name, "itemref") && xml_attr(attrs, te, "idref", buf, sizeof(buf))) {
            for (int i = 0; i < n_items; i++) {
                if (strcmp(items[i].id, buf)) continue;
                int z = zip_find(e->zip, items[i].path);
                if (z < 0) break;
                if (e->spine_count == spine_cap) {
                    spine_cap = spine_cap ? spine_cap * 2 : 64;
                    int *ns = realloc(e->spine, (size_t)spine_cap * sizeof(int));
                    if (!ns) break;
                    e->spine = ns;
                }
                e->spine[e->spine_count++] = z;
                break;
            }
        }
        p = te + 1;
    }
    free(opf);

    /* the TOC: EPUB 3 nav first, then the NCX */
    for (int pass = 0; pass < 2 && !e->toc_count; pass++)
        for (int i = 0; i < n_items; i++) {
            int want = pass == 0 ? items[i].nav : (items[i].ncx || (toc_id[0] && !strcmp(items[i].id, toc_id)));
            if (!want) continue;
            size_t tl;
            char *t = zip_read(e->zip, zip_find(e->zip, items[i].path), &tl);
            if (!t) continue;
            if (pass == 0) parse_nav(e, items[i].path, t, tl);
            else parse_ncx(e, items[i].path, t, tl);
            free(t);
            break;
        }
    free(items);
    return e->spine_count > 0;
}

Epub *epub_open(const char *path) {
    Epub *e = calloc(1, sizeof(Epub));
    if (!e) return NULL;
    e->zip = zip_open(path);
    if (!e->zip) { epub_close(e); return NULL; }
    size_t len;
    char *container = zip_read(e->zip, zip_find(e->zip, "META-INF/container.xml"), &len);
    char opf_path[512] = "";
    if (container) {
        const char *p = container, *end = container + len, *attrs, *te;
        char name[32];
        while ((p = xml_next_tag(p, end, name, &attrs, &te))) {
            if (!strcmp(name, "rootfile") && xml_attr(attrs, te, "full-path", opf_path, sizeof(opf_path))) break;
            p = te + 1;
        }
        free(container);
    }
    if (!opf_path[0]) /* no container: any .opf */
        for (int i = 0; i < zip_count(e->zip); i++) {
            const char *n = zip_name(e->zip, i), *dot = n ? strrchr(n, '.') : NULL;
            if (dot && !strcasecmp(dot, ".opf")) { snprintf(opf_path, sizeof(opf_path), "%s", n); break; }
        }
    if (!opf_path[0] || !parse_opf(e, opf_path)) { epub_close(e); return NULL; }
    return e;
}

void epub_close(Epub *e) {
    if (!e) return;
    zip_close(e->zip);
    for (int i = 0; i < e->toc_count; i++) free(e->toc[i].title);
    free(e->spine);
    free(e->toc);
    free(e->title);
    free(e);
}

const char *epub_title(const Epub *e) { return e->title; }

int epub_spine_count(const Epub *e) { return e->spine_count; }

const EpubToc *epub_toc(const Epub *e, int *count) {
    *count = e->toc_count;
    return e->toc;
}

char *epub_read_href(Epub *e, int spine, const char *href, size_t max, size_t *len) {
    if (spine < 0 || spine >= e->spine_count) return NULL;
    char path[1024];
    resolve(zip_name(e->zip, e->spine[spine]), href, path, sizeof(path));
    int idx = zip_find(e->zip, path);
    if (idx < 0) return NULL;
    return max ? zip_read_prefix(e->zip, idx, max, len) : zip_read(e->zip, idx, len);
}

char *epub_read_spine(Epub *e, int index, size_t *len) {
    if (index < 0 || index >= e->spine_count) return NULL;
    return zip_read(e->zip, e->spine[index], len);
}
