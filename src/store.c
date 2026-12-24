#include "store.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void offline_list_init(OfflineList *l) {
    l->v = NULL;
    l->n = l->cap = 0;
}

void offline_list_free(OfflineList *l) {
    for (int i = 0; i < l->n; i++) {
        free(l->v[i].title);
        free(l->v[i].source);
        free(l->v[i].meta);
        free(l->v[i].base);
    }
    free(l->v);
    l->v = NULL;
    l->n = l->cap = 0;
}

static void offline_push(OfflineList *l, OfflineEntry e) {
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->v = xrealloc(l->v, (size_t)l->cap * sizeof(OfflineEntry));
    }
    l->v[l->n++] = e;
}

char *store_html_escape(const char *s) {
    Buf b;
    buf_init(&b);
    for (const char *p = s ? s : ""; *p; p++) {
        switch (*p) {
            case '&': buf_puts(&b, "&amp;"); break;
            case '<': buf_puts(&b, "&lt;"); break;
            case '>': buf_puts(&b, "&gt;"); break;
            case '"': buf_puts(&b, "&quot;"); break;
            default: buf_putc(&b, *p); break;
        }
    }
    return buf_detach(&b);
}

static void tsv_escape(Buf *b, const char *s) {
    for (const char *p = s ? s : ""; *p; p++) {
        switch (*p) {
            case '\\': buf_puts(b, "\\\\"); break;
            case '\n': buf_puts(b, "\\n"); break;
            case '\r': buf_puts(b, "\\r"); break;
            case '\t': buf_puts(b, "\\t"); break;
            default: buf_putc(b, *p); break;
        }
    }
}

static char *tsv_unescape(const char *s, size_t n) {
    Buf b;
    buf_init(&b);
    size_t i = 0;
    while (i < n) {
        if (s[i] == '\\' && i + 1 < n) {
            char e = s[i + 1];
            if (e == 'n') { buf_putc(&b, '\n'); i += 2; continue; }
            if (e == 'r') { buf_putc(&b, '\r'); i += 2; continue; }
            if (e == 't') { buf_putc(&b, '\t'); i += 2; continue; }
            if (e == '\\') { buf_putc(&b, '\\'); i += 2; continue; }
        }
        buf_putc(&b, s[i]);
        i++;
    }
    return buf_detach(&b);
}

static char *make_base(const Item *item) {
    Buf b;
    buf_init(&b);
    const char *kind = (item->kind && *item->kind) ? item->kind : "news";
    const char *id = item->offline_base && *item->offline_base ? item->offline_base
                     : (item->id && *item->id ? item->id : NULL);
    if (id) {
        for (const char *p = kind; *p; p++)
            buf_putc(&b, (isalnum((unsigned char)*p) || *p == '-' || *p == '_') ? *p : '_');
        buf_putc(&b, '_');
        int count = 0;
        for (const char *p = id; *p && count < 80; p++, count++)
            buf_putc(&b, (isalnum((unsigned char)*p) || *p == '-' || *p == '_') ? *p : '_');
    } else {
        buf_printf(&b, "news_%lld", (long long)time(NULL));
    }
    return buf_detach(&b);
}

static void append_index_line(const char *home, const char *base, const Item *item,
                              const char *meta, long long epoch) {
    char *dir = path_join(home, "offline");
    char *idx = path_join(dir, "index.tsv");
    Buf out;
    buf_init(&out);
    size_t len = 0;
    char *old = read_file(idx, &len);
    if (old) {
        char *p = old;
        while (*p) {
            char *nl = strchr(p, '\n');
            size_t l = nl ? (size_t)(nl - p) : strlen(p);
            if (l > 0) {
                /* 第 5 列（base）相同则替换掉旧行 */
                int tabs = 0;
                const char *field = NULL;
                for (size_t i = 0; i < l; i++) {
                    if (p[i] == '\t') {
                        tabs++;
                        if (tabs == 4) {
                            field = p + i + 1;
                            break;
                        }
                    }
                }
                if (field && !(strlen(base) == l - (size_t)(field - p) &&
                               strncmp(field, base, strlen(base)) == 0)) {
                    buf_putn(&out, p, l);
                    buf_putc(&out, '\n');
                }
            }
            if (!nl) break;
            p = nl + 1;
        }
        free(old);
    }
    Buf line;
    buf_init(&line);
    buf_printf(&line, "%lld\t", epoch);
    Buf f;
    buf_init(&f);
    tsv_escape(&f, item->title ? item->title : "");
    buf_putn(&line, f.s ? f.s : "", f.len);
    buf_putc(&line, '\t');
    f.len = 0;
    buf_putc(&f, '\0');
    f.len = 0;
    tsv_escape(&f, item->source ? item->source : "");
    buf_putn(&line, f.s ? f.s : "", f.len);
    buf_putc(&line, '\t');
    f.len = 0;
    buf_putc(&f, '\0');
    f.len = 0;
    tsv_escape(&f, meta ? meta : "");
    buf_putn(&line, f.s ? f.s : "", f.len);
    buf_putc(&line, '\t');
    buf_puts(&line, base);
    buf_putc(&line, '\n');
    buf_free(&f);
    buf_putn(&out, line.s ? line.s : "", line.len);
    buf_free(&line);
    write_file(idx, out.s ? out.s : "", out.len);
    buf_free(&out);
    free(dir);
    free(idx);
}

