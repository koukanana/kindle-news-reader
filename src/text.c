#include "text.h"
#include "json.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* 基础容器                                                              */
/* ------------------------------------------------------------------ */

void strlist_init(StrList *l) { l->v = NULL; l->n = l->cap = 0; }

void strlist_push(StrList *l, char *s) {
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->v = xrealloc(l->v, (size_t)l->cap * sizeof(char *));
    }
    l->v[l->n++] = s;
}

void strlist_free(StrList *l) {
    for (int i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    strlist_init(l);
}

void doc_init(Doc *d) {
    memset(d, 0, sizeof(*d));
    d->talk_count = -1;
    d->read_count = -1;
}

void doc_free(Doc *d) {
    free(d->title);
    free(d->source);
    free(d->time_text);
    free(d->abstract);
    free(d->meta_line);
    for (int i = 0; i < d->nparas; i++) free(d->paras[i]);
    free(d->paras);
    memset(d, 0, sizeof(*d));
}

void doc_add_para(Doc *d, char *s) {
    if (!s || !*s) {
        free(s);
        return;
    }
    if (d->nparas == d->cap) {
        d->cap = d->cap ? d->cap * 2 : 8;
        d->paras = xrealloc(d->paras, (size_t)d->cap * sizeof(char *));
    }
    d->paras[d->nparas++] = s;
}

/* ------------------------------------------------------------------ */
/* 实体解码                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *name;
    const char *utf8;
} Entity;

static const Entity ENTITIES[] = {
    {"nbsp", " "},     {"amp", "&"},      {"lt", "<"},       {"gt", ">"},
    {"quot", "\""},    {"apos", "'"},     {"ldquo", "“"},    {"rdquo", "”"},
    {"lsquo", "‘"},    {"rsquo", "’"},    {"hellip", "…"},   {"mdash", "—"},
    {"ndash", "–"},    {"middot", "·"},   {"copy", "©"},     {"reg", "®"},
    {"times", "×"},    {"laquo", "«"},    {"raquo", "»"},    {"bull", "•"},
    {NULL, NULL},
};

char *text_decode_entities(const char *s) {
    if (!s || !*s) return xstrdup("");
    Buf out;
    buf_init(&out);
    const char *p = s;
    while (*p) {
        if (*p == '&') {
            const char *semi = strchr(p + 1, ';');
            if (semi && semi - p <= 12) {
                size_t n = (size_t)(semi - p - 1);
                const char *body = p + 1;
                int handled = 0;
                if (n >= 2 && body[0] == '#') {
                    char tmp[16];
                    memcpy(tmp, body + 1, n - 1);
                    tmp[n - 1] = '\0';
                    char *end = NULL;
                    long cp;
                    if (body[1] == 'x' || body[1] == 'X') cp = strtol(tmp + 1, &end, 16);
                    else cp = strtol(tmp, &end, 10);
                    if (end && *end == '\0' && cp > 0 && cp <= 0x10FFFF) {
                        char enc[4];
                        int len = utf8_encode((int)cp, enc);
                        buf_putn(&out, enc, (size_t)len);
                    }
                    handled = 1;
                } else {
                    char name[16];
                    if (n < sizeof(name)) {
                        memcpy(name, body, n);
                        name[n] = '\0';
                        for (int i = 0; ENTITIES[i].name; i++) {
                            if (strcmp(ENTITIES[i].name, name) == 0) {
                                buf_puts(&out, ENTITIES[i].utf8);
                                handled = 1;
                                break;
                            }
                        }
                    }
                }
                if (handled) {
                    p = semi + 1;
                    continue;
                }
            }
        }
        buf_putc(&out, *p++);
    }
    return buf_detach(&out);
}

/* ------------------------------------------------------------------ */
/* HTML -> 文本行                                                        */
/* ------------------------------------------------------------------ */

static int tag_boundary(char c) {
    return c == '>' || c == '/' || c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\0';
}

static void strip_block(char *html, const char *tag) {
    char open[16], close[16];
    snprintf(open, sizeof(open), "<%s", tag);
    snprintf(close, sizeof(close), "</%s>", tag);
    size_t olen = strlen(open), clen = strlen(close);
    const char *from = html;
    for (;;) {
        const char *p = ci_strstr_from(html, open, from);
        if (!p) break;
        if (!tag_boundary(p[olen])) {
            from = p + 1;
            continue;
        }
        const char *gt = strchr(p, '>');
        if (!gt) {
            html[p - html] = '\0';
            break;
        }
        const char *q = ci_strstr(gt + 1, close);
        if (!q) {
            html[p - html] = '\0';
            break;
        }
        memmove(html + (p - html), q + clen, strlen(q + clen) + 1);
        from = html;
    }
}

static void strip_comments(char *html) {
    for (;;) {
        const char *a = strstr(html, "<!--");
        if (!a) break;
        const char *b = strstr(a + 4, "-->");
        if (!b) {
            html[a - html] = '\0';
            break;
        }
        memmove(html + (a - html), b + 3, strlen(b + 3) + 1);
    }
}

static int tag_is_newline(const char *start, const char *gt) {
    /* start 指向 '<'，gt 指向 '>' */
    const char *p = start + 1;
    int closing = 0;
    if (p < gt && *p == '/') {
        closing = 1;
        p++;
    }
    const char *name_end = p;
    while (name_end < gt && (isalnum((unsigned char)*name_end))) name_end++;
    size_t n = (size_t)(name_end - p);
    if (!closing) {
        return n == 2 && tolower((unsigned char)p[0]) == 'b' && tolower((unsigned char)p[1]) == 'r';
    }
    if (n == 1 && tolower((unsigned char)p[0]) == 'p') return 1;
    if (n == 2 && tolower((unsigned char)p[0]) == 'l' && tolower((unsigned char)p[1]) == 'i') return 1;
    if (n == 3 && ci_strstr_from(p, "div", p) == p && (name_end - p) == 3) return 1;
    if (n == 2 && ci_strstr_from(p, "tr", p) == p) return 1;
    if (n == 7 && ci_strstr_from(p, "section", p) == p) return 1;
    if (n == 7 && ci_strstr_from(p, "article", p) == p) return 1;
    if (n == 10 && ci_strstr_from(p, "blockquote", p) == p) return 1;
    if (n == 2 && p[0] == 'h' && p[1] >= '1' && p[1] <= '6') return 1;
    return 0;
}

/* 去掉标签后按块级换行，返回尚未解码实体的原始行文本 */
static char *html_tags_to_newlines(const char *html) {
    Buf out;
    buf_init(&out);
    const char *p = html ? html : "";
    while (*p) {
        if (*p == '<') {
            const char *gt = strchr(p + 1, '>');
            if (!gt) {
                buf_putc(&out, *p++);
                continue;
            }
            if (tag_is_newline(p, gt)) buf_putc(&out, '\n');
            p = gt + 1;
        } else {
            buf_putc(&out, *p++);
        }
    }
    return buf_detach(&out);
}

static char *normalize_line(const char *s) {
    Buf out;
    buf_init(&out);
    int pending_space = 0, wrote = 0;
    const char *p = s;
    while (*p) {
        if ((unsigned char)p[0] == 0xC2 && (unsigned char)p[1] == 0xA0) {
            pending_space = 1;
            p += 2;
            continue;
        }
        unsigned char c = (unsigned char)*p;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            pending_space = 1;
            p++;
            continue;
        }
        if (c == '\n') {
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
    return buf_detach(&out);
}

StrList text_html_lines(const char *html) {
    StrList lines;
    strlist_init(&lines);
    if (!html || !*html) return lines;
    char *work = xstrdup(html);
    strip_comments(work);
    strip_block(work, "script");
    strip_block(work, "style");
    strip_block(work, "noscript");
    char *raw = html_tags_to_newlines(work);
    char *decoded = text_decode_entities(raw);
    free(raw);
    free(work);

    char *p = decoded;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        char *line = normalize_line(p);
        if (*line) strlist_push(&lines, line);
        else free(line);
        if (!nl) break;
        p = nl + 1;
    }
    free(decoded);
    return lines;
}

char *text_html_to_text(const char *html) {
    StrList lines = text_html_lines(html);
    Buf out;
    buf_init(&out);
    for (int i = 0; i < lines.n; i++) {
        if (i) buf_putc(&out, '\n');
        buf_puts(&out, lines.v[i]);
    }
    strlist_free(&lines);
    return buf_detach(&out);
}

/* 把一段纯文本变成一行：换行压成空格，去「听全文·N人听过」前缀 */
char *text_clean_inline(const char *s) {
    if (!s) return xstrdup("");
    Buf b;
    buf_init(&b);
    for (const char *p = s; *p; p++) {
        if (*p == '\n' || *p == '\r') {
            if (b.len == 0 || b.s[b.len - 1] != ' ') buf_putc(&b, ' ');
        } else {
            buf_putc(&b, *p);
        }
    }
    char *joined = buf_detach(&b);
    char *line = normalize_line(joined);
    free(joined);
    if (strncmp(line, "听全文·", strlen("听全文·")) == 0) {
        char *heard = strstr(line + strlen("听全文·"), "听过");
        if (heard) {
            char *rest = xstrdup(heard + strlen("听过"));
            free(line);
            line = rest;
        }
    }
    /* 去掉尾部空格 */
    size_t len = strlen(line);
    while (len > 0 && line[len - 1] == ' ') line[--len] = '\0';
    return line;
}

char *text_clean_toutiao(const char *raw) {
    if (!raw || !*raw) return xstrdup("");
    return text_html_to_text(raw);
}

static const char *const QQ_NOISE[] = {
    "责任编辑", "免责声明", "版权声明", "扫码", "扫描二维码",
    "下载腾讯新闻", "打开腾讯新闻", "点击进入", "相关阅读", "延伸阅读",
    "海量资讯", "精准解读", "长按识别", "分享到", "上一篇", "下一篇",
    "举报", "关注我们", "更多精彩", "原标题：", "原创新闻作品", NULL,
};

static const char *const TT_NOISE[] = {
    "点击展开全文", "下载今日头条", "打开今日头条", "前往今日头条",
    "头条听资讯", "去听全文", "责任编辑：", "免责声明：", "举报/反馈", NULL,
};

static int is_noise(const char *line, const char *const *patterns) {
    for (int i = 0; patterns[i]; i++) {
        if (strstr(line, patterns[i])) return 1;
    }
    return 0;
}

static int doc_has_para(const Doc *doc, const char *s) {
    for (int i = 0; i < doc->nparas; i++) {
        if (strcmp(doc->paras[i], s) == 0) return 1;
    }
    return 0;
}

static void collect_paragraphs(const char *region, int min_len, const char *const *noise, Doc *doc) {
    const char *from = region;
    for (;;) {
        const char *p = ci_strstr_from(region, "<p", from);
        if (!p) break;
        if (!tag_boundary(p[2])) {
            from = p + 1;
            continue;
        }
        const char *gt = strchr(p, '>');
        if (!gt) break;
        if (gt > p && gt[-1] == '/') {
            from = gt + 1;
            continue;
        }
        const char *close = ci_strstr(gt + 1, "</p>");
        if (!close) break;
        char *block = xstrndup(gt + 1, (size_t)(close - gt - 1));
        char *text = text_html_to_text(block);
        free(block);
        char *clean = text_clean_inline(text);
        free(text);
        size_t n = strlen(clean);
        if ((int)n >= min_len && !is_noise(clean, noise) && !doc_has_para(doc, clean)) {
            doc_add_para(doc, clean);
        } else {
            free(clean);
        }
        from = close + 4;
    }
}

/* 截取 <title> 文本并清洗 */
static char *extract_title(const char *html) {
    const char *t = ci_strstr(html, "<title");
    if (!t) return NULL;
    const char *gt = strchr(t, '>');
    if (!gt) return NULL;
    const char *close = ci_strstr(gt + 1, "</title>");
    if (!close) return NULL;
    char *inner = xstrndup(gt + 1, (size_t)(close - gt - 1));
    /* 去掉内部标签 */
    Buf b;
    buf_init(&b);
    for (const char *p = inner; *p;) {
        if (*p == '<') {
            const char *e = strchr(p, '>');
            if (!e) break;
            p = e + 1;
        } else {
            buf_putc(&b, *p++);
        }
    }
    char *plain = b.s ? buf_detach(&b) : xstrdup("");
    free(inner);
    char *decoded = text_decode_entities(plain);
    free(plain);
    char *norm = normalize_line(decoded);
    free(decoded);
    return norm;
}

/* 在 html 中查找 「YYYY年M月D日 HH:MM」 */
static int find_cn_datetime(const char *html, char *out, size_t cap) {
    out[0] = '\0';
    if (!html) return 0;
    for (const char *p = html; *p; p++) {
        if (!(isdigit((unsigned char)p[0]) && isdigit((unsigned char)p[1]) &&
              isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3])))
            continue;
        if (strncmp(p + 4, "年", strlen("年")) != 0) continue;
        const char *q = p + 4 + strlen("年");
        int nd = 0;
        while (nd < 2 && isdigit((unsigned char)*q)) { q++; nd++; }
        if (nd == 0) continue;
        if (strncmp(q, "月", strlen("月")) != 0) continue;
        q += strlen("月");
        nd = 0;
        while (nd < 2 && isdigit((unsigned char)*q)) { q++; nd++; }
        if (nd == 0) continue;
        if (strncmp(q, "日", strlen("日")) != 0) continue;
        q += strlen("日");
        while (*q == ' ' || *q == '\t') q++;
        nd = 0;
        while (nd < 2 && isdigit((unsigned char)*q)) { q++; nd++; }
        if (nd == 0 || *q != ':') continue;
        q++;
        if (!(isdigit((unsigned char)q[0]) && isdigit((unsigned char)q[1]))) continue;
        q += 2;
        char *raw = xstrndup(p, (size_t)(q - p));
        char *clean = normalize_line(raw);
        free(raw);
        snprintf(out, cap, "%s", clean);
        free(clean);
        return 1;
    }
    return 0;
}

