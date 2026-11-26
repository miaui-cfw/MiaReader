/**
 * @file json.h
 * @brief A tiny read-only JSON parser (themes and .cyoa gamebooks).
 *
 * The whole document is parsed into one tree of JsonValue nodes allocated
 * from a single arena, so freeing it is one json_free() call.
 */
#ifndef JSON_H
#define JSON_H

#include <stddef.h>

/** JSON value kinds. */
typedef enum { JSON_NULL = 0, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } JsonType;

/** One node. Arrays and objects keep their children as a linked list. */
typedef struct JsonValue {
    JsonType          type;
    char             *key;    /**< Member name when inside an object, else NULL. */
    char             *str;    /**< JSON_STRING: UTF-8, NUL-terminated. */
    double            num;    /**< JSON_NUMBER / JSON_BOOL (0 or 1). */
    struct JsonValue *child;  /**< First element / member. */
    struct JsonValue *next;   /**< Next sibling. */
} JsonValue;

/**
 * @brief Parse a JSON text.
 * @param text NUL-terminated UTF-8 text.
 * @return The root value (free with json_free()), or NULL on a syntax error.
 */
JsonValue *json_parse(const char *text);

/**
 * @brief Read and parse a file.
 * @param path     File path.
 * @param max_size Files larger than this are refused (bytes).
 * @return The root value, or NULL.
 */
JsonValue *json_parse_file(const char *path, size_t max_size);

/** @brief Free a tree returned by json_parse(). NULL is fine. */
void json_free(JsonValue *root);

/**
 * @brief Member of an object by name.
 * @return The member, or NULL when obj is not an object or has no such key.
 */
const JsonValue *json_get(const JsonValue *obj, const char *key);

/**
 * @brief A string member.
 * @return Its text, or fallback when missing or not a string.
 */
const char *json_str(const JsonValue *obj, const char *key, const char *fallback);

#endif /* JSON_H */