int store_save_article(const char *home, const Item *item, const Doc *doc, char **out_base,
                       char **err) {
    if (err) *err = NULL;
    char *dir = path_join(home, "offline");
    if (mkdir_p(dir) != 0) {
        if (err) *err = xstrdup("无法创建离线目录");
        free(dir);
        return -1;
    }
    char *base = make_base(item);
    char *meta = text_meta_line(item, doc);

    /* 1) 自包含 HTML（可拷到电脑或 KOReader 里直接打开） */
    char *html_title = store_html_escape(doc->title && *doc->title ? doc->title
                                         : (item->title ? item->title : ""));
    char *html_meta = store_html_escape(meta);
    Buf h;
    buf_init(&h);
    buf_puts(&h, "<!DOCTYPE html>\n<html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
                 "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>");
    buf_puts(&h, html_title);
    buf_puts(&h, "</title><style>"
                 "body{background:#fff;color:#1a1a1a;font-family:\"Noto Serif CJK SC\",\"Songti SC\",serif;"
                 "line-height:1.9;max-width:42em;margin:0 auto;padding:2em 1.4em 4em;}"
                 "h1{font-size:1.5em;line-height:1.4;margin:0 0 .6em;}"
                 ".meta{color:#666;font-size:.85em;margin:0 0 1.2em;padding-bottom:1em;border-bottom:1px solid #ddd;}"
                 "blockquote{margin:0 0 1.4em;padding:.7em 1em;background:#f4f4f2;border-left:3px solid #1a1a1a;"
                 "color:#444;font-size:.95em;}"
                 "p{text-indent:2em;margin:0 0 .9em;white-space:pre-wrap;}"
                 "footer{margin-top:1em;color:#888;font-size:.75em;text-align:center;}"
                 "</style></head><body>\n<h1>");
    buf_puts(&h, html_title);
    buf_puts(&h, "</h1>\n<p class=\"meta\">");
    buf_puts(&h, html_meta);
    buf_puts(&h, "</p>\n");
    free(html_title);
    free(html_meta);
    if (doc->abstract && *doc->abstract) {
        char *ea = store_html_escape(doc->abstract);
        buf_puts(&h, "<blockquote>");
        buf_puts(&h, ea);
        buf_puts(&h, "</blockquote>\n");
        free(ea);
    }
    for (int i = 0; i < doc->nparas; i++) {
        char *ep = store_html_escape(doc->paras[i]);
        buf_puts(&h, "<p>");
        buf_puts(&h, ep);
        buf_puts(&h, "</p>\n");
        free(ep);
    }
    buf_puts(&h, "<footer>新闻 · 离线保存</footer>\n</body></html>\n");
    Buf hp;
    buf_init(&hp);
    buf_puts(&hp, dir);
    buf_putc(&hp, '/');
    buf_puts(&hp, base);
    buf_puts(&hp, ".html");
    int rc = write_file(hp.s, h.s ? h.s : "", h.len);
    buf_free(&hp);
    buf_free(&h);
    if (rc != 0) {
        if (err) *err = xstrdup("写入 HTML 失败");
        free(base);
        free(meta);
        free(dir);
        return -1;
    }

    /* 2) 应用可重开的 TXT */
    Buf t;
    buf_init(&t);
    Buf f;
    buf_init(&f);
#define TXT_FIELD(tag, val)                                                    \
    do {                                                                       \
        buf_printf(&t, "%c\t", tag);                                           \
        f.len = 0;                                                             \
        tsv_escape(&f, (val) ? (val) : "");                                    \
        buf_putn(&t, f.s ? f.s : "", f.len);                                   \
        buf_putc(&t, '\n');                                                    \
    } while (0)
    TXT_FIELD('T', doc->title && *doc->title ? doc->title : item->title);
    TXT_FIELD('S', doc->source && *doc->source ? doc->source : item->source);
    TXT_FIELD('M', meta);
    TXT_FIELD('A', doc->abstract);
    for (int i = 0; i < doc->nparas; i++) TXT_FIELD('P', doc->paras[i]);
#undef TXT_FIELD
    buf_free(&f);
    {
        Buf p;
        buf_init(&p);
        buf_puts(&p, dir);
        buf_putc(&p, '/');
        buf_puts(&p, base);
        buf_puts(&p, ".txt");
        rc = write_file(p.s, t.s ? t.s : "", t.len);
        buf_free(&p);
    }
    buf_free(&t);
    if (rc != 0) {
        if (err) *err = xstrdup("写入离线文本失败");
        free(base);
        free(meta);
        free(dir);
        return -1;
    }

    append_index_line(home, base, item, meta, (long long)time(NULL));
    if (out_base) *out_base = xstrdup(base);
    free(base);
    free(meta);
    free(dir);
    return 0;
}