static void apply_meta(Doc *doc, const Item *item, const char *fallback_source) {
    if (!doc->title || !*doc->title) {
        free(doc->title);
        doc->title = xstrdup(item && item->title ? item->title : "");
    }
    if (!doc->source || !*doc->source) {
        free(doc->source);
        doc->source = xstrdup(item && item->source && *item->source ? item->source : fallback_source);
    }
    if ((!doc->time_text || !*doc->time_text) && item && item->time_text) {
        free(doc->time_text);
        doc->time_text = xstrdup(item->time_text);
    }
    if (!doc->abstract && item && item->abstract) doc->abstract = xstrdup(item->abstract);
    if (!doc->abstract) doc->abstract = xstrdup("");
    if (!doc->time_text) doc->time_text = xstrdup("");
    if (!doc->title) doc->title = xstrdup("");
    if (!doc->source) doc->source = xstrdup(fallback_source);
}

/* ------------------------------------------------------------------ */
/* 腾讯新闻正文                                                          */
/* ------------------------------------------------------------------ */

int text_parse_qq_article(const char *html, const Item *item, Doc *doc, char **err) {
    if (err) *err = NULL;
    doc_init(doc);
    html = html ? html : "";

    doc->title = extract_title(html);

    const char *m = ci_strstr(html, "author-info_boldName__");
    if (m) {
        const char *gt = strchr(m, '>');
        if (gt) {
            const char *lt = strchr(gt + 1, '<');
            if (lt) {
                char *raw = xstrndup(gt + 1, (size_t)(lt - gt - 1));
                char *decoded = text_decode_entities(raw);
                free(raw);
                doc->source = normalize_line(decoded);
                free(decoded);
            }
        }
    }
    if (!doc->source || !*doc->source) {
        const char *sp = strstr(html, "\"source\"");
        if (sp) {
            const char *q = sp + strlen("\"source\"");
            while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
            if (*q == ':') q++;
            while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
            if (*q == '"') {
                q++;
                const char *end = strchr(q, '"');
                if (end) {
                    char *raw = xstrndup(q, (size_t)(end - q));
                    char *decoded = text_decode_entities(raw);
                    free(raw);
                    doc->source = normalize_line(decoded);
                    free(decoded);
                }
            }
        }
    }
    char tbuf[64];
    if (find_cn_datetime(html, tbuf, sizeof(tbuf))) doc->time_text = xstrdup(tbuf);

    const char *rich = ci_strstr(html, "rich_media_content");
    if (rich) collect_paragraphs(rich, 8, QQ_NOISE, doc);
    if (doc->nparas == 0) {
        const char *body = ci_strstr(html, "<body");
        collect_paragraphs(body ? body : html, 12, QQ_NOISE, doc);
    }
    apply_meta(doc, item, "腾讯新闻");
    return 0;
}

