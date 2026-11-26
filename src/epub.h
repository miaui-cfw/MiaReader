/**
 * @file epub.h
 * @brief EPUB container: a minimal ZIP reader (system zlib) plus the OPF
 *        package (metadata, spine) and the table of contents (NCX or EPUB 3 nav).
 *
 * Only the central directory stays in memory; each spine item is inflated
 * when its chapter is opened and freed with it.
 */
#ifndef EPUB_H
#define EPUB_H

#include <stddef.h>

typedef struct Epub Epub;

/** A table-of-contents entry as found in the book. */
typedef struct {
    char *title;
    int   spine;  /**< Spine index the entry points into. */
    int   depth;
} EpubToc;

/**
 * @brief Open an EPUB and read its package.
 * @return NULL when the file is not a readable EPUB.
 */
Epub *epub_open(const char *path);

/** @brief Close it. NULL is fine. */
void epub_close(Epub *e);

/** @brief Title from the metadata, or NULL. */
const char *epub_title(const Epub *e);

/** @brief Number of spine items (chapters). */
int epub_spine_count(const Epub *e);

/** @brief Table of contents (may be empty). */
const EpubToc *epub_toc(const Epub *e, int *count);

/**
 * @brief Inflate one spine item.
 * @param len Out: its size.
 * @return malloc'd bytes (NUL-terminated), or NULL.
 */
char *epub_read_spine(Epub *e, int index, size_t *len);

/**
 * @brief Read a file a spine item links to (a picture), resolved against the
 *        item's own path.
 * @param max At most this many bytes (0 = all).
 * @return malloc'd bytes, or NULL.
 */
char *epub_read_href(Epub *e, int spine, const char *href, size_t max, size_t *len);

#endif /* EPUB_H */
