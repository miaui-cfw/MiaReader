/**
 * @file zip.h
 * @brief Minimal read-only ZIP access (EPUB and CBZ): the central directory is
 *        kept in memory and one entry at a time is inflated into RAM with the
 *        system zlib. Nothing is ever written to disk.
 */
#ifndef ZIP_H
#define ZIP_H

#include <stddef.h>
#include <stdint.h>

#define ZIP_MAX_ENTRY (16u * 1024 * 1024) /**< Entries larger than this are refused. */

typedef struct Zip Zip;

/** @brief Open an archive and read its central directory. @return NULL if it isn't a ZIP. */
Zip *zip_open(const char *path);

/** @brief Close it. NULL is fine. */
void zip_close(Zip *z);

/** @brief Number of entries. */
int zip_count(const Zip *z);

/** @brief Name of an entry (NULL for an index out of range). */
const char *zip_name(const Zip *z, int index);

/**
 * @brief Inflate only the start of an entry (enough for an image header).
 * @param max At most this many bytes.
 * @return malloc'd bytes (NUL after them), or NULL.
 */
char *zip_read_prefix(Zip *z, int index, size_t max, size_t *len);

/** @brief Uncompressed size of an entry. */
uint32_t zip_size(const Zip *z, int index);

/** @brief Entry index by name (exact, then case-insensitive), or -1. */
int zip_find(const Zip *z, const char *name);

/**
 * @brief Inflate one entry into memory.
 * @param len Out: its size (may be NULL).
 * @return malloc'd bytes with a NUL after them, or NULL.
 */
char *zip_read(Zip *z, int index, size_t *len);

#endif /* ZIP_H */