/* ------------------------------------------------------------------ */
/* 今日头条正文                                                          */
/* ------------------------------------------------------------------ */

static void strip_tt_title_suffix(char *title) {
    size_t len = strlen(title);
    const char *suffix = "今日头条";
    size_t sl = strlen(suffix);
    if (len <= sl || strcmp(title + len - sl, suffix) != 0) return;
    char *p = title + len - sl;
    char *dash = p;
    while (dash > title && (dash[-1] == ' ' || dash[-1] == '\t')) dash--;
    if (dash > title && dash[-1] == '-') {
        char *cut = dash - 1;
        while (cut > title && (cut[-1] == ' ' || cut[-1] == '\t')) cut--;
        *cut = '\0';
    }
}

int text_parse_toutiao_article(const char *html, const Item *item, Doc *doc, char **err) {
    if (err) *err = NULL;
    doc_init(doc);
    html = html ? html : "";
    doc->title = extract_title(html);
    if (doc->title) {
        strip_tt_title_suffix(doc->title);
        if (!*doc->title) {
            free(doc->title);
            doc->title = NULL;
        }
    }

    const char *a = ci_strstr(html, "<article");
    if (a) {
        const char *gt = strchr(a, '>');
        if (gt) {
            const char *end = ci_strstr(gt + 1, "</article>");
            char *region = end ? xstrndup(gt + 1, (size_t)(end - gt - 1)) : xstrdup(gt + 1);
            /* 逐段处理，需要对「去听全文」前缀做特殊清理 */
            const char *from = region;
            for (;;) {
                const char *p = ci_strstr_from(region, "<p", from);
                if (!p) break;
                if (!tag_boundary(p[2])) { from = p + 1; continue; }
                const char *pgt = strchr(p, '>');
                if (!pgt) break;
                if (pgt > p && pgt[-1] == '/') { from = pgt + 1; continue; }
                const char *close = ci_strstr(pgt + 1, "</p>");
                if (!close) break;
                char *block = xstrndup(pgt + 1, (size_t)(close - pgt - 1));
                char *text = text_html_to_text(block);
                free(block);
                char *clean = text_clean_inline(text);
                free(text);
                const char *hear = strstr(clean, "去听全文");
                if (hear && (size_t)(hear - clean) <= 120) {
                    char *rest = xstrdup(hear + strlen("去听全文"));
                    free(clean);
                    clean = rest;
                    /* 去掉行首的 ：:，,。 与空白 */
                    char *s = clean;
                    for (;;) {
                        if (*s == ' ' || *s == '\t') { s++; continue; }
                        if (strncmp(s, "：", strlen("：")) == 0) { s += strlen("："); continue; }
                        if (strncmp(s, "，", strlen("，")) == 0) { s += strlen("，"); continue; }
                        if (strncmp(s, "。", strlen("。")) == 0) { s += strlen("。"); continue; }
                        if (*s == ':' || *s == ',' || *s == '.') { s++; continue; }
                        break;
                    }
                    char *trimmed = xstrdup(s);
                    free(clean);
                    clean = trimmed;
                }
                if (strlen(clean) >= 8 && !is_noise(clean, TT_NOISE) && !doc_has_para(doc, clean))
                    doc_add_para(doc, clean);
                else
                    free(clean);
                from = close + 4;
            }
            free(region);
        }
    }
    apply_meta(doc, item, "今日头条");
    return 0;
}