void store_list_offline(const char *home, OfflineList *out) {
    offline_list_init(out);
    char *dir = path_join(home, "offline");
    char *idx = path_join(dir, "index.tsv");
    size_t len = 0;
    char *data = read_file(idx, &len);
    free(dir);
    free(idx);
    if (!data) return;
    char *p = data;
    while (*p) {
        char *nl = strchr(p, '\n');
        size_t l = nl ? (size_t)(nl - p) : strlen(p);
        if (l > 0) {
            /* 拆 5 列 */
            const char *cols[5];
            size_t col_len[5];
            const char *cur = p;
            const char *end = p + l;
            int ok = 1;
            for (int c = 0; c < 5; c++) {
                cols[c] = cur;
                const char *tab = NULL;
                if (c < 4) {
                    tab = memchr(cur, '\t', (size_t)(end - cur));
                    if (!tab) { ok = 0; break; }
                }
                col_len[c] = tab ? (size_t)(tab - cur) : (size_t)(end - cur);
                cur = tab ? tab + 1 : end;
            }
            if (ok) {
                OfflineEntry e;
                memset(&e, 0, sizeof(e));
                char *ep = xstrndup(cols[0], col_len[0]);
                e.epoch = strtoll(ep, NULL, 10);
                free(ep);
                e.title = tsv_unescape(cols[1], col_len[1]);
                e.source = tsv_unescape(cols[2], col_len[2]);
                e.meta = tsv_unescape(cols[3], col_len[3]);
                e.base = xstrndup(cols[4], col_len[4]);
                if (*e.base) offline_push(out, e);
                else {
                    free(e.title); free(e.source); free(e.meta); free(e.base);
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    free(data);
    /* 最新在前：文件中后写入的是较新的 */
    for (int i = 0, j = out->n - 1; i < j; i++, j--) {
        OfflineEntry t = out->v[i];
        out->v[i] = out->v[j];
        out->v[j] = t;
    }
}

int store_load_offline(const char *home, const char *base, Item *item, Doc *doc, char **err) {
    if (err) *err = NULL;
    memset(item, 0, sizeof(*item));
    doc_init(doc);
    char *dir = path_join(home, "offline");
    Buf p;
    buf_init(&p);
    buf_puts(&p, dir);
    buf_putc(&p, '/');
    buf_puts(&p, base);
    buf_puts(&p, ".txt");
    free(dir);
    char *data = read_file(p.s, NULL);
    buf_free(&p);
    if (!data) {
        if (err) *err = xstrdup("离线文件不存在");
        doc_free(doc);
        return -1;
    }
    item->kind = xstrdup("offline");
    item->id = xstrdup(base);
    item->offline_base = xstrdup(base);
    item->source = xstrdup("");
    item->title = xstrdup("");
    char *cur = data;
    while (*cur) {
        char *nl = strchr(cur, '\n');
        size_t l = nl ? (size_t)(nl - cur) : strlen(cur);
        if (l >= 2 && cur[1] == '\t') {
            char tag = cur[0];
            char *val = tsv_unescape(cur + 2, l - 2);
            switch (tag) {
                case 'T':
                    free(doc->title); doc->title = xstrdup(val);
                    free(item->title); item->title = xstrdup(val);
                    break;
                case 'S':
                    free(doc->source); doc->source = xstrdup(val);
                    free(item->source); item->source = xstrdup(val);
                    break;
                case 'M':
                    free(doc->meta_line); doc->meta_line = xstrdup(val);
                    break;
                case 'A':
                    free(doc->abstract); doc->abstract = xstrdup(val);
                    break;
                case 'P':
                    doc_add_para(doc, xstrdup(val));
                    break;
                default:
                    break;
            }
            free(val);
        }
        if (!nl) break;
        cur = nl + 1;
    }
    free(data);
    if (!doc->abstract) doc->abstract = xstrdup("");
    if (!doc->source) doc->source = xstrdup("");
    if (doc->nparas == 0) {
        if (err) *err = xstrdup("离线文件为空");
        item_free(item);
        doc_free(doc);
        return -1;
    }
    return 0;
}
