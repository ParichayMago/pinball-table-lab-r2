#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 64

typedef struct {
    const char *start;
    const char *p;
    char *err;
    size_t errlen;
    int failed;
} Parser;

static Json *parse_value(Parser *ps, int depth);

static void fail(Parser *ps, const char *what)
{
    if (ps->failed)
        return;
    ps->failed = 1;
    int line = 1, col = 1;
    for (const char *c = ps->start; c < ps->p; c++) {
        if (*c == '\n') {
            line++;
            col = 1;
        } else {
            col++;
        }
    }
    snprintf(ps->err, ps->errlen, "%s at line %d, column %d", what, line, col);
}

static void skip_space(Parser *ps)
{
    while (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r')
        ps->p++;
}

static Json *new_value(JsonType type)
{
    Json *v = calloc(1, sizeof *v);
    if (!v)
        abort();
    v->type = type;
    return v;
}

static void append(Json *parent, char *key, Json *item)
{
    size_t n = parent->count + 1;
    parent->items = realloc(parent->items, n * sizeof *parent->items);
    if (!parent->items)
        abort();
    parent->items[n - 1] = item;
    if (parent->type == JSON_OBJECT) {
        parent->keys = realloc(parent->keys, n * sizeof *parent->keys);
        if (!parent->keys)
            abort();
        parent->keys[n - 1] = key;
    }
    parent->count = n;
}

static int hex4(const char *s, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v |= (unsigned)(c - 'A' + 10);
        else
            return 0;
    }
    *out = v;
    return 1;
}

static size_t put_utf8(char *dst, unsigned cp)
{
    if (cp < 0x80) {
        dst[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        dst[0] = (char)(0xC0 | (cp >> 6));
        dst[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        dst[0] = (char)(0xE0 | (cp >> 12));
        dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    dst[0] = (char)(0xF0 | (cp >> 18));
    dst[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    dst[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    dst[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static char *parse_string(Parser *ps)
{
    if (*ps->p != '"') {
        fail(ps, "expected a string");
        return NULL;
    }
    ps->p++;
    /* Decoded text is never longer than the source. */
    const char *end = ps->p;
    while (*end && *end != '"') {
        if (*end == '\\' && end[1])
            end++;
        end++;
    }
    char *out = malloc((size_t)(end - ps->p) + 1);
    if (!out)
        abort();
    size_t n = 0;
    for (;;) {
        unsigned char c = (unsigned char)*ps->p;
        if (c == '"') {
            ps->p++;
            out[n] = '\0';
            return out;
        }
        if (c < 0x20) {
            fail(ps, c ? "control character in string" : "unterminated string");
            break;
        }
        if (c != '\\') {
            out[n++] = (char)c;
            ps->p++;
            continue;
        }
        ps->p++;
        char e = *ps->p;
        const char *simple = "\"\\/bfnrt";
        const char *found = e ? strchr(simple, e) : NULL;
        if (found) {
            out[n++] = "\"\\/\b\f\n\r\t"[found - simple];
            ps->p++;
        } else if (e == 'u') {
            unsigned cp, low;
            if (!hex4(ps->p + 1, &cp)) {
                fail(ps, "bad \\u escape");
                break;
            }
            ps->p += 5;
            if (cp >= 0xD800 && cp <= 0xDBFF && ps->p[0] == '\\' && ps->p[1] == 'u' &&
                hex4(ps->p + 2, &low) && low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                ps->p += 6;
            }
            n += put_utf8(out + n, cp);
        } else {
            fail(ps, "bad escape in string");
            break;
        }
    }
    free(out);
    return NULL;
}

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static Json *parse_number(Parser *ps)
{
    const char *s = ps->p;
    const char *q = s;
    if (*q == '-')
        q++;
    if (!is_digit(*q)) {
        fail(ps, "unexpected character");
        return NULL;
    }
    if (*q == '0')
        q++;
    else
        while (is_digit(*q))
            q++;
    if (*q == '.') {
        q++;
        if (!is_digit(*q)) {
            ps->p = q;
            fail(ps, "bad number");
            return NULL;
        }
        while (is_digit(*q))
            q++;
    }
    if (*q == 'e' || *q == 'E') {
        q++;
        if (*q == '+' || *q == '-')
            q++;
        if (!is_digit(*q)) {
            ps->p = q;
            fail(ps, "bad number");
            return NULL;
        }
        while (is_digit(*q))
            q++;
    }
    Json *v = new_value(JSON_NUMBER);
    v->number = strtod(s, NULL);
    ps->p = q;
    return v;
}

static Json *parse_literal(Parser *ps, const char *word, JsonType type, double number)
{
    size_t len = strlen(word);
    if (strncmp(ps->p, word, len) != 0) {
        fail(ps, "unexpected character");
        return NULL;
    }
    ps->p += len;
    Json *v = new_value(type);
    v->number = number;
    return v;
}

static Json *parse_container(Parser *ps, int depth)
{
    int is_object = *ps->p == '{';
    char close = is_object ? '}' : ']';
    Json *v = new_value(is_object ? JSON_OBJECT : JSON_ARRAY);
    ps->p++;
    skip_space(ps);
    if (*ps->p == close) {
        ps->p++;
        return v;
    }
    for (;;) {
        char *key = NULL;
        skip_space(ps);
        if (is_object) {
            key = parse_string(ps);
            if (!key)
                break;
            skip_space(ps);
            if (*ps->p != ':') {
                free(key);
                fail(ps, "expected ':'");
                break;
            }
            ps->p++;
        }
        Json *item = parse_value(ps, depth + 1);
        if (!item) {
            free(key);
            break;
        }
        append(v, key, item);
        skip_space(ps);
        if (*ps->p == ',') {
            ps->p++;
            continue;
        }
        if (*ps->p == close) {
            ps->p++;
            return v;
        }
        fail(ps, is_object ? "expected ',' or '}'" : "expected ',' or ']'");
        break;
    }
    json_free(v);
    return NULL;
}

static Json *parse_value(Parser *ps, int depth)
{
    if (depth > MAX_DEPTH) {
        fail(ps, "nesting too deep");
        return NULL;
    }
    skip_space(ps);
    switch (*ps->p) {
    case '{':
    case '[':
        return parse_container(ps, depth);
    case '"': {
        char *s = parse_string(ps);
        if (!s)
            return NULL;
        Json *v = new_value(JSON_STRING);
        v->string = s;
        return v;
    }
    case 't':
        return parse_literal(ps, "true", JSON_BOOL, 1);
    case 'f':
        return parse_literal(ps, "false", JSON_BOOL, 0);
    case 'n':
        return parse_literal(ps, "null", JSON_NULL, 0);
    case '\0':
        fail(ps, "unexpected end of input");
        return NULL;
    default:
        return parse_number(ps);
    }
}

Json *json_parse(const char *text, char *err, size_t errlen)
{
    Parser ps = {text, text, err, errlen, 0};
    Json *v = parse_value(&ps, 0);
    if (!v)
        return NULL;
    skip_space(&ps);
    if (*ps.p) {
        fail(&ps, "unexpected text after the document");
        json_free(v);
        return NULL;
    }
    return v;
}

void json_free(Json *v)
{
    if (!v)
        return;
    for (size_t i = 0; i < v->count; i++) {
        json_free(v->items[i]);
        if (v->keys)
            free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v->string);
    free(v);
}

const Json *json_get(const Json *obj, const char *key)
{
    if (!obj || obj->type != JSON_OBJECT)
        return NULL;
    for (size_t i = 0; i < obj->count; i++)
        if (strcmp(obj->keys[i], key) == 0)
            return obj->items[i];
    return NULL;
}
