#define _POSIX_C_SOURCE 200809L
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) {
        fprintf(stderr, "newsreader: out of memory\n");
        abort();
    }
    return p;
}

void *xcalloc(size_t n, size_t sz) {
    void *p = calloc(n ? n : 1, sz ? sz : 1);
    if (!p) {
        fprintf(stderr, "newsreader: out of memory\n");
        abort();
    }
    return p;
}

void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        fprintf(stderr, "newsreader: out of memory\n");
        abort();
    }
    return q;
}

char *xstrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = xmalloc(n + 1);
    memcpy(p, s, n + 1);
    return p;
}

char *xstrndup(const char *s, size_t n) {
    char *p = xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

void buf_init(Buf *b) { b->s = NULL; b->len = b->cap = 0; }

void buf_free(Buf *b) {
    free(b->s);
    b->s = NULL;
    b->len = b->cap = 0;
}

static void buf_reserve(Buf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < b->len + extra + 1) cap *= 2;
    b->s = xrealloc(b->s, cap);
    b->cap = cap;
}

void buf_putn(Buf *b, const char *s, size_t n) {
    if (n == 0) return;
    buf_reserve(b, n);
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = '\0';
}

void buf_puts(Buf *b, const char *s) { if (s) buf_putn(b, s, strlen(s)); }

void buf_putc(Buf *b, char c) { buf_putn(b, &c, 1); }

void buf_printf(Buf *b, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n > 0) {
        buf_reserve(b, (size_t)n);
        vsnprintf(b->s + b->len, (size_t)n + 1, fmt, ap2);
        b->len += (size_t)n;
    }
    va_end(ap2);
}

char *buf_detach(Buf *b) {
    if (!b->s) return xstrdup("");
    char *s = b->s;
    b->s = NULL;
    b->len = b->cap = 0;
    return s;
}

int utf8_decode(const char *s, int *cp) {
    const unsigned char *p = (const unsigned char *)s;
    if (p[0] == 0) {
        *cp = 0;
        return 0;
    }
    if (p[0] < 0x80) {
        *cp = p[0];
        return 1;
    }
    int need;
    int val;
    if ((p[0] & 0xE0) == 0xC0) {
        need = 1;
        val = p[0] & 0x1F;
        if (val < 2) { *cp = 0xFFFD; return 1; }
    } else if ((p[0] & 0xF0) == 0xE0) {
        need = 2;
        val = p[0] & 0x0F;
    } else if ((p[0] & 0xF8) == 0xF0) {
        need = 3;
        val = p[0] & 0x07;
    } else {
        *cp = 0xFFFD;
        return 1;
    }
    for (int i = 1; i <= need; i++) {
        if ((p[i] & 0xC0) != 0x80) {
            *cp = 0xFFFD;
            return 1;
        }
        val = (val << 6) | (p[i] & 0x3F);
    }
    *cp = val;
    return need + 1;
}

