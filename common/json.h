/*
 * json.h — minimal JSON parser + writer for install profiles.
 * Part of Lingua. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Design notes:
 *  - DOM parser producing JValue trees (objects, arrays, strings, numbers,
 *    booleans, null).  Good enough for our profile files (a few hundred KB).
 *  - Writer emits compact JSON with an optional pretty mode.
 *  - Strict about trailing commas / bad escapes: a broken profile must fail
 *    loudly, never silently.
 */
#ifndef LINGUA_JSON_H
#define LINGUA_JSON_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    JV_NULL,
    JV_BOOL,
    JV_NUMBER,
    JV_STRING,
    JV_ARRAY,
    JV_OBJECT
} JType;

typedef struct JValue JValue;
struct JValue {
    JType type;
    /* JV_BOOL / JV_NUMBER */
    bool     boolean;
    double   number;
    /* JV_STRING */
    char    *string;
    /* JV_ARRAY / JV_OBJECT */
    JValue **items;      /* array: values; object: values (keys alongside) */
    char   **keys;       /* object only */
    size_t   n;
};

/* Parse a NUL-terminated buffer.  Returns NULL on error and sets *err to a
 * static description (do not free).  On success caller owns the tree. */
JValue *json_parse(const char *text, const char **err);
void    json_free(JValue *v);

/* Build empty values (caller owns) */
JValue *json_new_object(void);
JValue *json_new_array(void);
JValue *json_new_string(const char *s);
JValue *json_new_number(double d);
JValue *json_new_bool(bool b);
JValue *json_new_null(void);

/* Object setters (add or replace key); array push */
void    json_obj_set(JValue *obj, const char *key, JValue *val);
void    json_obj_set_str(JValue *obj, const char *key, const char *s);
void    json_obj_set_num(JValue *obj, const char *key, double d);
void    json_obj_set_bool(JValue *obj, const char *key, bool b);
void    json_arr_push(JValue *arr, JValue *val);

/* Object/array getters (NULL / 0 when missing) */
JValue *json_obj_get(const JValue *obj, const char *key);
const char *json_obj_get_str(const JValue *obj, const char *key, const char *dflt);
double      json_obj_get_num(const JValue *obj, const char *key, double dflt);
bool        json_obj_get_bool(const JValue *obj, const char *key, bool dflt);

/* Serialize (malloc'd string; caller frees).  pretty adds indentation. */
char   *json_write(const JValue *v, bool pretty);

#endif