int text_parse_toutiao_micro(const Item *item, Doc *doc, char **err) {
    if (err) *err = NULL;
    doc_init(doc);
    const char *text = item && item->text ? item->text : "";
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        char *line = nl ? xstrndup(p, (size_t)(nl - p)) : xstrdup(p);
        char *clean = normalize_line(line);
        free(line);
        if (*clean) doc_add_para(doc, clean);
        else free(clean);
        if (!nl) break;
        p = nl + 1;
    }
    apply_meta(doc, item, "今日头条");
    return 0;
}

/* ------------------------------------------------------------------ */
/* 今日头条话题聚合                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    char *text;
    char *time_text;
    char *location;
} TopicPost;

int text_parse_toutiao_topic(const char *header, size_t hlen, const char *feed, size_t flen,
                             const Item *item, Doc *doc, char **err) {
    if (err) *err = NULL;
    doc_init(doc);
    char *jerr = NULL;
    JVal *h = json_parse(header ? header : "", hlen, NULL);
    JVal *f = json_parse(feed ? feed : "", flen, &jerr);
    if (!f) {
        if (err) *err = xstrdup("话题内容解析失败");
        free(jerr);
        json_free(h);
        doc_free(doc);
        return -1;
    }

    TopicPost *posts = NULL;
    int np = 0, cap = 0;
    const JVal *data = json_obj_get(f, "data");
    size_t n = json_len(data);
    for (size_t i = 0; i < n; i++) {
        const JVal *raw = json_arr_get(data, i);
        const JVal *content = json_obj_get(raw, "content");
        JVal *owned = NULL;
        if (content && content->type == JSON_STR) {
            owned = json_parse(content->u.str.s, content->u.str.len, NULL);
            content = owned;
        }
        if (!content || content->type != JSON_OBJ) {
            json_free(owned);
            continue;
        }
        const char *rich = json_str(content, "rich_content");
        if (!rich) rich = json_str(content, "content");
        if (!rich) {
            json_free(owned);
            continue;
        }
        char *text = text_clean_toutiao(rich);
        int dup = 0;
        for (int k = 0; k < np; k++) {
            if (strcmp(posts[k].text, text) == 0) {
                dup = 1;
                break;
            }
        }
        if (!*text || dup) {
            free(text);
            json_free(owned);
            continue;
        }
        long long ts = json_int(content, "publish_time", 0);
        if (!ts) ts = json_int(content, "behot_time", 0);
        if (!ts) ts = json_int(content, "create_time", 0);
        char tbuf[32];
        format_time_epoch(ts, tbuf, sizeof(tbuf));
        const char *loc = json_str(content, "publish_loc_info");
        if (np == cap) {
            cap = cap ? cap * 2 : 8;
            posts = xrealloc(posts, (size_t)cap * sizeof(TopicPost));
        }
        posts[np].text = text;
        posts[np].time_text = xstrdup(tbuf);
        posts[np].location = loc ? trim_dup(loc) : xstrdup("");
        np++;
        json_free(owned);
    }

    if (h && h->type == JSON_OBJ) {
        const char *tt = json_str(h, "topic_title");
        doc->title = tt ? trim_dup(tt) : NULL;
        long long rc = json_int(h, "read_count", -1);
        long long tc = json_int(h, "talk_count", -1);
        if (rc >= 0 || tc >= 0) {
            doc->has_counts = 1;
            doc->read_count = rc;
            doc->talk_count = tc;
        }
    }
    for (int i = 0; i < np; i++) {
        Buf b;
        buf_init(&b);
        buf_printf(&b, "· 微头条 %d/%d", i + 1, np);
        if (*posts[i].time_text) buf_printf(&b, " · %s", posts[i].time_text);
        if (*posts[i].location) buf_printf(&b, " · %s", posts[i].location);
        buf_puts(&b, "\n");
        buf_puts(&b, posts[i].text);
        doc_add_para(doc, buf_detach(&b));
        free(posts[i].text);
        free(posts[i].time_text);
        free(posts[i].location);
    }
    free(posts);
    json_free(h);
    json_free(f);

    apply_meta(doc, item, "今日头条");
    return 0;
}

/* ------------------------------------------------------------------ */
/* 标题截断                                                              */
/* ------------------------------------------------------------------ */