int utf8_encode(int cp, char *out) {
    if (cp < 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

int utf8_count(const char *s, size_t len) {
    int n = 0;
    size_t i = 0;
    while (i < len) {
        int cp;
        int used = utf8_decode(s + i, &cp);
        if (used <= 0) break;
        i += (size_t)used;
        n++;
    }
    return n;
}

static int is_ascii_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

char *trim_dup(const char *s) {
    if (!s) return xstrdup("");
    const char *a = s;
    while (*a && is_ascii_space((unsigned char)*a)) a++;
    const char *b = s + strlen(s);
    while (b > a && is_ascii_space((unsigned char)b[-1])) b--;
    return xstrndup(a, (size_t)(b - a));
}

/* 合并空白（含 U+00A0），并去掉首尾空白 */
char *collapse_ws(const char *s) {
    if (!s) return xstrdup("");
    Buf out;
    buf_init(&out);
    int pending_space = 0;
    int wrote = 0;
    const char *p = s;
    while (*p) {
        unsigned char c = (unsigned char)*p;
        if (c == 0xC2 && (unsigned char)p[1] == 0xA0) {
            pending_space = 1;
            p += 2;
            continue;
        }
        if (is_ascii_space(c)) {
            pending_space = 1;
            p++;
            continue;
        }
        if (pending_space && wrote) buf_putc(&out, ' ');
        pending_space = 0;
        int cp;
        int used = utf8_decode(p, &cp);
        if (used <= 0) break;
        buf_putn(&out, p, (size_t)used);
        p += used;
        wrote = 1;
    }
    if (!out.s) return xstrdup("");
    return buf_detach(&out);
}

const char *ci_strstr_from(const char *hay, const char *needle, const char *from) {
    if (!hay || !needle) return NULL;
    if (from < hay) from = hay;
    size_t nlen = strlen(needle);
    if (nlen == 0) return from;
    for (const char *p = from; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
            i++;
        if (i == nlen) return p;
    }
    return NULL;
}

const char *ci_strstr(const char *hay, const char *needle) {
    return ci_strstr_from(hay, needle, hay);
}

static void strip_zero_decimal(char *out) {
    /* "1.0亿" -> "1亿"：单位是 3 字节 UTF-8，连同结尾 NUL 一起前移 */
    size_t l = strlen(out);
    if (l >= 5 && out[l - 5] == '.' && out[l - 4] == '0') memmove(out + l - 5, out + l - 3, 4);
}

void format_hot(long long n, char *out, size_t cap) {
    if (n <= 0) {
        if (cap) out[0] = '\0';
        return;
    }
    if (n >= 100000000LL) {
        double v = (double)n / 100000000.0;
        snprintf(out, cap, "%.1f亿", v);
        strip_zero_decimal(out);
    } else if (n >= 10000) {
        double v = (double)n / 10000.0;
        snprintf(out, cap, "%.1f万", v);
        strip_zero_decimal(out);
    } else {
        snprintf(out, cap, "%lld", n);
    }
}

void format_time_epoch(long long ts, char *out, size_t cap) {
    if (cap == 0) return;
    out[0] = '\0';
    if (ts <= 0) return;
    time_t t = (time_t)ts;
    struct tm tmv;
    if (localtime_r(&t, &tmv)) strftime(out, cap, "%m-%d %H:%M", &tmv);
}

void format_datetime_prefix(const char *s, char *out, size_t cap) {
    if (cap == 0) return;
    out[0] = '\0';
    if (!s) return;
    /* 期待 YYYY-MM-DD[T ]HH:MM */
    int y, mo, d, h, mi;
    char sep;
    if (sscanf(s, "%4d-%2d-%2d%c%2d:%2d", &y, &mo, &d, &sep, &h, &mi) == 6 &&
        (sep == ' ' || sep == 'T')) {
        snprintf(out, cap, "%02d-%02d %02d:%02d", mo, d, h, mi);
    }
}

char *read_file(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long n = ftell(f);
    if (n < 0) {
        fclose(f);
        return NULL;
    }
    fseek(f, 0, SEEK_SET);
    char *buf = xmalloc((size_t)n + 1);
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = '\0';
    if (len_out) *len_out = got;
    return buf;
}

int write_file(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t wrote = len ? fwrite(data, 1, len, f) : 0;
    int rc = fclose(f);
    return (wrote == len && rc == 0) ? 0 : -1;
}

int file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

int mkdir_p(const char *path) {
    if (!path || !*path) return -1;
    char *tmp = xstrdup(path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                free(tmp);
                return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        free(tmp);
        return -1;
    }
    free(tmp);
    return 0;
}

char *path_join(const char *a, const char *b) {
    if (!a || !*a) return xstrdup(b ? b : "");
    if (!b || !*b) return xstrdup(a);
    size_t la = strlen(a);
    int need_slash = a[la - 1] != '/';
    Buf out;
    buf_init(&out);
    buf_puts(&out, a);
    if (need_slash) buf_putc(&out, '/');
    buf_puts(&out, b);
    return buf_detach(&out);
}

char *dir_name(const char *path) {
    const char *slash = path ? strrchr(path, '/') : NULL;
    if (!slash) return xstrdup(".");
    if (slash == path) return xstrdup("/");
    return xstrndup(path, (size_t)(slash - path));
}

int wake_from_suspend(long long db, long long dm, long long dr) {
    long long sb = db - dm; /* BOOTTIME 额外走过的时长（≈ 休眠时长） */
    long long sr = dr - dm; /* REALTIME 额外走过的时长（≈ 休眠时长） */
    if (sb <= 2000 || sr <= 2000) return 0;
    long long diff = sr - sb;
    return diff > -1000 && diff < 1000;
}
