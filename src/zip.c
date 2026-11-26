/**
 * @file zip.c
 * @brief Read-only ZIP (see zip.h): central directory + stored / raw-deflate entries.
 */
#define _POSIX_C_SOURCE 200809L
#include "zip.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zlib.h>


/** One ZIP entry from the central directory. */
typedef struct {
    char    *name;
    uint32_t offset;   /**< Local header offset. */
    uint32_t csize, usize;
    uint16_t method;   /**< 0 stored, 8 deflate. */
} ZipEntry;

struct Zip {
    FILE     *f;
    ZipEntry *entries;
    int       entry_count;
};


/** @brief Little-endian 16/32-bit reads. */
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/**
 * @brief Read the central directory (end record searched in the last 64 KB).
 * @return 1 on success.
 */
static int zip_read_dir(Zip *e) {
    FILE *f = e->f;
    if (fseek(f, 0, SEEK_END)) return 0;
    long size = ftell(f);
    long tail = size < 65557 ? size : 65557;
    uint8_t *buf = malloc((size_t)tail);
    if (!buf) return 0;
    fseek(f, size - tail, SEEK_SET);
    if (fread(buf, 1, (size_t)tail, f) != (size_t)tail) { free(buf); return 0; }
    long eocd = -1;
    for (long i = tail - 22; i >= 0; i--)
        if (le32(buf + i) == 0x06054b50) { eocd = i; break; }
    if (eocd < 0) { free(buf); return 0; }
    int count = le16(buf + eocd + 10);
    uint32_t dir_size = le32(buf + eocd + 12), dir_off = le32(buf + eocd + 16);
    free(buf);
    if (!count || dir_size > 8u * 1024 * 1024) return 0;

    uint8_t *dir = malloc(dir_size);
    if (!dir) return 0;
    fseek(f, (long)dir_off, SEEK_SET);
    if (fread(dir, 1, dir_size, f) != dir_size) { free(dir); return 0; }
    e->entries = calloc((size_t)count, sizeof(ZipEntry));
    if (!e->entries) { free(dir); return 0; }
    uint32_t p = 0;
    for (int i = 0; i < count && p + 46 <= dir_size; i++) {
        const uint8_t *h = dir + p;
        if (le32(h) != 0x02014b50) break;
        uint16_t nlen = le16(h + 28), xlen = le16(h + 30), clen = le16(h + 32);
        if (p + 46 + nlen > dir_size) break;
        ZipEntry *z = &e->entries[e->entry_count++];
        z->method = le16(h + 10);
        z->csize = le32(h + 20);
        z->usize = le32(h + 24);
        z->offset = le32(h + 42);
        z->name = strndup((const char *)h + 46, nlen);
        p += 46u + nlen + xlen + clen;
    }
    free(dir);
    return e->entry_count > 0;
}

/** @brief Entry index by exact name, or -1 (falls back to a case-insensitive match). */
int zip_find(const Zip *e, const char *name) {
    for (int i = 0; i < e->entry_count; i++)
        if (e->entries[i].name && !strcmp(e->entries[i].name, name)) return i;
    for (int i = 0; i < e->entry_count; i++)
        if (e->entries[i].name && !strcasecmp(e->entries[i].name, name)) return i;
    return -1;
}

/**
 * @brief Read and inflate one entry.
 * @return malloc'd NUL-terminated bytes, or NULL.
 */
char *zip_read(Zip *e, int index, size_t *len) {
    if (index < 0 || index >= e->entry_count) return NULL;
    const ZipEntry *z = &e->entries[index];
    if (z->usize > ZIP_MAX_ENTRY || z->csize > ZIP_MAX_ENTRY) return NULL;
    uint8_t lh[30];
    if (fseek(e->f, (long)z->offset, SEEK_SET) || fread(lh, 1, 30, e->f) != 30 || le32(lh) != 0x04034b50) return NULL;
    fseek(e->f, (long)z->offset + 30 + le16(lh + 26) + le16(lh + 28), SEEK_SET);
    uint8_t *comp = malloc(z->csize ? z->csize : 1);
    char *out = malloc((size_t)z->usize + 1);
    if (!comp || !out || fread(comp, 1, z->csize, e->f) != z->csize) { free(comp); free(out); return NULL; }
    int ok = 0;
    if (z->method == 0 && z->csize == z->usize) {
        memcpy(out, comp, z->usize);
        ok = 1;
    } else if (z->method == 8) {
        z_stream s;
        memset(&s, 0, sizeof(s));
        if (inflateInit2(&s, -MAX_WBITS) == Z_OK) {
            s.next_in = comp;
            s.avail_in = z->csize;
            s.next_out = (Bytef *)out;
            s.avail_out = z->usize;
            int r = inflate(&s, Z_FINISH);
            ok = (r == Z_STREAM_END || r == Z_OK) && s.total_out == z->usize;
            inflateEnd(&s);
        }
    }
    free(comp);
    if (!ok) { free(out); return NULL; }
    out[z->usize] = '\0';
    if (len) *len = z->usize;
    return out;
}

char *zip_read_prefix(Zip *e, int index, size_t max, size_t *len) {
    if (index < 0 || index >= e->entry_count) return NULL;
    const ZipEntry *z = &e->entries[index];
    if (z->usize <= max) return zip_read(e, index, len);
    uint8_t lh[30];
    if (fseek(e->f, (long)z->offset, SEEK_SET) || fread(lh, 1, 30, e->f) != 30 || le32(lh) != 0x04034b50) return NULL;
    fseek(e->f, (long)z->offset + 30 + le16(lh + 26) + le16(lh + 28), SEEK_SET);
    /* deflate never needs much more input than output for the first max bytes */
    size_t cin = z->csize < max + 4096 ? z->csize : max + 4096;
    uint8_t *comp = malloc(cin ? cin : 1);
    char *out = malloc(max + 1);
    size_t got = 0;
    if (comp && out && fread(comp, 1, cin, e->f) == cin) {
        if (z->method == 0) {
            got = cin < max ? cin : max;
            memcpy(out, comp, got);
        } else if (z->method == 8) {
            z_stream s;
            memset(&s, 0, sizeof(s));
            if (inflateInit2(&s, -MAX_WBITS) == Z_OK) {
                s.next_in = comp;
                s.avail_in = (uInt)cin;
                s.next_out = (Bytef *)out;
                s.avail_out = (uInt)max;
                inflate(&s, Z_SYNC_FLUSH);
                got = s.total_out;
                inflateEnd(&s);
            }
        }
    }
    free(comp);
    if (!got) { free(out); return NULL; }
    out[got] = '\0';
    if (len) *len = got;
    return out;
}

Zip *zip_open(const char *path) {
    Zip *z = calloc(1, sizeof(Zip));
    if (!z) return NULL;
    z->f = fopen(path, "rb");
    if (!z->f || !zip_read_dir(z)) {
        zip_close(z);
        return NULL;
    }
    return z;
}

void zip_close(Zip *z) {
    if (!z) return;
    if (z->f) fclose(z->f);
    for (int i = 0; i < z->entry_count; i++) free(z->entries[i].name);
    free(z->entries);
    free(z);
}

int zip_count(const Zip *z) { return z->entry_count; }

const char *zip_name(const Zip *z, int index) {
    return index >= 0 && index < z->entry_count ? z->entries[index].name : NULL;
}

uint32_t zip_size(const Zip *z, int index) {
    return index >= 0 && index < z->entry_count ? z->entries[index].usize : 0;
}
