/**
 * @file events.c
 * @brief Built-in gamebook events (see events.h).
 */
#include "events.h"

#include <stdlib.h>
#include <string.h>

#include "book_loader.h"

/** A built-in picture: its outcome and command string in chunks (NULL-terminated); EVENT_ART_W x EVENT_ART_H. */
typedef struct {
    int                outcome;
    const char *const *chunks;
} BuiltinArt;

/** Every built-in picture, in event_art.h's order. */
static const BuiltinArt builtin[] = {
#include "event_art.h"
};

#define BUILTIN_COUNT ((int)(sizeof(builtin) / sizeof(builtin[0])))

/** @brief A picture's chunks joined into one string, once (kept for the program's life). */
static const char *joined(const char *const *chunks, char **cache) {
    if (*cache) return *cache;
    size_t len = 0;
    for (int i = 0; chunks[i]; i++) len += strlen(chunks[i]);
    char *s = malloc(len + 1);
    if (!s) return NULL;
    s[0] = '\0';
    for (int i = 0; chunks[i]; i++) strcat(s, chunks[i]);
    return *cache = s;
}

int event_builtin_count(int outcome) {
    int n = 0;
    for (int i = 0; i < BUILTIN_COUNT; i++) n += builtin[i].outcome == outcome;
    return n;
}

const char *event_builtin_art(int outcome, int pick, int *w, int *h) {
    static char *cache[BUILTIN_COUNT];
    for (int i = 0; i < BUILTIN_COUNT; i++) {
        if (builtin[i].outcome != outcome || pick-- > 0) continue;
        *w = EVENT_ART_W;
        *h = EVENT_ART_H;
        return joined(builtin[i].chunks, &cache[i]);
    }
    return NULL;
}
