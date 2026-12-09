/* Minimal JSON reader: just enough to load table fixtures. */
#ifndef JSON_H
#define JSON_H

#include <stddef.h>

typedef enum {
    JSON_NULL,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} JsonType;

typedef struct Json Json;
struct Json {
    JsonType type;
    double number;  /* JSON_NUMBER, and 0/1 for JSON_BOOL */
    char *string;   /* JSON_STRING */
    Json **items;   /* JSON_ARRAY elements, JSON_OBJECT values */
    char **keys;    /* JSON_OBJECT keys, parallel to items */
    size_t count;
};

/* Returns NULL and fills err on malformed input. */
Json *json_parse(const char *text, char *err, size_t errlen);
void json_free(Json *value);

/* Member of an object, or NULL when obj is not an object or lacks the key. */
const Json *json_get(const Json *obj, const char *key);

#endif
