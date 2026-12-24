#include "json.h"
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *s;
    size_t len;
    size_t pos;
    int depth;
    char *err;
} Parser;

static void set_err(Parser *p, const char *msg) {
    if (!p->err) p->err = xstrdup(msg);
}

static void skip_ws(Parser *p) {
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') p->pos++;
        else break;
    }
}

static JVal *new_val(JsonType t) {
    JVal *v = xcalloc(1, sizeof(JVal));
    v->type = t;
    return v;
}

static JVal *parse_value(Parser *p);

static char *parse_string_raw(Parser *p, size_t *out_len) {
    if (p->pos >= p->len || p->s[p->pos] != '"') {
        set_err(p, "expected string");
        return NULL;
    }
    p->pos++;
    Buf out;
    buf_init(&out);
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->s[p->pos++];
        if (c == '"') {
            *out_len = out.len;
            return buf_detach(&out);
        }
        if (c == '\\') {
            if (p->pos >= p->len) break;
            char e = p->s[p->pos++];
            switch (e) {
                case '"': buf_putc(&out, '"'); break;
                case '\\': buf_putc(&out, '\\'); break;
                case '/': buf_putc(&out, '/'); break;
                case 'b': buf_putc(&out, '\b'); break;
                case 'f': buf_putc(&out, '\f'); break;
                case 'n': buf_putc(&out, '\n'); break;
                case 'r': buf_putc(&out, '\r'); break;
                case 't': buf_putc(&out, '\t'); break;
                case 'u': {
                    if (p->pos + 4 > p->len) {
                        set_err(p, "bad unicode escape");
                        buf_free(&out);
                        return NULL;
                    }
                    int cp = 0;
                    for (int i = 0; i < 4; i++) {
                        char h = p->s[p->pos + i];
                        int d;
                        if (h >= '0' && h <= '9') d = h - '0';
                        else if (h >= 'a' && h <= 'f') d = h - 'a' + 10;
                        else if (h >= 'A' && h <= 'F') d = h - 'A' + 10;
                        else d = -1;
                        if (d < 0) {
                            set_err(p, "bad unicode escape");
                            buf_free(&out);
                            return NULL;
                        }
                        cp = (cp << 4) | d;
                    }
                    p->pos += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p->pos + 6 <= p->len &&
                        p->s[p->pos] == '\\' && p->s[p->pos + 1] == 'u') {
                        int lo = 0;
                        int ok = 1;
                        for (int i = 0; i < 4; i++) {
                            char h = p->s[p->pos + 2 + i];
                            int d;
                            if (h >= '0' && h <= '9') d = h - '0';
                            else if (h >= 'a' && h <= 'f') d = h - 'a' + 10;
                            else if (h >= 'A' && h <= 'F') d = h - 'A' + 10;
                            else { ok = 0; break; }
                            lo = (lo << 4) | d;
                        }
                        if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p->pos += 6;
                        }
                    }
                    char enc[4];
                    int n = utf8_encode(cp, enc);
                    buf_putn(&out, enc, (size_t)n);
                    break;
                }
                default:
                    set_err(p, "bad escape");
                    buf_free(&out);
                    return NULL;
            }
        } else {
            buf_putc(&out, (char)c);
        }
    }
    set_err(p, "unterminated string");
    buf_free(&out);
    return NULL;
}

static JVal *parse_number(Parser *p) {
    size_t start = p->pos;
    if (p->pos < p->len && (p->s[p->pos] == '-' || p->s[p->pos] == '+')) p->pos++;
    while (p->pos < p->len && (isdigit((unsigned char)p->s[p->pos]) || p->s[p->pos] == '.' ||
                               p->s[p->pos] == 'e' || p->s[p->pos] == 'E' ||
                               p->s[p->pos] == '+' || p->s[p->pos] == '-')) {
        /* exponent sign is only valid after e/E; be permissive */
        p->pos++;
    }
    size_t n = p->pos - start;
    if (n == 0 || n >= 64) {
        set_err(p, "bad number");
        return NULL;
    }
    char tmp[64];
    memcpy(tmp, p->s + start, n);
    tmp[n] = '\0';
    char *end = NULL;
    double d = strtod(tmp, &end);
    if (end == tmp) {
        set_err(p, "bad number");
        return NULL;
    }
    JVal *v = new_val(JSON_NUM);
    v->u.num.d = d;
    v->u.num.is_int = 0;
    if (!strpbrk(tmp, ".eE")) {
        errno = 0;
        char *iend = NULL;
        long long iv = strtoll(tmp, &iend, 10);
        if (errno == 0 && iend && *iend == '\0') {
            v->u.num.is_int = 1;
            v->u.num.i = iv;
        }
    }
    return v;
}

