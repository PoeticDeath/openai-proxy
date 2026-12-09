#include "json.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */

typedef struct {
    const char *p;
    const char *end;
} jp;

static void skip_ws(jp *s) {
    while (s->p < s->end && isspace((unsigned char)*s->p)) s->p++;
}

static jval *node(jtype t) {
    jval *v = calloc(1, sizeof(jval));
    if (v) v->type = t;
    return v;
}

/* forward */
static jval *jval_parse(jp *s);

static char *parse_string(jp *s) {
    if (*s->p != '"') return NULL;
    s->p++;
    /* growable buffer: worst case input length */
    size_t cap = (size_t)(s->end - s->p) + 1;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    size_t out = 0;
    while (s->p < s->end) {
        char c = *s->p++;
        if (c == '"') { buf[out] = '\0'; return buf; }
        if (c == '\\' && s->p < s->end) {
            char e = *s->p++;
            switch (e) {
                case 'n': buf[out++] = '\n'; break;
                case 't': buf[out++] = '\t'; break;
                case 'r': buf[out++] = '\r'; break;
                case 'b': buf[out++] = '\b'; break;
                case 'f': buf[out++] = '\f'; break;
                case 'u': {
                    /* decode \uXXXX -> UTF-8 */
                    if (s->end - s->p < 4) { free(buf); return NULL; }
                    unsigned cp = 0;
                    for (int i = 0; i < 4; i++) {
                        char h = *s->p++;
                        cp <<= 4;
                        if (h >= '0' && h <= '9')      cp |= (unsigned)(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                        else { free(buf); return NULL; }
                    }
                    if (cp < 0x80) {
                        buf[out++] = (char)cp;
                    } else if (cp < 0x800) {
                        buf[out++] = (char)(0xC0 | (cp >> 6));
                        buf[out++] = (char)(0x80 | (cp & 0x3F));
                    } else {
                        buf[out++] = (char)(0xE0 | (cp >> 12));
                        buf[out++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        buf[out++] = (char)(0x80 | (cp & 0x3F));
                    }
                    break;
                }
                default: buf[out++] = e; break;  /* \" \/ \\ etc. */
            }
        } else {
            buf[out++] = c;
        }
    }
    free(buf);
    return NULL; /* unterminated */
}

static jval *parse_number(jp *s) {
    char *endp = NULL;
    double d = strtod(s->p, &endp);
    if (!endp || endp == s->p) return NULL;
    s->p = endp;
    jval *v = node(J_NUM);
    if (v) v->num = d;
    return v;
}

static jval *parse_array(jp *s) {
    s->p++; /* consume '[' */
    skip_ws(s);
    jval *arr = node(J_ARR);
    if (!arr) return NULL;
    if (s->p < s->end && *s->p == ']') { s->p++; return arr; }
    size_t cap = 0;
    for (;;) {
        jval *child = jval_parse(s);
        if (!child) { jfree(arr); return NULL; }
        if (arr->n == cap) {
            cap = cap ? cap * 2 : 4;
            struct jval **tmp = realloc(arr->items, cap * sizeof(*tmp));
            if (!tmp) { jfree(child); jfree(arr); return NULL; }
            arr->items = tmp;
        }
        arr->items[arr->n++] = child;
        skip_ws(s);
        if (s->p < s->end && *s->p == ',') { s->p++; skip_ws(s); continue; }
        if (s->p < s->end && *s->p == ']') { s->p++; return arr; }
        jfree(arr);
        return NULL;
    }
}

static jval *parse_object(jp *s) {
    s->p++; /* consume '{' */
    skip_ws(s);
    jval *obj = node(J_OBJ);
    if (!obj) return NULL;
    if (s->p < s->end && *s->p == '}') { s->p++; return obj; }
    size_t cap = 0;
    for (;;) {
        skip_ws(s);
        char *key = parse_string(s);
        if (!key) { jfree(obj); return NULL; }
        skip_ws(s);
        if (s->p >= s->end || *s->p != ':') { free(key); jfree(obj); return NULL; }
        s->p++;
        skip_ws(s);
        jval *child = jval_parse(s);
        if (!child) { free(key); jfree(obj); return NULL; }
        if (obj->n == cap) {
            cap = cap ? cap * 2 : 4;
            struct jval **tmp = realloc(obj->items, cap * sizeof(*tmp));
            if (!tmp) { free(key); jfree(child); jfree(obj); return NULL; }
            obj->items = tmp;
            char **tk = realloc(obj->keys, cap * sizeof(*tk));
            if (!tk) { free(key); jfree(child); jfree(obj); return NULL; }
            obj->keys = tk;
        }
        obj->keys[obj->n] = key;
        obj->items[obj->n++] = child;
        skip_ws(s);
        if (s->p < s->end && *s->p == ',') { s->p++; continue; }
        if (s->p < s->end && *s->p == '}') { s->p++; return obj; }
        jfree(obj);
        return NULL;
    }
}

static jval *jval_parse(jp *s) {
    skip_ws(s);
    if (s->p >= s->end) return NULL;
    char c = *s->p;
    if (c == '"') {
        char *str = parse_string(s);
        if (!str) return NULL;
        jval *v = node(J_STR);
        if (!v) { free(str); return NULL; }
        v->str = str;
        return v;
    }
    if (c == '[') return parse_array(s);
    if (c == '{') return parse_object(s);
    if (c == 't' && s->end - s->p >= 4 && memcmp(s->p, "true", 4) == 0) {
        s->p += 4;
        jval *v = node(J_BOOL); if (v) v->num = 1; return v;
    }
    if (c == 'f' && s->end - s->p >= 5 && memcmp(s->p, "false", 5) == 0) {
        s->p += 5;
        jval *v = node(J_BOOL); if (v) v->num = 0; return v;
    }
    if (c == 'n' && s->end - s->p >= 4 && memcmp(s->p, "null", 4) == 0) {
        s->p += 4;
        return node(J_NULL);
    }
    if (c == '-' || (c >= '0' && c <= '9')) return parse_number(s);
    return NULL;
}

/* ------------------------------------------------------------------ */

jval *jparse(const char *text, size_t len) {
    jp s = { text, text + len };
    jval *v = jval_parse(&s);
    if (!v) return NULL;
    skip_ws(&s);
    if (s.p != s.end) { jfree(v); return NULL; } /* trailing garbage */
    return v;
}

void jfree(jval *v) {
    if (!v) return;
    for (size_t i = 0; i < v->n; i++) {
        if (v->keys) free(v->keys[i]);
        jfree(v->items[i]);
    }
    free(v->keys);
    free(v->items);
    free(v->str);
    free(v);
}

const char *jobj_get_str(const jval *obj, const char *key) {
    if (!obj || obj->type != J_OBJ) return NULL;
    for (size_t i = 0; i < obj->n; i++)
        if (obj->keys && strcmp(obj->keys[i], key) == 0 && obj->items[i]->type == J_STR)
            return obj->items[i]->str;
    return NULL;
}

const jval *jobj_get(const jval *obj, const char *key) {
    if (!obj || obj->type != J_OBJ) return NULL;
    for (size_t i = 0; i < obj->n; i++)
        if (obj->keys && strcmp(obj->keys[i], key) == 0)
            return obj->items[i];
    return NULL;
}

/* ------------------------------------------------------------------ */

static void print_str(const char *s) {
    putchar('"');
    for (const char *p = s; *p; p++) {
        switch (*p) {
            case '"':  fputs("\\\"", stdout); break;
            case '\\': fputs("\\\\", stdout); break;
            case '\n': fputs("\\n", stdout);  break;
            case '\t': fputs("\\t", stdout);  break;
            case '\r': fputs("\\r", stdout);  break;
            default:   putchar(*p);           break;
        }
    }
    putchar('"');
}

static void pnode(const jval *v, int depth) {
    if (!v) return;
    switch (v->type) {
        case J_NULL: fputs("null", stdout); break;
        case J_BOOL: fputs(v->num ? "true" : "false", stdout); break;
        case J_NUM:  printf("%g", v->num);  break;
        case J_STR:  print_str(v->str ? v->str : ""); break;
        case J_ARR: {
            if (v->n == 0) { fputs("[]", stdout); break; }
            putchar('[');
            for (size_t i = 0; i < v->n; i++) {
                if (i) putchar(',');
                printf("\n%*s", 2 * (depth + 1), "");
                pnode(v->items[i], depth + 1);
            }
            printf("\n%*s]", 2 * depth, "");
            break;
        }
        case J_OBJ: {
            if (v->n == 0) { fputs("{}", stdout); break; }
            putchar('{');
            for (size_t i = 0; i < v->n; i++) {
                if (i) putchar(',');
                printf("\n%*s", 2 * (depth + 1), "");
                print_str(v->keys[i]);
                fputs(": ", stdout);
                pnode(v->items[i], depth + 1);
            }
            printf("\n%*s}", 2 * depth, "");
            break;
        }
    }
}

void jprint(const jval *v) {
    pnode(v, 0);
    putchar('\n');
}
