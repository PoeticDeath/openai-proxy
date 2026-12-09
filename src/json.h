#ifndef JSON_H
#define JSON_H

#include <stddef.h>

/* Minimal recursive JSON value tree. No external deps. */

typedef enum {
    J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ
} jtype;

typedef struct jval {
    jtype type;
    char *str;        /* for J_STR */
    double num;       /* for J_NUM / J_BOOL */
    struct jval **items;   /* J_ARR: array of children      */
    char **keys;           /* J_OBJ: key per child          */
    size_t n;              /* number of children            */
} jval;

/* Parse a JSON document. Returns NULL on syntax error. Caller frees with jfree. */
jval *jparse(const char *text, size_t len);

/* Free a parsed tree. */
void jfree(jval *v);

/* Pretty-print a tree to stdout (2-space indent). */
void jprint(const jval *v);

/* Convenience: fetch a top-level string field from an object. Returns NULL if absent. */
const char *jobj_get_str(const jval *obj, const char *key);

/* Fetch a top-level field from an object; works for any value type (string,
 * number, bool). Returns NULL if the key is absent. */
const jval *jobj_get(const jval *obj, const char *key);

#endif
