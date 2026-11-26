/**
 * @file vecart.c
 * @brief Vector pictures for gamebooks (see vecart.h).
 */
#include "vecart.h"

#include <stdlib.h>
#include <string.h>

/** Drawing state. */
typedef struct {
    uint8_t *px;
    int      w, h;
    int      color;    /**< Ink 0..3. */
    int      pat, gap; /**< Fill pattern and the colour of its gaps. */
    int      pen_x, pen_y;
    int      sw, sh;   /**< Canvas size the commands are written for (w x h when drawn unscaled). */
} Canvas;

/** @brief floor(a / b) for b > 0. */
static long long floor_div(long long a, long long b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

/** @brief A command X coordinate on the drawn canvas (rounded to the nearest pixel corner). */
static int scale_x(const Canvas *c, int x) { return (int)floor_div(2LL * x * c->w + c->sw, 2LL * c->sw); }

/** @brief A command Y coordinate on the drawn canvas. */
static int scale_y(const Canvas *c, int y) { return (int)floor_div(2LL * y * c->h + c->sh, 2LL * c->sh); }

/** @brief Paint one pixel (clipped). */
static void plot(Canvas *c, int x, int y, int col) {
    if (x >= 0 && y >= 0 && x < c->w && y < c->h) c->px[y * c->w + x] = (uint8_t)col;
}

/** @brief The fill colour of a pixel under the current pattern. */
static int fill_color(const Canvas *c, int x, int y) {
    int on = c->pat == 1 ? !((x ^ y) & 1) : c->pat == 2 ? !(x & 1) && !(y & 1) : 1;
    return on ? c->color : c->gap;
}

/** @brief Bresenham line, both ends included. */
static void line(Canvas *c, int x0, int y0, int x1, int y1) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        plot(c, x0, y0, c->color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/** @brief The four symmetric points of an ellipse. */
static void plot4(Canvas *c, int xc, int yc, long long x, long long y) {
    plot(c, xc + (int)x, yc + (int)y, c->color);
    plot(c, xc - (int)x, yc + (int)y, c->color);
    plot(c, xc + (int)x, yc - (int)y, c->color);
    plot(c, xc - (int)x, yc - (int)y, c->color);
}

/** @brief Midpoint ellipse outline. */
static void ellipse(Canvas *c, int xc, int yc, int rx, int ry) {
    if (rx < 0 || ry < 0) return;
    if (!rx || !ry) { line(c, xc - rx, yc - ry, xc + rx, yc + ry); return; }
    long long rx2 = (long long)rx * rx, ry2 = (long long)ry * ry, x = 0, y = ry;
    long long px = 0, py = 2 * rx2 * y, p = ry2 - rx2 * ry + rx2 / 4;
    plot4(c, xc, yc, x, y);
    while (px < py) { /* region 1: slope above -1 */
        x++;
        px += 2 * ry2;
        if (p < 0) p += ry2 + px;
        else { y--; py -= 2 * rx2; p += ry2 + px - py; }
        plot4(c, xc, yc, x, y);
    }
    p = ry2 * (2 * x + 1) * (2 * x + 1) / 4 + rx2 * (y - 1) * (y - 1) - rx2 * ry2;
    while (y > 0) { /* region 2 */
        y--;
        py -= 2 * rx2;
        if (p > 0) p += rx2 - py;
        else { x++; px += 2 * ry2; p += rx2 - py + px; }
        plot4(c, xc, yc, x, y);
    }
}

/** @brief ceil(a / b) for b > 0. */
static long long ceil_div(long long a, long long b) { return a >= 0 ? (a + b - 1) / b : -((-a) / b); }

/** @brief qsort comparator for ints. */
static int int_cmp(const void *a, const void *b) {
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

/**
 * @brief Even-odd fill of a polygon with several rings: a pixel is painted when
 *        its centre is inside (coordinates are pixel corners, so a polygon that
 *        follows pixel edges paints exactly those pixels).
 * @param xy     n points (x, y pairs).
 * @param starts Index of each ring's first point, plus n at the end.
 * @return 0 when out of memory.
 */
static int polygon(Canvas *c, const int *xy, int n, const int *starts, int rings) {
    if (n < 3) return 1;
    int ymin = c->h, ymax = -1;
    for (int i = 0; i < n; i++) {
        if (xy[2 * i + 1] < ymin) ymin = xy[2 * i + 1];
        if (xy[2 * i + 1] > ymax) ymax = xy[2 * i + 1];
    }
    if (ymin < 0) ymin = 0;
    if (ymax > c->h) ymax = c->h;
    int *xs = malloc((size_t)n * sizeof(int));
    if (!xs) return 0;
    for (int y = ymin; y < ymax; y++) {
        long long yc2 = 2LL * y + 1; /* the row's centre, in half pixels */
        int k = 0;
        for (int r = 0; r < rings; r++) {
            int s = starts[r], e = starts[r + 1];
            for (int i = s; i < e; i++) {
                int j = i + 1 < e ? i + 1 : s;
                long long y0 = 2LL * xy[2 * i + 1], y1 = 2LL * xy[2 * j + 1];
                if ((y0 <= yc2) == (y1 <= yc2)) continue; /* odd yc2 never equals an even y */
                long long x0 = xy[2 * i], x1 = xy[2 * j], den = y1 - y0;
                long long num = 2 * x0 * den + (yc2 - y0) * (2 * x1 - 2 * x0); /* crossing X = num / den (half px) */
                if (den < 0) { num = -num; den = -den; }
                xs[k++] = (int)ceil_div(num - den, 2 * den); /* first pixel whose centre is at or past X */
            }
        }
        qsort(xs, (size_t)k, sizeof(int), int_cmp);
        for (int i = 0; i + 1 < k; i += 2) {
            int a = xs[i] < 0 ? 0 : xs[i], b = xs[i + 1] > c->w ? c->w : xs[i + 1];
            for (int x = a; x < b; x++) c->px[y * c->w + x] = (uint8_t)fill_color(c, x, y);
        }
    }
    free(xs);
    return 1;
}

/** @brief Flood fill of the 4-connected area that has the seed's colour. @return 0 when out of memory. */
static int flood(Canvas *c, int sx, int sy) {
    if (sx < 0 || sy < 0 || sx >= c->w || sy >= c->h) return 1;
    size_t size = (size_t)c->w * (size_t)c->h, cap = 1024, top = 0;
    uint8_t target = c->px[sy * c->w + sx];
    uint8_t *seen = calloc(size, 1);
    int *stack = malloc(cap * sizeof(int));
    if (!seen || !stack) { free(seen); free(stack); return 0; }
    stack[top++] = sy * c->w + sx;
    while (top) {
        int i = stack[--top];
        if (seen[i] || c->px[i] != target) continue;
        seen[i] = 1;
        int x = i % c->w, y = i / c->w;
        c->px[i] = (uint8_t)fill_color(c, x, y);
        int next[4] = { x > 0 ? i - 1 : -1, x + 1 < c->w ? i + 1 : -1, y > 0 ? i - c->w : -1,
                        y + 1 < c->h ? i + c->w : -1 };
        for (int k = 0; k < 4; k++) {
            if (next[k] < 0 || seen[next[k]]) continue;
            if (top == cap) {
                int *ns = realloc(stack, cap * 2 * sizeof(int));
                if (!ns) { free(seen); free(stack); return 0; }
                stack = ns;
                cap *= 2;
            }
            stack[top++] = next[k];
        }
    }
    free(seen);
    free(stack);
    return 1;
}

int vecart_draw(const char *cmd, int w, int h, uint8_t *out) { return vecart_draw_scaled(cmd, w, h, w, h, out); }

int vecart_draw_scaled(const char *cmd, int w, int h, int tw, int th, uint8_t *out) {
    if (w < 1 || h < 1 || w > VECART_MAX || h > VECART_MAX) return 0;
    if (tw < 1 || th < 1 || tw > 2 * VECART_MAX || th > 2 * VECART_MAX) return 0;
    Canvas c = { out, tw, th, 1, 0, 0, 0, 0, w, h };
    int scaled = tw != w || th != h;
    memset(out, 0, (size_t)tw * (size_t)th);
    size_t cap = 256;
    int *v = malloc(cap * sizeof(int)), *starts = malloc(cap * sizeof(int));
    int ok = v && starts;
    const char *p = cmd ? cmd : "";
    while (ok && *p) {
        char op = *p++;
        if (!((op >= 'A' && op <= 'Z') || (op >= 'a' && op <= 'z'))) continue;
        size_t n = 0, rings = 0;
        starts[rings++] = 0;
        for (;;) { /* the command's integers ('/' starts a polygon ring) */
            while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (*p == '/') {
                p++;
                if (n % 2 == 0 && (size_t)starts[rings - 1] < n / 2 && rings < cap) starts[rings++] = (int)(n / 2);
                continue;
            }
            if (!(*p == '-' || (*p >= '0' && *p <= '9'))) break;
            char *end;
            long x = strtol(p, &end, 10);
            p = end;
            if (n == cap) {
                int *nv = realloc(v, cap * 2 * sizeof(int)), *ns = nv ? realloc(starts, cap * 2 * sizeof(int)) : NULL;
                if (nv) v = nv;
                if (ns) starts = ns;
                if (!nv || !ns) { ok = 0; break; }
                cap *= 2;
            }
            v[n++] = x < -32768 ? -32768 : x > 32767 ? 32767 : (int)x;
        }
        if (!ok) break;
        if (scaled) { /* the command's coordinates onto the drawn canvas; sizes are ends minus starts */
            if (op == 'R' && n >= 4) {
                int x0 = scale_x(&c, v[0]), y0 = scale_y(&c, v[1]);
                v[2] = scale_x(&c, v[0] + v[2]) - x0;
                v[3] = scale_y(&c, v[1] + v[3]) - y0;
                v[0] = x0;
                v[1] = y0;
            } else if (op == 'E' && n >= 4) {
                v[0] = scale_x(&c, v[0]);
                v[1] = scale_y(&c, v[1]);
                v[2] = (int)(((long long)v[2] * tw + w / 2) / w);
                v[3] = (int)(((long long)v[3] * th + h / 2) / h);
            } else if (op == 'M' || op == 'L' || op == 'D' || op == 'P' || op == 'F') {
                for (size_t i = 0; i + 1 < n; i += 2) {
                    v[i] = scale_x(&c, v[i]);
                    v[i + 1] = scale_y(&c, v[i + 1]);
                }
            }
        }
        switch (op) {
        case 'C': if (n >= 1) c.color = v[0] & 3; break;
        case 'T':
            if (n >= 1) c.pat = v[0] >= 0 && v[0] <= 2 ? v[0] : 0;
            c.gap = n >= 2 ? v[1] & 3 : 0;
            break;
        case 'M': if (n >= 2) { c.pen_x = v[0]; c.pen_y = v[1]; } break;
        case 'L':
            for (size_t i = 0; i + 1 < n; i += 2) {
                line(&c, c.pen_x, c.pen_y, v[i], v[i + 1]);
                c.pen_x = v[i];
                c.pen_y = v[i + 1];
            }
            break;
        case 'D': for (size_t i = 0; i + 1 < n; i += 2) plot(&c, v[i], v[i + 1], c.color); break;
        case 'R':
            if (n >= 4 && v[2] > 0 && v[3] > 0) {
                int x0 = v[0], y0 = v[1], x1 = v[0] + v[2] - 1, y1 = v[1] + v[3] - 1;
                line(&c, x0, y0, x1, y0);
                line(&c, x1, y0, x1, y1);
                line(&c, x1, y1, x0, y1);
                line(&c, x0, y1, x0, y0);
            }
            break;
        case 'E': if (n >= 4) ellipse(&c, v[0], v[1], v[2], v[3]); break;
        case 'P':
            starts[rings] = (int)(n / 2);
            ok = polygon(&c, v, (int)(n / 2), starts, (int)rings);
            break;
        case 'F': if (n >= 2) ok = flood(&c, v[0], v[1]); break;
        default: break;
        }
    }
    free(v);
    free(starts);
    return ok;
}
