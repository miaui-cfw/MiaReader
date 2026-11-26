/**
 * @file vecart.h
 * @brief Vector pictures for gamebooks ("art" in an eVenture node), drawn the
 *        way 80s adventures drew theirs: a short command string of lines,
 *        shapes and fills on a small canvas, in four colours.
 *
 * Colours are indices, mapped to the reading theme when the page is drawn:
 *   0 paper (nothing drawn: the page shows through), 1 ink (text colour),
 *   2 accent, 3 half (between page and text colours).
 *
 * Commands: a letter, then integers separated by commas or spaces.
 *   C c          ink colour 0..3 for what follows
 *   T p[,b]      fill pattern: 0 solid, 1 = 50 % checker, 2 = 25 % dots;
 *                b = colour of the pattern's gaps (default 0)
 *   M x,y        move the pen
 *   L x,y ...    lines from the pen (the pen follows)
 *   D x,y        a dot
 *   R x,y,w,h    rectangle outline
 *   E x,y,rx,ry  ellipse outline
 *   P x,y ... [/ x,y ...]  filled polygon, even-odd over all its rings ('/'
 *                starts the next ring), pixel centres inside are painted
 *   F x,y        flood fill of the 4-connected area of the seed's colour
 * Fills use the colour and the pattern; lines and dots are solid.
 * Integer arithmetic only: every machine draws the same pixels.
 */
#ifndef VECART_H_INCLUDED
#define VECART_H_INCLUDED

#include <stdint.h>

#define VECART_W 272 /**< Default canvas: 4:3, shown at 2x (544 x 408) in the 560 px text column. */
#define VECART_H 204
#define VECART_MAX 640 /**< Largest canvas side accepted. */

/**
 * @brief Draw a picture.
 * @param cmd Command string.
 * @param w   Canvas width (1..VECART_MAX).
 * @param h   Canvas height (1..VECART_MAX).
 * @param out w x h colour indices, cleared to 0 first.
 * @return 1 on success, 0 when out of memory (unknown commands are skipped).
 */
int vecart_draw(const char *cmd, int w, int h, uint8_t *out);

/**
 * @brief Draw a picture at another size: its coordinates are scaled onto a tw x th
 *        canvas, so it stays sharp at any size (lines stay one pixel wide and the
 *        fill patterns keep their screen-pixel stipple).
 * @param cmd Command string.
 * @param w   Canvas width the commands are written for (1..VECART_MAX).
 * @param h   Canvas height the commands are written for (1..VECART_MAX).
 * @param tw  Drawn width (1..2 * VECART_MAX).
 * @param th  Drawn height (1..2 * VECART_MAX).
 * @param out tw x th colour indices, cleared to 0 first.
 * @return 1 on success, 0 when out of memory or a size is out of range.
 */
int vecart_draw_scaled(const char *cmd, int w, int h, int tw, int th, uint8_t *out);

#endif /* VECART_H_INCLUDED */
