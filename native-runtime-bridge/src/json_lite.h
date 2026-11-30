#ifndef RB_JSON_LITE_H
#define RB_JSON_LITE_H

#include <stddef.h>

#define RB_JSON_MAX_DEPTH 16

typedef enum {
    RB_JSON_NULL = 0,
    RB_JSON_BOOL,
    RB_JSON_NUMBER,
    RB_JSON_STRING,
    RB_JSON_ARRAY,
    RB_JSON_OBJECT
} RbJsonType;

typedef struct RbJsonValue RbJsonValue;

typedef struct {
    char *key;
    RbJsonValue *value;
} RbJsonMember;

struct RbJsonValue {
    RbJsonType type;
    int bool_val;
    double num_val;
    int is_int;
    long long int_val;
    char *str_val;
    size_t count;
    RbJsonValue **items;
    RbJsonMember *members;
};

RbJsonValue *rb_json_parse(const char *text, size_t len, char *error, size_t error_cap);
void rb_json_free(RbJsonValue *val);

const RbJsonValue *rb_json_get(const RbJsonValue *obj, const char *key);
int rb_json_as_int(const RbJsonValue *val, int *out);
int rb_json_as_double(const RbJsonValue *val, double *out);
int rb_json_as_bool(const RbJsonValue *val, int *out);
const char *rb_json_as_string(const RbJsonValue *val);

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int failed;
} RbJsonBuf;

void rb_jbuf_init(RbJsonBuf *buf);
void rb_jbuf_free(RbJsonBuf *buf);
void rb_jbuf_raw(RbJsonBuf *buf, const char *text);
void rb_jbuf_char(RbJsonBuf *buf, char ch);
void rb_jbuf_str(RbJsonBuf *buf, const char *text);
void rb_jbuf_key(RbJsonBuf *buf, const char *key, int need_comma);
void rb_jbuf_int(RbJsonBuf *buf, long long val);
void rb_jbuf_uint(RbJsonBuf *buf, unsigned long long val);
void rb_jbuf_double(RbJsonBuf *buf, double val);
void rb_jbuf_bool(RbJsonBuf *buf, int val);
void rb_jbuf_null(RbJsonBuf *buf);

#endif