char *text_truncate(const char *s, int max_chars) {
    if (!s) return xstrdup("");
    const char *p = s;
    int count = 0;
    Buf out;
    buf_init(&out);
    while (*p) {
        int cp;
        int used = utf8_decode(p, &cp);
        if (used <= 0) break;
        count++;
        if (count > max_chars) {
            buf_puts(&out, "…");
            break;
        }
        buf_putn(&out, p, (size_t)used);
        p += used;
    }
    return buf_detach(&out);
}

char *text_headline(const char *text, int max_chars) {
    char *collapsed = collapse_ws(text ? text : "");
    char *out = text_truncate(collapsed, max_chars);
    free(collapsed);
    return out;
}

char *text_meta_line(const Item *item, const Doc *doc) {
    if (doc && doc->meta_line && *doc->meta_line) return xstrdup(doc->meta_line);
    Buf b;
    buf_init(&b);
    int parts = 0;
    if (doc && doc->source && *doc->source) {
        buf_puts(&b, doc->source);
        parts++;
    }
    if (doc && doc->time_text && *doc->time_text) {
        if (parts) buf_puts(&b, " · ");
        buf_puts(&b, doc->time_text);
        parts++;
    }
    char hbuf[32];
    if (item && item->hot > 0) {
        format_hot(item->hot, hbuf, sizeof(hbuf));
        if (parts) buf_puts(&b, " · ");
        buf_printf(&b, "热度 %s", hbuf);
        parts++;
    }
    if (doc && doc->talk_count >= 0) {
        format_hot(doc->talk_count, hbuf, sizeof(hbuf));
        if (parts) buf_puts(&b, " · ");
        buf_printf(&b, "讨论 %s", hbuf);
        parts++;
    }
    if (doc && doc->read_count >= 0) {
        format_hot(doc->read_count, hbuf, sizeof(hbuf));
        if (parts) buf_puts(&b, " · ");
        buf_printf(&b, "阅读 %s", hbuf);
        parts++;
    }
    return buf_detach(&b);
}
