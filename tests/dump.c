/**
 * @file dump.c
 * @brief Host test: open a book and print its title, TOC and chapters as plain
 *        text (block kinds and style switches shown as tags). Also reports the
 *        largest chapter, to keep an eye on memory.
 *
 * Usage: dump <book> [chapter]   (no chapter: a summary of every chapter)
 */
#include "../src/book_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/**
 * @brief Print a Doc with readable markers: [P] [H1] ... for blocks, <i> <b> for styles.
 * @param max Characters to print at most (0 = all).
 */
static void print_doc(const Doc *d, size_t max) {
    static const char *const kinds[] = { "P", "H1", "H2", "CENTER", "QUOTE", "LIST", "RULE", "BLANK", "CHOICE", "IMAGE", "FIGURE" };
    static const char *const styles[] = { "</>", "<i>", "<b>", "<bi>" };
    for (size_t i = 0; i < d->len && (!max || i < max); i++) {
        unsigned char c = (unsigned char)d->text[i];
        if (c >= DOC_BLOCK && c < DOC_BLOCK + BLK_COUNT) printf("\n[%s] ", kinds[c - DOC_BLOCK]);
        else if (c >= DOC_STYLE && c < DOC_STYLE + STYLE_COUNT) fputs(styles[c - DOC_STYLE], stdout);
        else if (c == '\n') fputs("<br>", stdout);
        else putchar(c);
    }
    putchar('\n');
}

/**
 * @brief Entry point.
 */
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: dump <book> [chapter]\n"); return 2; }
    const char *err;
    Book *b = book_open(argv[1], &err);
    if (!b) { printf("FAIL: %s\n", err); return 1; }
    int n;
    const TocItem *toc = book_toc(b, &n);
    printf("title: %s\nchapters: %d\ntoc: %d\n", book_title(b), book_chapter_count(b), n);
    for (int i = 0; i < n && argc < 3; i++) printf("  %*s%s -> %d\n", toc[i].depth * 2, "", toc[i].title, toc[i].chapter);
    if (argc >= 3) {
        Doc d;
        int c = atoi(argv[2]);
        if (!book_load_chapter(b, c, &d)) { printf("chapter %d: FAIL\n", c); book_close(b); return 1; }
        print_doc(&d, 0);
        doc_free(&d);
    } else {
        size_t biggest = 0, total = 0;
        for (int c = 0; c < book_chapter_count(b); c++) {
            Doc d;
            if (!book_load_chapter(b, c, &d)) { printf("chapter %d: FAIL\n", c); continue; }
            total += d.len;
            if (d.len > biggest) biggest = d.len;
            doc_free(&d);
        }
        printf("text: %zu bytes, largest chapter %zu\n", total, biggest);
    }
    book_close(b);
    return 0;
}