static JVal *parse_value(Parser *p) {
    skip_ws(p);
    if (p->pos >= p->len) {
        set_err(p, "unexpected end");
        return NULL;
    }
    if (++p->depth > 64) {
        set_err(p, "too deep");
        return NULL;
    }
    JVal *result = NULL;
    char c = p->s[p->pos];
    if (c == '{') {
        p->pos++;
        JVal *obj = new_val(JSON_OBJ);
        skip_ws(p);
        if (p->pos < p->len && p->s[p->pos] == '}') {
            p->pos++;
            result = obj;
        } else {
            size_t cap = 0;
            for (;;) {
                skip_ws(p);
                size_t klen = 0;
                char *key = parse_string_raw(p, &klen);
                if (!key) {
                    json_free(obj);
                    goto done;
                }
                skip_ws(p);
                if (p->pos >= p->len || p->s[p->pos] != ':') {
                    set_err(p, "expected ':'");
                    free(key);
                    json_free(obj);
                    goto done;
                }
                p->pos++;
                JVal *val = parse_value(p);
                if (!val) {
                    free(key);
                    json_free(obj);
                    goto done;
                }
                if (obj->u.obj.n == cap) {
                    cap = cap ? cap * 2 : 8;
                    obj->u.obj.members = xrealloc(obj->u.obj.members, cap * sizeof(JMember));
                }
                obj->u.obj.members[obj->u.obj.n].key = key;
                obj->u.obj.members[obj->u.obj.n].val = val;
                obj->u.obj.n++;
                skip_ws(p);
                if (p->pos < p->len && p->s[p->pos] == ',') {
                    p->pos++;
                    continue;
                }
                if (p->pos < p->len && p->s[p->pos] == '}') {
                    p->pos++;
                    result = obj;
                    break;
                }
                set_err(p, "expected ',' or '}'");
                json_free(obj);
                goto done;
            }
        }
    } else if (c == '[') {
        p->pos++;
        JVal *arr = new_val(JSON_ARR);
        skip_ws(p);
        if (p->pos < p->len && p->s[p->pos] == ']') {
            p->pos++;
            result = arr;
        } else {
            size_t cap = 0;
            for (;;) {
                JVal *val = parse_value(p);
                if (!val) {
                    json_free(arr);
                    goto done;
                }
                if (arr->u.arr.n == cap) {
                    cap = cap ? cap * 2 : 8;
                    arr->u.arr.items = xrealloc(arr->u.arr.items, cap * sizeof(JVal *));
                }
                arr->u.arr.items[arr->u.arr.n++] = val;
                skip_ws(p);
                if (p->pos < p->len && p->s[p->pos] == ',') {
                    p->pos++;
                    continue;
                }
                if (p->pos < p->len && p->s[p->pos] == ']') {
                    p->pos++;
                    result = arr;
                    break;
                }
                set_err(p, "expected ',' or ']'");
                json_free(arr);
                goto done;
            }
        }
    } else if (c == '"') {
        size_t slen = 0;
        char *s = parse_string_raw(p, &slen);
        if (s) {
            JVal *v = new_val(JSON_STR);
            v->u.str.s = s;
            v->u.str.len = slen;
            result = v;
        }
    } else if (c == 't' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "true", 4) == 0) {
        p->pos += 4;
        JVal *v = new_val(JSON_BOOL);
        v->u.boolean = 1;
        result = v;
    } else if (c == 'f' && p->pos + 5 <= p->len && memcmp(p->s + p->pos, "false", 5) == 0) {
        p->pos += 5;
        JVal *v = new_val(JSON_BOOL);
        v->u.boolean = 0;
        result = v;
    } else if (c == 'n' && p->pos + 4 <= p->len && memcmp(p->s + p->pos, "null", 4) == 0) {
        p->pos += 4;
        result = new_val(JSON_NULL);
    } else {
        result = parse_number(p);
    }
