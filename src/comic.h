/**
 * @file comic.h
 * @brief CBZ comics: the archive's images in natural order ("page2" before
 *        "page10"), decoded one page at a time, scaled down to what the fit
 *        mode needs and converted to dithered RGB565.
 *
 * Memory: only the current page exists, as a 16-bit buffer the caller uploads
 * and frees at once. Nothing is decompressed up front and nothing touches the
 * disk. JPEG pages are decoded straight at a reduced size when turbojpeg is
 * available (the device), everything else through SDL2_image.
 */
#ifndef COMIC_H
#define COMIC_H

#include <stddef.h>
#include <stdint.h>

/** Fit modes. */
typedef enum { FIT_SCREEN = 0, FIT_WIDTH, FIT_ZOOM, FIT_COUNT } ComicFit;

typedef struct Comic Comic;

/** A decoded page. */
typedef struct {
    uint16_t *px;     /**< bw x bh RGB565 pixels (free()). */
    int       bw, bh; /**< Stored size. */
    int       dw, dh; /**< Size on screen (larger than stored when the GPU scales up). */
} ComicPage;

/**
 * @brief Open a .cbz and index its images.
 * @return NULL when it isn't a ZIP or has no images.
 */
Comic *comic_open(const char *path);

/** @brief Close it. NULL is fine. */
void comic_close(Comic *c);

/** @brief Number of pages. */
int comic_pages(const Comic *c);

/**
 * @brief Decode one page for a fit mode on a screen.
 * @param out Filled on success (out->px must be freed by the caller).
 * @return 1 on success.
 */
int comic_load(Comic *c, int page, ComicFit fit, int screen_w, int screen_h, ComicPage *out);

/* ---- pictures in books (the same decoder) ---- */

/**
 * @brief A picture's size from its header only (JPEG, PNG, GIF, BMP, WebP).
 * @param data The first bytes of the file (64 KB is plenty).
 * @return 1 when found.
 */
int image_size(const uint8_t *data, size_t len, int *w, int *h);

/**
 * @brief Decode a picture to fit a box (never scaled up), as dithered RGB565.
 * @param out Filled on success (out->px must be freed; bw x bh is its size).
 * @return 1 on success.
 */
int image_decode(const uint8_t *data, size_t len, int box_w, int box_h, ComicPage *out);

#endif /* COMIC_H */
