#include "json_lite.h"
#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RB_JSON_MAX_TOKENS 65536u

typedef struct {
    const char *src;
    size_t len;
    size_t pos;
    unsigned nodes;
    char *err;
    size_t err_cap;
} Parser;

static void set_err(Parser *parser, const char *msg)
{
    if (parser->err && parser->err_cap && !parser->err[0]) {
        _snprintf_s(parser->err, parser->err_cap, _TRUNCATE, "%s at byte %u", msg, (unsigned)parser->pos);
    }
}

static void skip_ws(Parser *parser)
{
    while (parser->pos < parser->len) {
        unsigned char ch = (unsigned char)parser->src[parser->pos];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            ++parser->pos;
        } else {
            break;
        }
    }
}

static RbJsonValue *alloc_val(Parser *parser, RbJsonType type)
{
    RbJsonValue *val;
    if (++parser->nodes > RB_JSON_MAX_TOKENS) {
        set_err(parser, "JSON node limit exceeded");
        return NULL;
    }
    val = (RbJsonValue *)calloc(1, sizeof(RbJsonValue));
    if (!val) {
        set_err(parser, "out of memory");
        return NULL;
    }
    val->type = type;
    return val;
}

static int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static int append_utf8(char **out, size_t *len, size_t *cap, unsigned cp)
{
    char tmp[4];
    size_t n = 0;
    if (cp <= 0x7Fu) {
        tmp[n++] = (char)cp;
    } else if (cp <= 0x7FFu) {
        tmp[n++] = (char)(0xC0u | (cp >> 6));
        tmp[n++] = (char)(0x80u | (cp & 0x3Fu));
    } else if (cp <= 0xFFFFu) {
        tmp[n++] = (char)(0xE0u | (cp >> 12));
        tmp[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        tmp[n++] = (char)(0x80u | (cp & 0x3Fu));
    } else if (cp <= 0x10FFFFu) {
        tmp[n++] = (char)(0xF0u | (cp >> 18));
        tmp[n++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        tmp[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        tmp[n++] = (char)(0x80u | (cp & 0x3Fu));
    } else {
        return 0;
    }
    if (*len + n + 1 > *cap) {
        size_t next_cap = (*cap ? *cap * 2 : 64);
        char *grown;
        while (next_cap < *len + n + 1) next_cap *= 2;
        grown = (char *)realloc(*out, next_cap);
        if (!grown) return 0;
        *out = grown;
        *cap = next_cap;
    }
    memcpy(*out + *len, tmp, n);
    *len += n;
    (*out)[*len] = 0;
    return 1;
}

static int parse_hex4(Parser *parser, unsigned *out)
{
    unsigned val = 0;
    int idx;
    if (parser->pos + 4 > parser->len) return 0;
    for (idx = 0; idx < 4; ++idx) {
        int digit = hex_digit(parser->src[parser->pos++]);
        if (digit < 0) return 0;
        val = (val << 4) | (unsigned)digit;
    }
    *out = val;
    return 1;
}

static char *parse_string_raw(Parser *parser)
{
    char *out = NULL;
    size_t len = 0;
    size_t cap = 0;

    if (parser->pos >= parser->len || parser->src[parser->pos] != '"') {
        set_err(parser, "expected string");
        return NULL;
    }
    ++parser->pos;
    out = (char *)calloc(1, 32);
    if (!out) {
        set_err(parser, "out of memory");
        return NULL;
    }
    cap = 32;
    while (parser->pos < parser->len) {
        unsigned char ch = (unsigned char)parser->src[parser->pos++];
        if (ch == '"') return out;
        if (ch < 0x20u) {
            set_err(parser, "unescaped control character in string");
            free(out);
            return NULL;
        }
        if (ch == '\\') {
            unsigned char esc;
            if (parser->pos >= parser->len) {
                set_err(parser, "unterminated escape");
                free(out);
                return NULL;
            }
            esc = (unsigned char)parser->src[parser->pos++];
            switch (esc) {
            case '"': ch = '"'; break;
            case '\\': ch = '\\'; break;
            case '/': ch = '/'; break;
            case 'b': ch = '\b'; break;
            case 'f': ch = '\f'; break;
            case 'n': ch = '\n'; break;
            case 'r': ch = '\r'; break;
            case 't': ch = '\t'; break;
            case 'u': {
                unsigned code = 0;
                if (!parse_hex4(parser, &code)) {
                    set_err(parser, "invalid unicode escape");
                    free(out);
                    return NULL;
                }
                if (code >= 0xD800u && code <= 0xDBFFu) {
                    unsigned low = 0;
                    if (parser->pos + 2 > parser->len ||
                        parser->src[parser->pos] != '\\' ||
                        parser->src[parser->pos + 1] != 'u') {
                        set_err(parser, "missing low surrogate");
                        free(out);
                        return NULL;
                    }
                    parser->pos += 2;
                    if (!parse_hex4(parser, &low) || low < 0xDC00u || low > 0xDFFFu) {
                        set_err(parser, "invalid low surrogate");
                        free(out);
                        return NULL;
                    }
                    code = 0x10000u + (((code - 0xD800u) << 10) | (low - 0xDC00u));
                } else if (code >= 0xDC00u && code <= 0xDFFFu) {
                    set_err(parser, "unexpected low surrogate");
                    free(out);
                    return NULL;
                }
                if (code == 0 || !append_utf8(&out, &len, &cap, code)) {
                    set_err(parser, "invalid unicode codepoint");
                    free(out);
                    return NULL;
                }
                continue;
            }
            default:
                set_err(parser, "invalid escape sequence");
                free(out);
                return NULL;
            }
        }
        if (len + 2 > cap) {
            size_t next_cap = cap * 2;
            char *grown = (char *)realloc(out, next_cap);
            if (!grown) {
                set_err(parser, "out of memory");
                free(out);
                return NULL;
            }
            out = grown;
            cap = next_cap;
        }
        out[len++] = (char)ch;
        out[len] = 0;
    }
    set_err(parser, "unterminated string");
    free(out);
    return NULL;
}

static RbJsonValue *parse_value(Parser *parser, int depth);

static RbJsonValue *parse_array(Parser *parser, int depth)
{
    RbJsonValue *arr;
    size_t cap = 0;
    if (depth >= RB_JSON_MAX_DEPTH) {
        set_err(parser, "maximum nesting depth exceeded");
        return NULL;
    }
    arr = alloc_val(parser, RB_JSON_ARRAY);
    if (!arr) return NULL;
    ++parser->pos;
    skip_ws(parser);
    if (parser->pos < parser->len && parser->src[parser->pos] == ']') {
        ++parser->pos;
        return arr;
    }
    for (;;) {
        RbJsonValue *item;
        skip_ws(parser);
        item = parse_value(parser, depth + 1);
        if (!item) {
            rb_json_free(arr);
            return NULL;
        }
        if (arr->count == cap) {
            size_t next_cap = cap ? cap * 2 : 8;
            RbJsonValue **grown = (RbJsonValue **)realloc(arr->items, next_cap * sizeof(RbJsonValue *));
            if (!grown) {
                rb_json_free(item);
                rb_json_free(arr);
                set_err(parser, "out of memory");
                return NULL;
            }
            arr->items = grown;
            cap = next_cap;
        }
        arr->items[arr->count++] = item;
        skip_ws(parser);
        if (parser->pos < parser->len && parser->src[parser->pos] == ',') {
            ++parser->pos;
            continue;
        }
        if (parser->pos < parser->len && parser->src[parser->pos] == ']') {
            ++parser->pos;
            return arr;
        }
        set_err(parser, "expected ',' or ']' in array");
        rb_json_free(arr);
        return NULL;
    }
}

static RbJsonValue *parse_object(Parser *parser, int depth)
{
    RbJsonValue *obj;
    size_t cap = 0;
    if (depth >= RB_JSON_MAX_DEPTH) {
        set_err(parser, "maximum nesting depth exceeded");
        return NULL;
    }
    obj = alloc_val(parser, RB_JSON_OBJECT);
    if (!obj) return NULL;
    ++parser->pos;
    skip_ws(parser);
    if (parser->pos < parser->len && parser->src[parser->pos] == '}') {
        ++parser->pos;
        return obj;
    }
    for (;;) {
        char *key;
        RbJsonValue *val;
        skip_ws(parser);
        key = parse_string_raw(parser);
        if (!key) {
            rb_json_free(obj);
            return NULL;
        }
        skip_ws(parser);
        if (parser->pos >= parser->len || parser->src[parser->pos] != ':') {
            free(key);
            rb_json_free(obj);
            set_err(parser, "expected ':' after object key");
            return NULL;
        }
        ++parser->pos;
        skip_ws(parser);
        val = parse_value(parser, depth + 1);
        if (!val) {
            free(key);
            rb_json_free(obj);
            return NULL;
        }
        if (obj->count == cap) {
            size_t next_cap = cap ? cap * 2 : 8;
            RbJsonMember *grown = (RbJsonMember *)realloc(obj->members, next_cap * sizeof(RbJsonMember));
            if (!grown) {
                free(key);
                rb_json_free(val);
                rb_json_free(obj);
                set_err(parser, "out of memory");
                return NULL;
            }
            obj->members = grown;
            cap = next_cap;
        }
        obj->members[obj->count].key = key;
        obj->members[obj->count].value = val;
        ++obj->count;
        skip_ws(parser);
        if (parser->pos < parser->len && parser->src[parser->pos] == ',') {
            ++parser->pos;
            continue;
        }
        if (parser->pos < parser->len && parser->src[parser->pos] == '}') {
            ++parser->pos;
            return obj;
        }
        set_err(parser, "expected ',' or '}' in object");
        rb_json_free(obj);
        return NULL;
    }
}

static RbJsonValue *parse_number(Parser *parser)
{
    size_t start = parser->pos;
    int has_frac = 0;
    char tmp[128];
    size_t n;
    char *endptr = NULL;
    RbJsonValue *val;

    if (parser->pos < parser->len && parser->src[parser->pos] == '-') ++parser->pos;
    if (parser->pos >= parser->len || !isdigit((unsigned char)parser->src[parser->pos])) {
        set_err(parser, "invalid number");
        return NULL;
    }
    if (parser->src[parser->pos] == '0') {
        ++parser->pos;
    } else {
        while (parser->pos < parser->len && isdigit((unsigned char)parser->src[parser->pos])) ++parser->pos;
    }
    if (parser->pos < parser->len && parser->src[parser->pos] == '.') {
        has_frac = 1;
        ++parser->pos;
        if (parser->pos >= parser->len || !isdigit((unsigned char)parser->src[parser->pos])) {
            set_err(parser, "invalid fraction in number");
            return NULL;
        }
        while (parser->pos < parser->len && isdigit((unsigned char)parser->src[parser->pos])) ++parser->pos;
    }
    if (parser->pos < parser->len && (parser->src[parser->pos] == 'e' || parser->src[parser->pos] == 'E')) {
        has_frac = 1;
        ++parser->pos;
        if (parser->pos < parser->len && (parser->src[parser->pos] == '+' || parser->src[parser->pos] == '-')) {
            ++parser->pos;
        }
        if (parser->pos >= parser->len || !isdigit((unsigned char)parser->src[parser->pos])) {
            set_err(parser, "invalid exponent in number");
            return NULL;
        }
        while (parser->pos < parser->len && isdigit((unsigned char)parser->src[parser->pos])) ++parser->pos;
    }
    n = parser->pos - start;
    if (n >= sizeof(tmp)) {
        set_err(parser, "number token too long");
        return NULL;
    }
    memcpy(tmp, parser->src + start, n);
    tmp[n] = 0;
    val = alloc_val(parser, RB_JSON_NUMBER);
    if (!val) return NULL;
    val->num_val = strtod(tmp, &endptr);
    if (!endptr || *endptr != 0 || !_finite(val->num_val)) {
        rb_json_free(val);
        set_err(parser, "non-finite or malformed number");
        return NULL;
    }
    if (!has_frac) {
        endptr = NULL;
        val->int_val = _strtoi64(tmp, &endptr, 10);
        if (endptr && *endptr == 0) val->is_int = 1;
    }
    return val;
}

static RbJsonValue *parse_value(Parser *parser, int depth)
{
    char ch;
    skip_ws(parser);
    if (parser->pos >= parser->len) {
        set_err(parser, "unexpected end of input");
        return NULL;
    }
    ch = parser->src[parser->pos];
    if (ch == '{') return parse_object(parser, depth);
    if (ch == '[') return parse_array(parser, depth);
    if (ch == '"') {
        char *text = parse_string_raw(parser);
        RbJsonValue *val;
        if (!text) return NULL;
        val = alloc_val(parser, RB_JSON_STRING);
        if (!val) {
            free(text);
            return NULL;
        }
        val->str_val = text;
        return val;
    }
    if (ch == '-' || isdigit((unsigned char)ch)) return parse_number(parser);
    if (parser->pos + 4 <= parser->len && memcmp(parser->src + parser->pos, "true", 4) == 0) {
        RbJsonValue *val = alloc_val(parser, RB_JSON_BOOL);
        if (val) val->bool_val = 1;
        parser->pos += 4;
        return val;
    }
    if (parser->pos + 5 <= parser->len && memcmp(parser->src + parser->pos, "false", 5) == 0) {
        RbJsonValue *val = alloc_val(parser, RB_JSON_BOOL);
        if (val) val->bool_val = 0;
        parser->pos += 5;
        return val;
    }
    if (parser->pos + 4 <= parser->len && memcmp(parser->src + parser->pos, "null", 4) == 0) {
        RbJsonValue *val = alloc_val(parser, RB_JSON_NULL);
        parser->pos += 4;
        return val;
    }
    set_err(parser, "unexpected token");
    return NULL;
}

RbJsonValue *rb_json_parse(const char *text, size_t len, char *error, size_t error_cap)
{
    Parser parser;
    RbJsonValue *root;

    if (error && error_cap) error[0] = 0;
    if (!text) {
        if (error && error_cap) _snprintf_s(error, error_cap, _TRUNCATE, "null JSON input");
        return NULL;
    }
    memset(&parser, 0, sizeof(parser));
    parser.src = text;
    parser.len = len;
    parser.err = error;
    parser.err_cap = error_cap;
    root = parse_value(&parser, 0);
    if (!root) return NULL;
    skip_ws(&parser);
    if (parser.pos != parser.len) {
        set_err(&parser, "trailing characters after JSON root");
        rb_json_free(root);
        return NULL;
    }
    return root;
}

void rb_json_free(RbJsonValue *val)
{
    size_t idx;
    if (!val) return;
    if (val->type == RB_JSON_STRING) {
        free(val->str_val);
    } else if (val->type == RB_JSON_ARRAY) {
        for (idx = 0; idx < val->count; ++idx) rb_json_free(val->items[idx]);
        free(val->items);
    } else if (val->type == RB_JSON_OBJECT) {
        for (idx = 0; idx < val->count; ++idx) {
            free(val->members[idx].key);
            rb_json_free(val->members[idx].value);
        }
        free(val->members);
    }
    free(val);
}

const RbJsonValue *rb_json_get(const RbJsonValue *obj, const char *key)
{
    size_t idx;
    if (!obj || obj->type != RB_JSON_OBJECT || !key) return NULL;
    for (idx = 0; idx < obj->count; ++idx) {
        if (strcmp(obj->members[idx].key, key) == 0) return obj->members[idx].value;
    }
    return NULL;
}

int rb_json_as_int(const RbJsonValue *val, int *out)
{
    if (!val || val->type != RB_JSON_NUMBER || !val->is_int) return 0;
    if (val->int_val < -2147483647LL - 1LL || val->int_val > 2147483647LL) return 0;
    *out = (int)val->int_val;
    return 1;
}

int rb_json_as_double(const RbJsonValue *val, double *out)
{
    if (!val || val->type != RB_JSON_NUMBER || !_finite(val->num_val)) return 0;
    *out = val->num_val;
    return 1;
}

int rb_json_as_bool(const RbJsonValue *val, int *out)
{
    if (!val || val->type != RB_JSON_BOOL) return 0;
    *out = val->bool_val ? 1 : 0;
    return 1;
}

const char *rb_json_as_string(const RbJsonValue *val)
{
    if (!val || val->type != RB_JSON_STRING) return NULL;
    return val->str_val;
}

static int jbuf_reserve(RbJsonBuf *buf, size_t extra)
{
    size_t needed;
    size_t next_cap;
    char *grown;
    if (buf->failed) return 0;
    needed = buf->len + extra + 1;
    if (needed <= buf->cap) return 1;
    next_cap = buf->cap ? buf->cap : 256;
    while (next_cap < needed) {
        if (next_cap > (4u * 1024u * 1024u)) {
            buf->failed = 1;
            return 0;
        }
        next_cap *= 2;
    }
    grown = (char *)realloc(buf->data, next_cap);
    if (!grown) {
        buf->failed = 1;
        return 0;
    }
    buf->data = grown;
    buf->cap = next_cap;
    return 1;
}

void rb_jbuf_init(RbJsonBuf *buf)
{
    memset(buf, 0, sizeof(*buf));
    if (jbuf_reserve(buf, 1)) buf->data[0] = 0;
}

void rb_jbuf_free(RbJsonBuf *buf)
{
    free(buf->data);
    memset(buf, 0, sizeof(*buf));
}

void rb_jbuf_raw(RbJsonBuf *buf, const char *text)
{
    size_t n = text ? strlen(text) : 0;
    if (!n || !jbuf_reserve(buf, n)) return;
    memcpy(buf->data + buf->len, text, n);
    buf->len += n;
    buf->data[buf->len] = 0;
}

void rb_jbuf_char(RbJsonBuf *buf, char ch)
{
    if (!jbuf_reserve(buf, 1)) return;
    buf->data[buf->len++] = ch;
    buf->data[buf->len] = 0;
}

void rb_jbuf_str(RbJsonBuf *buf, const char *text)
{
    const unsigned char *cursor = (const unsigned char *)(text ? text : "");
    rb_jbuf_char(buf, '"');
    while (*cursor && !buf->failed) {
        unsigned char ch = *cursor++;
        if (ch == '"') rb_jbuf_raw(buf, "\\\"");
        else if (ch == '\\') rb_jbuf_raw(buf, "\\\\");
        else if (ch == '\b') rb_jbuf_raw(buf, "\\b");
        else if (ch == '\f') rb_jbuf_raw(buf, "\\f");
        else if (ch == '\n') rb_jbuf_raw(buf, "\\n");
        else if (ch == '\r') rb_jbuf_raw(buf, "\\r");
        else if (ch == '\t') rb_jbuf_raw(buf, "\\t");
        else if (ch < 0x20u) {
            char esc[8];
            _snprintf_s(esc, sizeof(esc), _TRUNCATE, "\\u%04x", (unsigned)ch);
            rb_jbuf_raw(buf, esc);
        } else {
            rb_jbuf_char(buf, (char)ch);
        }
    }
    rb_jbuf_char(buf, '"');
}

void rb_jbuf_key(RbJsonBuf *buf, const char *key, int need_comma)
{
    if (need_comma) rb_jbuf_char(buf, ',');
    rb_jbuf_str(buf, key);
    rb_jbuf_char(buf, ':');
}

void rb_jbuf_int(RbJsonBuf *buf, long long val)
{
    char tmp[32];
    _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%lld", val);
    rb_jbuf_raw(buf, tmp);
}

void rb_jbuf_uint(RbJsonBuf *buf, unsigned long long val)
{
    char tmp[32];
    _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%llu", val);
    rb_jbuf_raw(buf, tmp);
}

void rb_jbuf_double(RbJsonBuf *buf, double val)
{
    char tmp[64];
    if (!_finite(val)) {
        rb_jbuf_null(buf);
        return;
    }
    _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%.6g", val);
    rb_jbuf_raw(buf, tmp);
}

void rb_jbuf_bool(RbJsonBuf *buf, int val)
{
    rb_jbuf_raw(buf, val ? "true" : "false");
}

void rb_jbuf_null(RbJsonBuf *buf)
{
    rb_jbuf_raw(buf, "null");
}