done:
    p->depth--;
    return result;
}

JVal *json_parse(const char *s, size_t len, char **err) {
    if (err) *err = NULL;
    if (!s) {
        if (err) *err = xstrdup("empty");
        return NULL;
    }
    Parser p;
    memset(&p, 0, sizeof(p));
    p.s = s;
    p.len = len;
    JVal *v = parse_value(&p);
    if (!v) {
        if (err) {
            *err = p.err ? p.err : xstrdup("parse error");
            p.err = NULL;
        }
        free(p.err);
        return NULL;
    }
    skip_ws(&p);
    if (p.pos != p.len) {
        json_free(v);
        if (err) *err = xstrdup("trailing data");
        free(p.err);
        return NULL;
    }
    free(p.err);
    return v;
}

void json_free(JVal *v) {
    if (!v) return;
    switch (v->type) {
        case JSON_STR:
            free(v->u.str.s);
            break;
        case JSON_ARR:
            for (size_t i = 0; i < v->u.arr.n; i++) json_free(v->u.arr.items[i]);
            free(v->u.arr.items);
            break;
        case JSON_OBJ:
            for (size_t i = 0; i < v->u.obj.n; i++) {
                free(v->u.obj.members[i].key);
                json_free(v->u.obj.members[i].val);
            }
            free(v->u.obj.members);
            break;
        default:
            break;
    }
    free(v);
}

const JVal *json_obj_get(const JVal *o, const char *key) {
    if (!o || o->type != JSON_OBJ) return NULL;
    for (size_t i = 0; i < o->u.obj.n; i++) {
        if (strcmp(o->u.obj.members[i].key, key) == 0) return o->u.obj.members[i].val;
    }
    return NULL;
}

const JVal *json_arr_get(const JVal *a, size_t i) {
    if (!a || a->type != JSON_ARR || i >= a->u.arr.n) return NULL;
    return a->u.arr.items[i];
}

size_t json_len(const JVal *v) {
    if (!v) return 0;
    if (v->type == JSON_ARR) return v->u.arr.n;
    if (v->type == JSON_OBJ) return v->u.obj.n;
    return 0;
}

const char *json_str(const JVal *o, const char *key) {
    const JVal *v = json_obj_get(o, key);
    if (!v || v->type != JSON_STR) return NULL;
    return v->u.str.s;
}

long long json_int(const JVal *o, const char *key, long long def) {
    const JVal *v = json_obj_get(o, key);
    if (!v) return def;
    if (v->type == JSON_NUM) return v->u.num.is_int ? v->u.num.i : (long long)llround(v->u.num.d);
    if (v->type == JSON_STR) {
        char *end = NULL;
        double d = strtod(v->u.str.s, &end);
        if (end != v->u.str.s) return (long long)llround(d);
    }
    return def;
}

int json_bool(const JVal *o, const char *key, int def) {
    const JVal *v = json_obj_get(o, key);
    if (!v) return def;
    if (v->type == JSON_BOOL) return v->u.boolean;
    if (v->type == JSON_NUM) return v->u.num.is_int ? v->u.num.i != 0 : v->u.num.d != 0;
    return def;
}

char *json_scalar_to_str(const JVal *o, const char *key) {
    const JVal *v = json_obj_get(o, key);
    if (!v) return NULL;
    if (v->type == JSON_STR) return xstrdup(v->u.str.s);
    if (v->type == JSON_NUM) {
        char tmp[64];
        if (v->u.num.is_int) snprintf(tmp, sizeof(tmp), "%lld", v->u.num.i);
        else snprintf(tmp, sizeof(tmp), "%.6g", v->u.num.d);
        return xstrdup(tmp);
    }
    return NULL;
}

int json_scalar_is(const JVal *o, const char *key, const char *text) {
    char *s = json_scalar_to_str(o, key);
    if (!s) return 0;
    int eq = strcmp(s, text) == 0;
    free(s);
    return eq;
}
