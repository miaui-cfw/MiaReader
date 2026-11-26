/**
 * @file json.c
 * @brief Tiny recursive-descent JSON parser (see json.h).
 */
#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** Arena header: every node and string of a tree lives in one block chain. */
typedef struct Arena {
    struct Arena *next;
    size_t        used, size;
    /* data follows */
} Arena;

/** Parser state. */
typedef struct {
    const char *p;
    Arena      *arena;
    int         depth;
} Parser;

/**
 * @brief Allocate n bytes from the parser's arena (8-byte aligned).
 * @return Zeroed memory, or NULL when out of memory.
 */
static void *arena_alloc(Parser *ps, size_t n) {
    n = (n + 7) & ~(size_t)7;
    Arena *a = ps->arena;
    if (!a || a->used + n > a->size) {
        size_t size = n > 16384 ? n : 16384;
        Arena *b = malloc(sizeof(Arena) + size);
        if (!b) return NULL;
        b->next = a;
        b->used = 0;
        b->size = size;
        ps->arena = a = b;
    }
    void *m = (char *)(a + 1) + a->used;
    a->used += n;
    memset(m, 0, n);
    return m;
}

/** @brief Skip whitespace. */
static void skip_ws(Parser *ps) {
    while (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r') ps->p++;
}

/**
 * @brief Append a code point to a buffer as UTF-8.
 * @return Bytes written (1..4).
 */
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

/** @brief Four hex digits, or -1. */
static int hex4(const char *s) {
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    return v;
}

/**
 * @brief Parse a string literal (ps->p at the opening quote).
 * @return Decoded UTF-8 copy in the arena, or NULL on error.
 */
static char *parse_string(Parser *ps) {
    const char *s = ++ps->p;
    size_t len = 0;
    while (s[len] && s[len] != '"') len += s[len] == '\\' && s[len + 1] ? 2 : 1;
    if (s[len] != '"') return NULL;
    char *out = arena_alloc(ps, len + 1), *o = out; /* escapes only shrink */
    if (!out) return NULL;
    while (*ps->p != '"') {
        char c = *ps->p++;
        if (c != '\\') { *o++ = c; continue; }
        c = *ps->p++;
        switch (c) {
        case 'n': *o++ = '\n'; break;
        case 't': *o++ = '\t'; break;
        case 'r': *o++ = '\r'; break;
        case 'b': *o++ = '\b'; break;
        case 'f': *o++ = '\f'; break;
        case 'u': {
            int cp = hex4(ps->p);
            if (cp < 0) return NULL;
            ps->p += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && ps->p[0] == '\\' && ps->p[1] == 'u') { /* surrogate pair */
                int lo = hex4(ps->p + 2);
                if (lo >= 0xDC00 && lo < 0xE000) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    ps->p += 6;
                }
            }
            o += put_utf8(o, (unsigned)cp);
            break;
        }
        default: *o++ = c; break; /* \" \\ \/ */
        }
    }
    ps->p++;
    *o = '\0';
    return out;
}

static JsonValue *parse_value(Parser *ps);

/**
 * @brief Parse an array or object (ps->p at '[' or '{').
 */
static JsonValue *parse_container(Parser *ps, JsonValue *v, char close) {
    int is_obj = close == '}';
    JsonValue **tail = &v->child;
    ps->p++;
    skip_ws(ps);
    if (*ps->p == close) { ps->p++; return v; }
    for (;;) {
        char *key = NULL;
        if (is_obj) {
            skip_ws(ps);
            if (*ps->p != '"' || !(key = parse_string(ps))) return NULL;
            skip_ws(ps);
            if (*ps->p++ != ':') return NULL;
        }
        JsonValue *c = parse_value(ps);
        if (!c) return NULL;
        c->key = key;
        *tail = c;
        tail = &c->next;
        skip_ws(ps);
        if (*ps->p == ',') { ps->p++; continue; }
        if (*ps->p == close) { ps->p++; return v; }
        return NULL;
    }
}

/**
 * @brief Parse any value.
 * @return The node, or NULL on a syntax error.
 */
static JsonValue *parse_value(Parser *ps) {
    skip_ws(ps);
    if (++ps->depth > 64) return NULL; /* hostile nesting */
    JsonValue *v = arena_alloc(ps, sizeof(JsonValue));
    if (!v) return NULL;
    JsonValue *r = v;
    char c = *ps->p;
    if (c == '{') { v->type = JSON_OBJECT; r = parse_container(ps, v, '}'); }
    else if (c == '[') { v->type = JSON_ARRAY; r = parse_container(ps, v, ']'); }
    else if (c == '"') { v->type = JSON_STRING; if (!(v->str = parse_string(ps))) r = NULL; }
    else if (!strncmp(ps->p, "true", 4)) { v->type = JSON_BOOL; v->num = 1; ps->p += 4; }
    else if (!strncmp(ps->p, "false", 5)) { v->type = JSON_BOOL; ps->p += 5; }
    else if (!strncmp(ps->p, "null", 4)) { v->type = JSON_NULL; ps->p += 4; }
    else if (c == '-' || (c >= '0' && c <= '9')) {
        char *end;
        v->type = JSON_NUMBER;
        v->num = strtod(ps->p, &end);
        ps->p = end;
    } else r = NULL;
    ps->depth--;
    return r;
}

/** @brief Free an arena chain. */
static void arena_free(Arena *a) {
    while (a) {
        Arena *n = a->next;
        free(a);
        a = n;
    }
}

JsonValue *json_parse(const char *text) {
    Parser ps = { text, NULL, 0 };
    /* the first allocation is the root's arena header: keep a pointer to the chain in it */
    Arena **holder = arena_alloc(&ps, sizeof(Arena *));
    JsonValue *root = holder ? parse_value(&ps) : NULL;
    if (root) skip_ws(&ps);
    if (!root || *ps.p) {
        arena_free(ps.arena);
        return NULL;
    }
    /* the root node is never the first allocation, so stash the chain head just before it */
    *holder = ps.arena;
    root->key = (char *)holder; /* the root has no key: reuse the field to reach the arena */
    return root;
}

void json_free(JsonValue *root) {
    if (!root) return;
    arena_free(*(Arena **)root->key);
}

JsonValue *json_parse_file(const char *path, size_t max_size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || (size_t)n > max_size) { fclose(f); return NULL; }
    char *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = '\0';
    const char *t = buf;
    if (got >= 3 && !memcmp(t, "\xEF\xBB\xBF", 3)) t += 3; /* UTF-8 BOM */
    JsonValue *v = json_parse(t);
    free(buf);
    return v;
}

const JsonValue *json_get(const JsonValue *obj, const char *key) {
    if (!obj || obj->type != JSON_OBJECT) return NULL;
    for (const JsonValue *c = obj->child; c; c = c->next)
        if (c->key && !strcmp(c->key, key)) return c;
    return NULL;
}

const char *json_str(const JsonValue *obj, const char *key, const char *fallback) {
    const JsonValue *v = json_get(obj, key);
    return v && v->type == JSON_STRING ? v->str : fallback;
}
