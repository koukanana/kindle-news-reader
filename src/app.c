/* 新闻 · 原生 Kindle 应用 —— 状态机、网络取数、分页排版与界面渲染 */
#include "app.h"
#include "util.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h> /* localtime / strftime：目录页显示本次请求时间 */

#define PAGE_M 44 /* 左右页边距（设计单位，基准宽 600） */
#define CONTENT_W (600 - 2 * PAGE_M)
#define MAX_AUTO_PAGES 3
#define FONT_PCT_DEFAULT 100
#define LIST_ROWS 10 /* 目录每页固定 10 条 */
static const int FONT_PRESETS[] = {60, 70, 80, 90, 100, 110, 120, 130, 140, 150};
#define FONT_PRESET_N ((int)(sizeof(FONT_PRESETS) / sizeof(FONT_PRESETS[0])))

/* 设计尺寸（高）随屏幕比例变化：以宽 600 为基准，高约 800–900 单位 */
static int app_hu(const App *a) {
    float s = a->ui.s > 0.01f ? a->ui.s : 1.0f;
    return (int)lroundf((float)a->canvas.h / s);
}

/* path 是否在目录 dir 下（仅做字符串前缀判断，不访问文件系统） */
static int path_in_dir(const char *path, const char *dir) {
    if (!path || !dir || !*dir) return 0;
    size_t dl = strlen(dir);
    if (strncmp(path, dir, dl) != 0) return 0;
    return path[dl] == '/' || path[dl] == '\0';
}

/* 当前/候选字体路径是否属于随应用分发的内置字体目录 */
static int font_is_bundled(const App *a, const char *path) { return path_in_dir(path, a->font_dir); }

/* ------------------------------------------------------------------ */
/* 提示、弹层与点击区域                                                  */
/* ------------------------------------------------------------------ */

static void toast_clear(App *a) {
    free(a->toast);
    a->toast = NULL;
}

static void toast_set(App *a, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    free(a->toast);
    a->toast = xstrdup(buf);
}

static void modal_set(App *a, int modal, const char *fmt, va_list ap) {
    char buf[512];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    free(a->modal_text);
    a->modal_text = xstrdup(buf);
    a->modal = modal;
    a->need_full = 0;
    a->loading_partial = 0;
}

static void modal_loading(App *a, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    modal_set(a, 1, fmt, ap);
    va_end(ap);
}

/* 纯叠加式「加载中」：底层页面状态没变，新一帧 = 当前已显示画面 + 居中加载框，
 * 因此只刷加载框那一小块（v1.1.12 局部刷新）。用于网络请求与加载字体等遮罩；
 * 若加载的同时底层页面内容也变了（如切到「字体」标签并扫描字库），仍用 modal_loading 整屏刷新。 */
static void modal_loading_overlay(App *a, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    modal_set(a, 1, fmt, ap);
    va_end(ap);
    a->loading_partial = 1;
}

static void modal_message(App *a, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    modal_set(a, 2, fmt, ap);
    va_end(ap);
}

static void modal_close(App *a) {
    a->modal = 0;
    free(a->modal_text);
    a->modal_text = NULL;
    a->need_full = 0;
}

static void add_hit_px(App *a, int x, int y, int w, int h, int action, int arg) {
    if (a->nhits == a->hits_cap) {
        a->hits_cap = a->hits_cap ? a->hits_cap * 2 : 16;
        a->hits = xrealloc(a->hits, (size_t)a->hits_cap * sizeof(Hit));
    }
    Hit *t = &a->hits[a->nhits++];
    t->x = x;
    t->y = y;
    t->w = w;
    t->h = h;
    t->action = action;
    t->arg = arg;
}

static void add_hit(App *a, int ux, int uy, int uw, int uh, int action, int arg) {
    int x0 = ui_u(&a->ui, (float)ux), y0 = ui_u(&a->ui, (float)uy);
    int x1 = ui_u(&a->ui, (float)(ux + uw)), y1 = ui_u(&a->ui, (float)(uy + uh));
    add_hit_px(a, x0, y0, x1 - x0, y1 - y0, action, arg);
}

static void a_text(App *a, int ux, int baseline_u, const char *s, int px_u, int bold, int gray) {
    if (!s) return;
    ui_text(&a->ui, ux, baseline_u, s, -1, px_u, bold, gray);
}

/* ------------------------------------------------------------------ */
/* 网络取数                                                              */
/* ------------------------------------------------------------------ */

static int http_get(App *a, const HttpRequest *req, FetchResp *resp, char **err) {
    if (!a->fetch) {
        *err = xstrdup("网络不可用");
        return -1;
    }
    if (a->fetch(a->fetch_ctx, req, resp) != 0) {
        char buf[320];
        snprintf(buf, sizeof(buf), "网络异常（%s）", resp->error ? resp->error : "请求失败");
        *err = xstrdup(buf);
        fetch_resp_free(resp);
        return -1;
    }
    if (resp->status < 200 || resp->status >= 300) {
        char buf[64];
        snprintf(buf, sizeof(buf), "服务器返回 HTTP %d", resp->status);
        *err = xstrdup(buf);
        fetch_resp_free(resp);
        return -1;
    }
    return 0;
}

/* 拉取下一页并去重；TT 频道页可能整页都是已见/不可读条目，最多自动再翻 MAX_AUTO_PAGES 次 */
/* 目录页「更新时间」：用本机时间（启动脚本已导出 POSIX TZ 给静态 musl）。
   若 localtime 仍退回 UTC（时区取不到），按北京时间 UTC+8 显示，避免和用户手机差 8 小时。 */
static void format_local_now(char *buf, size_t cap) {
    time_t now = time(NULL);
    struct tm lt;
    if (!localtime_r(&now, &lt)) {
        buf[0] = '\0';
        return;
    }
    struct tm gt;
    if (gmtime_r(&now, &gt) && lt.tm_hour == gt.tm_hour && lt.tm_min == gt.tm_min) {
        time_t bj = now + 8 * 3600;
        if (!gmtime_r(&bj, &lt)) {
            buf[0] = '\0';
            return;
        }
    }
    strftime(buf, cap, "%H:%M:%S", &lt);
}

/* 目录页停留超过该秒数后静默重新请求（腾讯热点榜每 10 分钟更新一次） */
#define LIST_AUTO_REFRESH_SEC 600

static long long app_now(const App *a) {
    return (a && a->now_override > 0) ? a->now_override : (long long)time(NULL);
}

static int fetch_next(App *a, const Feed *feed, Cursor cursor, const ItemList *seen, ItemList *out,
                      Cursor *out_cursor, int *out_has_more, char **err) {
    if (err) *err = NULL;
    if (out_has_more) *out_has_more = 0;
    if (out_cursor) *out_cursor = cursor;
    Cursor cur = cursor;
    for (int attempt = 0; attempt < MAX_AUTO_PAGES; attempt++) {
        HttpRequest req;
        FetchResp resp;
        sources_build_request(feed, cur.valid ? &cur : NULL, &req);
        fprintf(stderr, "newsreader: 请求列表 %s %s\n", req.method, req.url);
        if (http_get(a, &req, &resp, err) != 0) {
            if (out->n > 0) {
                if (out_has_more) *out_has_more = 1;
                return 0;
            }
            return -1;
        }
        ItemList page;
        itemlist_init(&page);
        Cursor next;
        memset(&next, 0, sizeof(next));
        int hm = 0;
        char *perr = NULL;
        int rc = sources_parse_page(feed, resp.body ? resp.body : "", resp.len,
                                    cur.valid ? &cur : NULL, &page, &next, &hm, &perr);
        fetch_resp_free(&resp);
        if (rc != 0) {
            itemlist_free(&page);
            if (err && !*err) *err = perr ? perr : xstrdup("数据解析失败");
            else free(perr);
            if (out->n > 0) {
                if (out_has_more) *out_has_more = 1;
                return 0;
            }
            return -1;
        }
        free(perr);
        int added = 0;
        for (int i = 0; i < page.n; i++) {
            Item it = page.v[i];
            const char *id = it.id ? it.id : "";
            int dup = itemlist_has_id(out, id) || (seen && itemlist_has_id(seen, id));
            if (dup) {
                item_free(&it);
                continue;
            }
            itemlist_push(out, it);
            added++;
        }
        free(page.v);
        cur = next;
        if (out_cursor && next.valid) *out_cursor = next;
        if (out_has_more) *out_has_more = hm;
        if (!hm || added > 0) return 0;
    }
    if (out_has_more) *out_has_more = 1;
    return 0;
}

static void ensure_doc_title(Doc *doc, const Item *item) {
    if ((!doc->title || !*doc->title) && item->title && *item->title) {
        free(doc->title);
        doc->title = xstrdup(item->title);
    }
}

/* 加载一篇文章正文；成功返回 0，失败返回 -1 并填 *err（调用者 free） */
static int load_detail(App *a, const Item *item, Doc *doc, char **err) {
    const char *kind = item->kind ? item->kind : "";
    if (strcmp(kind, "offline") == 0) {
        const char *base = (item->offline_base && *item->offline_base) ? item->offline_base : item->id;
        Item tmp;
        if (store_load_offline(a->home, base ? base : "", &tmp, doc, err) != 0) return -1;
        item_free(&tmp);
        return 0;
    }
    if (strcmp(kind, "tt_micro") == 0) {
        text_parse_toutiao_micro(item, doc, err);
        if (doc->nparas == 0) {
            *err = xstrdup("内容为空");
            doc_free(doc);
            return -1;
        }
        ensure_doc_title(doc, item);
        return 0;
    }
    if (strcmp(kind, "qq") == 0) {
        HttpRequest req;
        FetchResp resp;
        sources_build_qq_article_request(item, &req);
        if (http_get(a, &req, &resp, err) != 0) return -1;
        text_parse_qq_article(resp.body ? resp.body : "", item, doc, err);
        fetch_resp_free(&resp);
        if (doc->nparas == 0) {
            *err = xstrdup("正文解析失败，可能页面结构已变更");
            doc_free(doc);
            return -1;
        }
        ensure_doc_title(doc, item);
        return 0;
    }
    if (strcmp(kind, "tt_article") == 0) {
        HttpRequest req;
        FetchResp resp;
        sources_build_tt_article_request(item, &req);
        if (http_get(a, &req, &resp, err) != 0) return -1;
        text_parse_toutiao_article(resp.body ? resp.body : "", item, doc, err);
        fetch_resp_free(&resp);
        if (doc->nparas == 0) {
            *err = xstrdup("正文解析失败，可能页面结构已变更");
            doc_free(doc);
            return -1;
        }
        ensure_doc_title(doc, item);
        return 0;
    }
    if (strcmp(kind, "tt_topic") == 0) {
        HttpRequest hreq, freq;
        FetchResp hresp, fresp;
        sources_build_topic_requests(item, &hreq, &freq);
        if (http_get(a, &hreq, &hresp, err) != 0) return -1;
        if (http_get(a, &freq, &fresp, err) != 0) {
            fetch_resp_free(&hresp);
            return -1;
        }
        int rc = text_parse_toutiao_topic(hresp.body ? hresp.body : "", hresp.len,
                                          fresp.body ? fresp.body : "", fresp.len, item, doc, err);
        fetch_resp_free(&hresp);
        fetch_resp_free(&fresp);
        if (rc != 0) return -1;
        if (doc->nparas == 0) {
            *err = xstrdup("该话题暂无文字内容");
            doc_free(doc);
            return -1;
        }
        ensure_doc_title(doc, item);
        return 0;
    }
    *err = xstrdup("未知文章类型");
    return -1;
}

/* ------------------------------------------------------------------ */
/* 阅读页排版（按屏幕高度切成多页）                                       */
/* ------------------------------------------------------------------ */

static void free_rpages(App *a) {
    for (int i = 0; i < a->nrpages; i++) {
        RPage *p = &a->rpages[i];
        for (int k = 0; k < p->n; k++) free(p->lines[k].text);
        free(p->lines);
    }
    free(a->rpages);
    a->rpages = NULL;
    a->nrpages = 0;
    a->rpages_cap = 0;
}

typedef struct {
    App *a;
    RPage *pg;
    int y;
    int top, bottom;
} RB;

static RPage *rb_newpage(RB *b) {
    App *a = b->a;
    if (a->nrpages == a->rpages_cap) {
        a->rpages_cap = a->rpages_cap ? a->rpages_cap * 2 : 8;
        a->rpages = xrealloc(a->rpages, (size_t)a->rpages_cap * sizeof(RPage));
    }
    RPage *p = &a->rpages[a->nrpages++];
    memset(p, 0, sizeof(*p));
    b->pg = p;
    b->y = b->top;
    return p;
}

static void rp_push(RPage *p, RLine ln) {
    if (p->n == p->cap) {
        p->cap = p->cap ? p->cap * 2 : 16;
        p->lines = xrealloc(p->lines, (size_t)p->cap * sizeof(RLine));
    }
    p->lines[p->n++] = ln;
}

static void rb_ensure(RB *b, int line_h) {
    if (b->pg && b->y + line_h > b->bottom && b->pg->n > 0) rb_newpage(b);
}

static void rb_add_wrapped(RB *b, const char *text, int px_u, int bold, int gray, int line_h_u,
                           int gap_after_u) {
    App *a = b->a;
    if (!text || !*text) return;
    int px = ui_u(&a->ui, (float)px_u);
    if (px < 7) px = 7;
    int max_w = a->canvas.w - 2 * ui_u(&a->ui, (float)PAGE_M);
    if (max_w < px) max_w = px;
    WrapLines wl;
    wrap_lines_init(&wl);
    wrap_text(a->font, text, strlen(text), px, bold, max_w, &wl);
    for (int i = 0; i < wl.n; i++) {
        rb_ensure(b, line_h_u);
        RLine ln;
        memset(&ln, 0, sizeof(ln));
        ln.type = 0;
        ln.text = xstrdup(wl.lines[i]);
        ln.x = PAGE_M;
        ln.y = b->y + line_h_u / 2 + (int)lroundf((float)px_u * 0.35f);
        ln.px = px;
        ln.bold = bold;
        ln.gray = gray;
        ln.line_h = line_h_u;
        rp_push(b->pg, ln);
        b->y += line_h_u;
    }
    wrap_lines_free(&wl);
    if (gap_after_u > 0) b->y += gap_after_u;
}

static void rb_add_rule(RB *b, int before_u, int after_u, int gray) {
    if (b->pg && b->y + before_u + 2 > b->bottom && b->pg->n > 0) rb_newpage(b);
    b->y += before_u;
    RLine ln;
    memset(&ln, 0, sizeof(ln));
    ln.type = 1;
    ln.x = PAGE_M;
    ln.w = CONTENT_W;
    ln.y = b->y;
    ln.gray = gray;
    rp_push(b->pg, ln);
    b->y += 2 + after_u;
}

/* 字号限定在预设档位：越界钳到首尾，其余取最接近的一档（等距时取更小的一档） */
static int clamp_font_pct(int v) {
    if (v <= FONT_PRESETS[0]) return FONT_PRESETS[0];
    if (v >= FONT_PRESETS[FONT_PRESET_N - 1]) return FONT_PRESETS[FONT_PRESET_N - 1];
    int best = FONT_PRESETS[0];
    int bd = abs(v - best);
    for (int i = 1; i < FONT_PRESET_N; i++) {
        int d = abs(v - FONT_PRESETS[i]);
        if (d < bd) {
            bd = d;
            best = FONT_PRESETS[i];
        }
    }
    return best;
}

/* 阅读字号：把 100% 时的设计单位尺寸按当前百分比缩放 */
static int fs_u(const App *a, int base_u) {
    int pct = a->font_pct > 0 ? a->font_pct : FONT_PCT_DEFAULT;
    int v = (base_u * pct + 50) / 100;
    if (v < 8) v = 8;
    return v;
}

/* 阅读页标题的字重风格：至少粗体；用户选择「特粗」时标题同样用特粗 */
static int reader_title_style(const App *a) {
    return a->font_weight >= 4 ? FONT_STYLE_HEAVY : FONT_STYLE_BOLD;
}

/* 设置文件：<home>/settings.txt，逐行 key=value
 *   reader_font=80                 阅读字号百分比（预设档位）
 *   reader_weight=1                阅读字体粗细（0 细 / 1 常规 / 2 中粗 / 3 粗 / 4 特粗）
 *   reader_font_path=/path/x.otf   自定义字体（内置字体不写这一行） */
static int clamp_font_weight(int v) {
    if (v < 0) return 0;
    if (v >= FONT_WEIGHT_N) return FONT_WEIGHT_N - 1;
    return v;
}

static void load_settings(App *a) {
    a->font_pct = FONT_PCT_DEFAULT;
    a->font_weight = FONT_WEIGHT_DEFAULT;
    char *path = path_join(a->home, "settings.txt");
    size_t len = 0;
    char *txt = read_file(path, &len);
    free(path);
    if (!txt) return;
    char *saved_font = NULL;
    char *p = txt;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        size_t l = strlen(p);
        while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == ' ' || p[l - 1] == '\t')) p[--l] = '\0';
        if (strncmp(p, "reader_font=", 12) == 0) {
            a->font_pct = clamp_font_pct(atoi(p + 12));
        } else if (strncmp(p, "reader_weight=", 14) == 0) {
            a->font_weight = clamp_font_weight(atoi(p + 14));
        } else if (strncmp(p, "reader_font_path=", 17) == 0 && p[17]) {
            free(saved_font);
            saved_font = xstrdup(p + 17);
        }
        if (!nl) break;
        p = nl + 1;
    }
    free(txt);
    /* 上次选过的自定义字体还在就用它；文件被删或损坏则回退到内置字体 */
    if (saved_font && *saved_font && strcmp(saved_font, a->font_path) != 0) {
        char *bold = font_bold_sibling(saved_font);
        Font *nf = font_load(saved_font, bold);
        free(bold);
        if (font_ready(nf)) {
            a->font = nf;
            a->font_owned = nf;
            free(a->font_path);
            a->font_path = xstrdup(saved_font);
            free(a->font_name);
            a->font_name = font_display_name(saved_font, font_is_bundled(a, saved_font));
        } else {
            font_free(nf);
        }
    }
    free(saved_font);
}

static void save_settings(const App *a) {
    char *path = path_join(a->home, "settings.txt");
    Buf b;
    buf_init(&b);
    buf_printf(&b, "reader_font=%d\n", a->font_pct);
    buf_printf(&b, "reader_weight=%d\n", clamp_font_weight(a->font_weight));
    if (a->font_path && *a->font_path && !font_is_bundled(a, a->font_path))
        buf_printf(&b, "reader_font_path=%s\n", a->font_path);
    if (b.s) write_file(path, b.s, b.len);
    buf_free(&b);
    free(path);
}

/* 关闭/清空当前列表缓存（回到书架、唤醒、重新进入热榜/板块前都会清掉，保证重新请求最新资源） */
static void reset_list_cache(App *a) {
    itemlist_free(&a->items);
    itemlist_init(&a->items);
    a->feed = NULL;
    a->list_offline = 0;
    a->list_from = 0;
    free(a->list_title);
    a->list_title = NULL;
    memset(&a->cursor, 0, sizeof(a->cursor));
    a->has_more = 0;
    a->list_page = 0;
    a->list_pages = 0;
    a->list_updated[0] = '\0';
    a->list_fetched_at = 0;
}

static void reset_reader(App *a) {
    free_rpages(a);
    doc_free(&a->rdoc);
    doc_init(&a->rdoc);
    a->reader_index = -1;
    a->reader_page = 0;
    a->reader_panel = 0;
    a->settings_tab = 0;
    a->reader_saved = 0;
}

static void build_reader_pages(App *a, const Item *item, Doc *doc) {
    free_rpages(a);
    RB b;
    memset(&b, 0, sizeof(b));
    b.a = a;
    b.top = 88;
    b.bottom = app_hu(a) - 58; /* 底部预留页脚（页码）位置 */
    if (b.bottom < b.top + 80) b.bottom = b.top + 80;
    rb_newpage(&b);

    int body_style = font_weight_style(a->font_weight);
    int title_style = reader_title_style(a);
    if (doc->title && *doc->title)
        rb_add_wrapped(&b, doc->title, fs_u(a, 34), title_style, G_INK, fs_u(a, 52), fs_u(a, 6));
    char *meta = text_meta_line(item, doc);
    if (meta && *meta)
        rb_add_wrapped(&b, meta, fs_u(a, 19), body_style, G_INK, fs_u(a, 32), fs_u(a, 4));
    free(meta);
    rb_add_rule(&b, fs_u(a, 8), fs_u(a, 20), G_INK);

    if (doc->abstract && *doc->abstract) {
        const char *first = (doc->nparas > 0 && doc->paras[0]) ? doc->paras[0] : "";
        int dup = strlen(first) >= 12 && strncmp(doc->abstract, first, 12) == 0;
        if (!dup) {
            Buf bb;
            buf_init(&bb);
            buf_puts(&bb, "【导读】");
            buf_puts(&bb, doc->abstract);
            rb_add_wrapped(&b, bb.s ? bb.s : "", fs_u(a, 24), body_style, G_INK, fs_u(a, 43),
                           fs_u(a, 20));
            buf_free(&bb);
        }
    }
    for (int i = 0; i < doc->nparas; i++) {
        const char *p = doc->paras[i];
        if (!p || !*p) continue;
        rb_add_wrapped(&b, p, fs_u(a, 27), body_style, G_INK, fs_u(a, 47), fs_u(a, 20));
    }
    if (a->nrpages == 0) rb_newpage(&b);
}

/* 阅读位置锚点：字号/字体变化后重排并尽量停留在原来的文字位置：
   优先找页首整行，其次按前 3 个字符找，最后按比例估算 */
typedef struct {
    char *anchor;
    char *prefix;
    int page, total;
} ReadAnchor;

static char *utf8_prefix(const char *s, int max_cp) {
    if (!s || !*s) return NULL;
    size_t i = 0, len = strlen(s);
    int n = 0;
    while (i < len && n < max_cp) {
        int cp = 0;
        int k = utf8_decode(s + i, &cp);
        if (k <= 0) break;
        i += (size_t)k;
        n++;
    }
    if (i == 0) return NULL;
    return xstrndup(s, i);
}

static void read_anchor_capture(App *a, ReadAnchor *an) {
    memset(an, 0, sizeof(*an));
    an->page = a->reader_page;
    an->total = a->nrpages;
    if (a->reader_index < 0 || a->reader_index >= a->items.n) return;
    if (an->page < 0 || an->page >= a->nrpages) return;
    RPage *p = &a->rpages[an->page];
    for (int i = 0; i < p->n; i++) {
        if (p->lines[i].type == 0 && p->lines[i].text && *p->lines[i].text) {
            an->anchor = xstrdup(p->lines[i].text);
            an->prefix = utf8_prefix(p->lines[i].text, 3);
            break;
        }
    }
}

static void read_anchor_free(ReadAnchor *an) {
    free(an->anchor);
    free(an->prefix);
    an->anchor = NULL;
    an->prefix = NULL;
}

static int read_anchor_page(App *a, const ReadAnchor *an) {
    int page = -1;
    if (an->anchor) {
        for (int i = 0; i < a->nrpages && page < 0; i++)
            for (int k = 0; k < a->rpages[i].n; k++) {
                RLine *ln = &a->rpages[i].lines[k];
                if (ln->type == 0 && ln->text && strcmp(ln->text, an->anchor) == 0) {
                    page = i;
                    break;
                }
            }
    }
    if (page < 0 && an->prefix) {
        size_t plen = strlen(an->prefix);
        for (int i = 0; i < a->nrpages && page < 0; i++)
            for (int k = 0; k < a->rpages[i].n; k++) {
                RLine *ln = &a->rpages[i].lines[k];
                if (ln->type == 0 && ln->text && strncmp(ln->text, an->prefix, plen) == 0) {
                    page = i;
                    break;
                }
            }
    }
    if (page < 0) {
        if (an->total > 1 && an->page > 0)
            page = (int)lroundf((float)an->page * (float)a->nrpages / (float)an->total);
        else
            page = 0;
    }
    if (page < 0) page = 0;
    if (page >= a->nrpages) page = a->nrpages - 1;
    return page;
}

static void apply_font_pct(App *a, int new_pct) {
    new_pct = clamp_font_pct(new_pct);
    if (new_pct == a->font_pct) return;
    if (a->reader_index < 0 || a->reader_index >= a->items.n) {
        a->font_pct = new_pct;
        save_settings(a);
        return;
    }
    ReadAnchor an;
    read_anchor_capture(a, &an);
    int old_pct = a->font_pct;
    a->font_pct = new_pct;
    build_reader_pages(a, &a->items.v[a->reader_index], &a->rdoc);
    if (a->nrpages == 0) { /* 理论上不会发生，兜底回滚 */
        a->font_pct = old_pct;
        build_reader_pages(a, &a->items.v[a->reader_index], &a->rdoc);
        read_anchor_free(&an);
        return;
    }
    a->reader_page = read_anchor_page(a, &an);
    save_settings(a);
    read_anchor_free(&an);
}

/* 切换字体粗细：重排当前文章并尽量保持阅读位置，写 settings.txt。
   粗细档位 0 细 / 1 常规 / 2 中粗 / 3 粗 / 4 特粗；无需重新加载字体文件。 */
static void apply_font_weight(App *a, int new_weight) {
    new_weight = clamp_font_weight(new_weight);
    if (new_weight == a->font_weight) return;
    if (a->reader_index < 0 || a->reader_index >= a->items.n) {
        a->font_weight = new_weight;
        save_settings(a);
        return;
    }
    ReadAnchor an;
    read_anchor_capture(a, &an);
    int old_weight = a->font_weight;
    a->font_weight = new_weight;
    build_reader_pages(a, &a->items.v[a->reader_index], &a->rdoc);
    if (a->nrpages == 0) {
        a->font_weight = old_weight;
        build_reader_pages(a, &a->items.v[a->reader_index], &a->rdoc);
        read_anchor_free(&an);
        return;
    }
    a->reader_page = read_anchor_page(a, &an);
    save_settings(a);
    read_anchor_free(&an);
}

/* 切换字体：加载新字体（同族 Bold 自动配对）→ 替换并重排保位置 → 写 settings.txt。
   返回 0 成功（含已是当前字体），-1 加载失败（保持原字体不变）。 */
static int apply_font_face(App *a, int idx) {
    if (idx < 0 || idx >= a->font_catalog.n) return -1;
    FontEntry *e = &a->font_catalog.v[idx];
    if (a->font_path && strcmp(e->path, a->font_path) == 0) return 0;
    char *bold = font_bold_sibling(e->path);
    Font *nf = font_load(e->path, bold);
    free(bold);
    if (!font_ready(nf)) {
        font_free(nf);
        return -1;
    }
    int has_reader = a->reader_index >= 0 && a->reader_index < a->items.n;
    ReadAnchor an;
    if (has_reader) read_anchor_capture(a, &an);
    else memset(&an, 0, sizeof(an));
    Font *old_font = a->font;
    Font *old_owned = a->font_owned;
    char *old_path = a->font_path;
    char *old_name = a->font_name;
    a->font = nf;
    a->font_owned = nf;
    a->font_path = xstrdup(e->path);
    a->font_name = font_display_name(e->path, font_is_bundled(a, e->path));
    ui_init(&a->ui, &a->canvas, nf);
    if (has_reader) build_reader_pages(a, &a->items.v[a->reader_index], &a->rdoc);
    if (has_reader && a->nrpages == 0) {
        /* 极罕见：新字体排不出任何页，回滚到旧字体 */
        a->font = old_font;
        a->font_owned = old_owned;
        a->font_path = old_path;
        a->font_name = old_name;
        ui_init(&a->ui, &a->canvas, old_font);
        build_reader_pages(a, &a->items.v[a->reader_index], &a->rdoc);
        font_free(nf);
        read_anchor_free(&an);
        return -1;
    }
    free(old_path);
    free(old_name);
    if (old_owned) font_free(old_owned);
    if (has_reader) {
        a->reader_page = read_anchor_page(a, &an);
        read_anchor_free(&an);
    }
    save_settings(a);
    return 0;
}

/* 首次打开「选择字体」时扫描各字体目录并缓存；NEWSREADER_FONT_DIRS 可追加目录（冒号分隔） */
static void ensure_font_catalog(App *a) {
    if (a->font_catalog_loaded) return;
    font_catalog_scan(&a->font_catalog, a->font_dir, getenv("NEWSREADER_FONT_DIRS"));
    a->font_catalog_loaded = 1;
}

/* ------------------------------------------------------------------ */
/* 离线文章                                                              */
/* ------------------------------------------------------------------ */

void app_reload_offline(App *a) {
    offline_list_free(&a->offline);
    store_list_offline(a->home, &a->offline);
    a->offline_loaded = 1;
}

static void offline_to_items(App *a) {
    itemlist_free(&a->items);
    itemlist_init(&a->items);
    for (int i = 0; i < a->offline.n; i++) {
        OfflineEntry *e = &a->offline.v[i];
        Item it;
        memset(&it, 0, sizeof(it));
        it.kind = xstrdup("offline");
        it.id = xstrdup(e->base ? e->base : "");
        it.offline_base = xstrdup(e->base ? e->base : "");
        it.title = xstrdup(e->title ? e->title : "");
        it.source = xstrdup(e->source ? e->source : "");
        it.time_text = xstrdup("");
        itemlist_push(&a->items, it);
    }
}

/* ------------------------------------------------------------------ */
/* 动作                                                                  */
/* ------------------------------------------------------------------ */

static void open_feed(App *a, const Feed *feed, int from) {
    if (!feed) return;
    /* 每次进入热榜/板块都先清掉旧列表与旧阅读状态，重新请求第一页最新资源 */
    reset_list_cache(a);
    reset_reader(a);
    modal_loading_overlay(a, "%s", feed->title ? feed->title : "正在加载…");
    app_render(a);
    Cursor c;
    memset(&c, 0, sizeof(c));
    ItemList out;
    itemlist_init(&out);
    Cursor next = c;
    int has_more = 0;
    char *err = NULL;
    if (fetch_next(a, feed, c, NULL, &out, &next, &has_more, &err) != 0) {
        itemlist_free(&out);
        modal_close(a);
        fprintf(stderr, "newsreader: %s 请求失败：%s\n", feed->title ? feed->title : "列表",
                err && *err ? err : "未知错误");
        modal_message(a, "加载失败：%s", err && *err ? err : "请检查网络后重试");
        free(err);
        app_render(a);
        return;
    }
    if (out.n == 0) {
        itemlist_free(&out);
        modal_close(a);
        toast_set(a, "该板块暂时没有可读文章");
        app_render(a);
        return;
    }
    itemlist_free(&a->items);
    a->items = out;
    a->feed = feed;
    a->list_offline = 0;
    a->list_from = from;
    free(a->list_title);
    a->list_title = xstrdup(feed->title ? feed->title : "");
    a->cursor = next;
    a->has_more = has_more;
    a->list_page = 0;
    {
        format_local_now(a->list_updated, sizeof(a->list_updated));
        a->list_fetched_at = app_now(a);
        const char *t1 = a->items.n > 0 && a->items.v[0].title ? a->items.v[0].title : "";
        const char *t10 = a->items.n >= 10 && a->items.v[9].title ? a->items.v[9].title : "";
        fprintf(stderr, "newsreader: %s 重新请求成功：%d 条，更新于 %s，首条：%s，第10条：%s\n",
                a->list_title ? a->list_title : "列表", a->items.n, a->list_updated, t1, t10);
    }
    a->screen = SCREEN_LIST;
    modal_close(a);
    app_render(a);
}

static void load_more(App *a) {
    if (a->list_offline) return;
    if (!a->has_more || !a->feed) {
        toast_set(a, "没有更多内容了");
        app_render(a);
        return;
    }
    modal_loading_overlay(a, "%s", a->list_title ? a->list_title : "正在加载更多…");
    app_render(a);
    int before = a->items.n;
    ItemList out;
    itemlist_init(&out);
    Cursor next = a->cursor;
    int has_more = 0;
    char *err = NULL;
    if (fetch_next(a, a->feed, a->cursor, &a->items, &out, &next, &has_more, &err) != 0) {
        itemlist_free(&out);
        modal_close(a);
        modal_message(a, "加载失败：%s", err && *err ? err : "请检查网络后重试");
        free(err);
        app_render(a);
        return;
    }
    modal_close(a);
    a->cursor = next;
    a->has_more = has_more;
    if (out.n == 0) {
        toast_set(a, "没有更多内容了");
        app_render(a);
        return;
    }
    for (int i = 0; i < out.n; i++) itemlist_push(&a->items, out.v[i]);
    free(out.v);
    int rows = a->list_rows > 0 ? a->list_rows : 1;
    a->list_page = before / rows;
    app_render(a);
}

static void open_article(App *a, int idx) {
    if (idx < 0 || idx >= a->items.n) return;
    Item *item = &a->items.v[idx];
    const char *kind = item->kind ? item->kind : "";
    int needs_net = strcmp(kind, "tt_micro") != 0 && strcmp(kind, "offline") != 0;
    if (needs_net) {
        modal_loading_overlay(a, "正在加载正文…");
        app_render(a);
    }
    Doc doc;
    doc_init(&doc);
    char *err = NULL;
    if (load_detail(a, item, &doc, &err) != 0) {
        doc_free(&doc);
        modal_close(a);
        modal_message(a, "加载失败：%s", err && *err ? err : "请检查网络后重试");
        free(err);
        app_render(a);
        return;
    }
    doc_free(&a->rdoc);
    a->rdoc = doc;
    build_reader_pages(a, item, &a->rdoc);
    a->reader_index = idx;
    a->reader_page = 0;
    a->reader_saved = strcmp(kind, "offline") == 0;
    a->reader_panel = 0;
    a->screen = SCREEN_READER;
    modal_close(a);
    app_render(a);
}

static void article_nav(App *a, int delta) {
    int ni = a->reader_index + delta;
    if (ni < 0) {
        toast_set(a, "已经是第一篇了");
        app_render(a);
        return;
    }
    if (ni >= a->items.n) {
        if (a->list_offline || !a->has_more || !a->feed) {
            toast_set(a, "已经是最后一篇了");
            app_render(a);
            return;
        }
        modal_loading_overlay(a, "正在加载更多…");
        app_render(a);
        int before = a->items.n;
        ItemList out;
        itemlist_init(&out);
        Cursor next = a->cursor;
        int has_more = 0;
        char *err = NULL;
        int rc = fetch_next(a, a->feed, a->cursor, &a->items, &out, &next, &has_more, &err);
        modal_close(a);
        a->cursor = next;
        a->has_more = has_more;
        if (rc != 0) {
            itemlist_free(&out);
            modal_message(a, "加载失败：%s", err && *err ? err : "请检查网络后重试");
            free(err);
            app_render(a);
            return;
        }
        if (out.n == 0) {
            itemlist_free(&out);
            toast_set(a, "没有更多内容了");
            app_render(a);
            return;
        }
        for (int i = 0; i < out.n; i++) itemlist_push(&a->items, out.v[i]);
        free(out.v);
        ni = before;
    }
    open_article(a, ni);
}

static void save_current(App *a) {
    if (a->reader_index < 0 || a->reader_index >= a->items.n) return;
    Item *item = &a->items.v[a->reader_index];
    if (item->kind && strcmp(item->kind, "offline") == 0) {
        toast_set(a, "这篇文章已在离线文章里");
        app_render(a);
        return;
    }
    char *base = NULL, *err = NULL;
    if (store_save_article(a->home, item, &a->rdoc, &base, &err) != 0) {
        modal_message(a, "保存失败：%s", err && *err ? err : "未知错误");
        free(err);
        app_render(a);
        return;
    }
    free(base);
    a->reader_saved = 1;
    app_reload_offline(a);
    toast_set(a, "已保存到离线文章");
    app_render(a);
}

static void open_offline_list(App *a) {
    app_reload_offline(a);
    offline_to_items(a);
    a->list_offline = 1;
    a->feed = NULL;
    a->list_from = 0;
    free(a->list_title);
    a->list_title = xstrdup("离线文章");
    memset(&a->cursor, 0, sizeof(a->cursor));
    a->has_more = 0;
    a->list_page = 0;
    a->screen = SCREEN_LIST;
    a->need_full = 0;
    app_render(a);
}

static void go_back(App *a) {
    if (a->screen == SCREEN_READER && a->reader_panel) {
        a->reader_panel = 0;
        a->need_full = 0;
        app_render(a);
        return;
    }
    if (a->screen == SCREEN_READER) {
        a->screen = SCREEN_LIST;
        a->need_full = 0;
        app_render(a);
    } else if (a->screen == SCREEN_LIST || a->screen == SCREEN_CHANNELS) {
        a->screen = SCREEN_HOME;
        a->need_full = 0;
        app_render(a);
    } else {
        a->quit = 1;
    }
}

static void app_dispatch(App *a, int action, int arg) {
    switch (action) {
        case ACT_OPEN_FEED: {
            int prov = arg / 100;
            int idx = arg % 100;
            int n = 0;
            const Feed *feeds = NULL;
            if (prov == 0) feeds = sources_qq_feeds(&n);
            else if (prov == 1) feeds = sources_tt_feeds(&n);
            if (!feeds || idx < 0 || idx >= n) {
                app_render(a);
                return;
            }
            open_feed(a, &feeds[idx], idx > 0 ? 1 : 0);
            return;
        }
        case ACT_OPEN_CHANNELS:
            a->channels_tab = arg == 1 ? 1 : 0;
            a->channels_page = 0;
            a->screen = SCREEN_CHANNELS;
            a->need_full = 0;
            app_render(a);
            return;
        case ACT_CHANNELS_TAB:
            if (a->channels_tab != (arg == 1 ? 1 : 0)) {
                a->channels_tab = arg == 1 ? 1 : 0;
                a->channels_page = 0;
            }
            a->need_full = 0;
            app_render(a);
            return;
        case ACT_CHANNELS_PREV:
        case ACT_CHANNELS_NEXT: {
            int n = 0;
            if (a->channels_tab == 1) sources_tt_sections(&n);
            else sources_qq_sections(&n);
            int per = a->channels_per > 0 ? a->channels_per : 10;
            int pages = (n + per - 1) / per;
            if (pages < 1) pages = 1;
            int p = a->channels_page;
            if (action == ACT_CHANNELS_PREV && p > 0) p--;
            if (action == ACT_CHANNELS_NEXT && p < pages - 1) p++;
            if (p != a->channels_page) {
                a->channels_page = p;
                a->need_full = 0;
            }
            app_render(a);
            return;
        }
        case ACT_LIST_ROW:
            open_article(a, arg);
            return;
        case ACT_LIST_PREV:
        case ACT_LIST_NEXT: {
            int pages = a->list_pages > 0 ? a->list_pages : 1;
            int p = a->list_page;
            if (action == ACT_LIST_PREV && p > 0) p--;
            if (action == ACT_LIST_NEXT && p < pages - 1) p++;
            if (p != a->list_page) {
                a->list_page = p;
                a->need_full = 0;
            }
            app_render(a);
            return;
        }
        case ACT_LIST_LOADMORE:
            load_more(a);
            return;
        case ACT_LIST_REFRESH:
            if (!a->list_offline && a->feed) open_feed(a, a->feed, a->list_from);
            return;
        case ACT_BACK:
            go_back(a);
            return;
        case ACT_REFRESH:
            app_render(a);
            return;
        case ACT_READER_TAP:
        case ACT_READER_NEXT:
            if (a->reader_panel) {
                a->reader_panel = 0;
                a->need_full = 0;
            }
            if (a->reader_page + 1 < a->nrpages) {
                a->reader_page++;
                a->need_full = 0;
                app_render(a);
            } else {
                article_nav(a, 1);
            }
            return;
        case ACT_READER_PREV:
            if (a->reader_panel) {
                a->reader_panel = 0;
                a->need_full = 0;
            }
            if (a->reader_page > 0) {
                a->reader_page--;
                a->need_full = 0;
                app_render(a);
            } else {
                article_nav(a, -1);
            }
            return;
        case ACT_READER_PREV_ARTICLE:
        case ACT_READER_NEXT_ARTICLE:
            /* 菜单里的「上一篇 / 下一篇」：直接切换文章，而不是翻页 */
            a->reader_panel = 0;
            a->need_full = 0;
            article_nav(a, action == ACT_READER_NEXT_ARTICLE ? 1 : -1);
            return;
        case ACT_SAVE:
            a->reader_panel = 0;
            save_current(a);
            return;
        case ACT_READER_MENU:
            if (a->screen != SCREEN_READER) {
                app_render(a);
                return;
            }
            a->reader_panel = a->reader_panel ? 0 : 1;
            a->need_full = 0;
            app_render(a);
            return;
        case ACT_READER_PANEL_CLOSE:
            a->reader_panel = 0;
            a->need_full = 0;
            app_render(a);
            return;
        case ACT_SETTINGS_OPEN:
            if (a->screen != SCREEN_READER) {
                app_render(a);
                return;
            }
            a->reader_panel = 2;
            a->settings_tab = 0;
            a->need_full = 0;
            app_render(a);
            return;
        case ACT_SETTINGS_TAB: {
            if (a->screen != SCREEN_READER) {
                app_render(a);
                return;
            }
            int tab = arg;
            if (tab < 0 || tab > 2) tab = 0;
            a->reader_panel = 2;
            a->settings_tab = tab;
            if (tab == 2) {
                a->fontface_page = 0;
                if (!a->font_catalog_loaded) {
                    modal_loading(a, "正在扫描字体…");
                    app_render(a);
                    ensure_font_catalog(a);
                    modal_close(a);
                }
            }
            a->need_full = 0;
            app_render(a);
            return;
        }
        case ACT_FONT_PICK:
            a->reader_panel = 2; /* 留在统一设置面板内，方便继续调粗细/字体 */
            apply_font_pct(a, arg);
            a->need_full = 0;
            app_render(a);
            return;
        case ACT_FONT_WEIGHT_PICK:
            a->reader_panel = 2;
            apply_font_weight(a, arg);
            a->need_full = 0;
            app_render(a);
            return;
        case ACT_FONT_FACE_PREV:
        case ACT_FONT_FACE_NEXT: {
            int rows = a->fontface_rows > 0 ? a->fontface_rows : 9;
            int n = a->font_catalog.n;
            int pages = (n + rows - 1) / rows;
            if (pages < 1) pages = 1;
            int p = a->fontface_page;
            if (action == ACT_FONT_FACE_PREV && p > 0) p--;
            if (action == ACT_FONT_FACE_NEXT && p < pages - 1) p++;
            if (p != a->fontface_page) {
                a->fontface_page = p;
                a->need_full = 0;
            }
            app_render(a);
            return;
        }
        case ACT_FONT_FACE_PICK: {
            if (arg < 0 || arg >= a->font_catalog.n) {
                app_render(a);
                return;
            }
            FontEntry *e = &a->font_catalog.v[arg];
            if (a->font_path && strcmp(e->path, a->font_path) == 0) {
                a->reader_panel = 2;
                a->need_full = 0;
                app_render(a);
                return;
            }
            char *ename = xstrdup(e->name ? e->name : "");
            a->reader_panel = 2;
            modal_loading_overlay(a, "正在加载字体…");
            app_render(a);
            int rc = apply_font_face(a, arg);
            modal_close(a);
            if (rc != 0) modal_message(a, "字体加载失败：%s", ename);
            free(ename);
            a->reader_panel = 2;
            a->need_full = 0;
            app_render(a);
            return;
        }
        case ACT_MODAL_CLOSE:
            modal_close(a);
            app_render(a);
            return;
        case ACT_OPEN_OFFLINE: {
            if (arg < 0 || arg >= a->offline.n) {
                app_render(a);
                return;
            }
            offline_to_items(a);
            a->list_offline = 1;
            a->feed = NULL;
            a->list_from = 0;
            free(a->list_title);
            a->list_title = xstrdup("离线文章");
            memset(&a->cursor, 0, sizeof(a->cursor));
            a->has_more = 0;
            a->list_page = 0;
            open_article(a, arg);
            return;
        }
        case ACT_OFFLINE_ALL:
            if (a->offline.n == 0) {
                toast_set(a, "还没有离线文章");
                app_render(a);
                return;
            }
            open_offline_list(a);
            return;
        case ACT_QUIT:
            a->quit = 1;
            return;
        default:
            app_render(a);
            return;
    }
}

/* ------------------------------------------------------------------ */
/* 渲染：公共部件                                                        */
/* ------------------------------------------------------------------ */

static void draw_topbar(App *a, const char *left, const char *center) {
    Canvas *c = &a->canvas;
    if (left && *left) {
        a_text(a, PAGE_M, 42, left, 22, 0, G_INK);
        add_hit(a, 16, 0, 184, 62, ACT_BACK, 0);
    }
    if (center && *center) ui_text_center(&a->ui, 300, 42, center, -1, 21, 0, G_SUB);
    canvas_hline(c, 0, c->w - 1, ui_u(&a->ui, 63.0f), G_LINE);
}

static void draw_bottom_pager(App *a, int prev_action, int next_action, int page, int pages) {
    Canvas *c = &a->canvas;
    Ui *ui = &a->ui;
    int hu = app_hu(a);
    int y0 = hu - 64;
    canvas_hline(c, 0, c->w - 1, ui_u(ui, (float)y0), G_LINE);
    if (page > 0) {
        a_text(a, PAGE_M, y0 + 41, "‹ 上一页", 22, 0, G_INK);
        add_hit(a, 16, y0, 184, 64, prev_action, 0);
    }
    if (page + 1 < pages) {
        ui_text_right(ui, 556, y0 + 41, "下一页 ›", -1, 22, 0, G_INK);
        add_hit(a, 400, y0, 184, 64, next_action, 0);
    }
    char buf[48];
    snprintf(buf, sizeof(buf), "%d / %d", page + 1, pages);
    ui_text_center(ui, 300, y0 + 41, buf, -1, 21, 0, G_SUB);
}

/* ------------------------------------------------------------------ */
/* 渲染：书架                                                            */
/* ------------------------------------------------------------------ */

/* 描边线宽：设计单位换算为像素，至少 min_px 像素 */
static int line_px(const Ui *ui, float u, int min_px) {
    int t = ui_u(ui, u);
    return t < min_px ? min_px : t;
}

/* 书架卡片：白底 + 灰色圆角边框（不再用灰色背景块）；左侧来源徽标为黑边黑字方框 */
static void draw_card(App *a, int y, const char *badge, const char *title, const char *sub,
                      int action, int arg) {
    Canvas *c = &a->canvas;
    Ui *ui = &a->ui;
    int x = PAGE_M, w = CONTENT_W, h = 92;
    canvas_round_frame(c, ui_u(ui, (float)x), ui_u(ui, (float)y), ui_u(ui, (float)w),
                       ui_u(ui, (float)h), ui_u(ui, 16), line_px(ui, 1.0f, 1), G_LINE);
    int bx = x + 20, by = y + 24, bs = 44;
    canvas_round_frame(c, ui_u(ui, (float)bx), ui_u(ui, (float)by), ui_u(ui, (float)bs),
                       ui_u(ui, (float)bs), ui_u(ui, 10), line_px(ui, 2.0f, 2), G_INK);
    ui_text_center(ui, bx + bs / 2, by + 31, badge, -1, 24, 1, G_INK);
    a_text(a, x + 82, y + 40, title, 28, 1, G_INK);
    ui_text_ellipsis(ui, x + 82, y + 69, sub, 18, 0, G_SUB, w - 82 - 34);
    ui_text_right(ui, x + w - 18, y + 58, "›", -1, 32, 0, G_MUTED);
    add_hit(a, x, y, w, h, action, arg);
}

static void draw_home(App *a) {
    Canvas *c = &a->canvas;
    Ui *ui = &a->ui;
    int hu = app_hu(a);
    if (!a->offline_loaded) app_reload_offline(a);

    a_text(a, PAGE_M, 92, "新闻", 44, 1, G_INK);
    a_text(a, PAGE_M, 128, "墨水屏原生新闻阅读 · 腾讯新闻 / 今日头条", 19, 0, G_SUB);
    ui_text_right(ui, 600 - PAGE_M, 92, "退出", -1, 20, 0, G_SUB);
    add_hit(a, 468, 58, 92, 56, ACT_QUIT, 0);

    int qq_secs = 0, tt_secs = 0;
    sources_qq_sections(&qq_secs);
    sources_tt_sections(&tt_secs);
    char sub[128];
    int y = 152;
    draw_card(a, y, "腾", "腾讯新闻 · 热榜", "实时热点榜 · 50 条", ACT_OPEN_FEED, 0 * 100 + 0);
    y += 104;
    snprintf(sub, sizeof(sub), "%d 个板块 · 要闻 国际 军事 财经 科技 …", qq_secs);
    draw_card(a, y, "腾", "腾讯新闻 · 板块", sub, ACT_OPEN_CHANNELS, 0);
    y += 104;
    draw_card(a, y, "头", "今日头条 · 热榜", "实时热点榜 · 50 条", ACT_OPEN_FEED, 1 * 100 + 0);
    y += 104;
    snprintf(sub, sizeof(sub), "%d 个板块 · 热点 财经 科技 体育 娱乐 …", tt_secs);
    draw_card(a, y, "头", "今日头条 · 板块", sub, ACT_OPEN_CHANNELS, 1);

    int oy = 590;
    a_text(a, PAGE_M, oy + 28, "离线文章", 24, 1, G_INK);
    char cnt[48];
    snprintf(cnt, sizeof(cnt), "%d 篇", a->offline.n);
    ui_text_right(ui, 556, oy + 28, cnt, -1, 18, 0, G_MUTED);
    canvas_hline(c, ui_u(ui, (float)PAGE_M), ui_u(ui, 556.0f) - 1, ui_u(ui, (float)(oy + 42)),
                 G_LINE);
    int list_top = oy + 54;
    if (a->offline.n == 0) {
        a_text(a, PAGE_M, list_top + 36, "还没有离线文章，阅读时点「保存离线」即可收藏", 20, 0, G_MUTED);
        return;
    }
    int avail = hu - 16 - list_top;
    int max_all = avail / 70;
    if (max_all < 1) max_all = 1;
    int max_with_all = (avail - 54) / 70;
    if (max_with_all < 0) max_with_all = 0;
    int shown;
    if (a->offline.n <= max_all) shown = a->offline.n;
    else shown = max_with_all;
    int yy = list_top;
    for (int i = 0; i < shown; i++) {
        OfflineEntry *e = &a->offline.v[i];
        ui_text_ellipsis(ui, PAGE_M, yy + 30, e->title && *e->title ? e->title : "(无标题)", 24, 0,
                         G_INK, CONTENT_W);
        const char *sm = (e->meta && *e->meta) ? e->meta : (e->source ? e->source : "");
        if (*sm) ui_text_ellipsis(ui, PAGE_M, yy + 56, sm, 17, 0, G_SUB, CONTENT_W);
        canvas_hline(c, ui_u(ui, (float)PAGE_M), ui_u(ui, 556.0f) - 1, ui_u(ui, (float)(yy + 68)),
                     G_LINE);
        add_hit(a, 20, yy, 560, 70, ACT_OPEN_OFFLINE, i);
        yy += 70;
    }
    if (a->offline.n > shown) {
        char all[64];
        snprintf(all, sizeof(all), "查看全部 %d 篇 ›", a->offline.n);
        a_text(a, PAGE_M, yy + 36, all, 22, 0, G_INK);
        add_hit(a, 20, yy, 560, 54, ACT_OFFLINE_ALL, 0);
    }
}

/* ------------------------------------------------------------------ */
/* 渲染：板块                                                            */
/* ------------------------------------------------------------------ */

static void draw_channels(App *a) {
    Canvas *c = &a->canvas;
    Ui *ui = &a->ui;
    int hu = app_hu(a);
    int tab = a->channels_tab == 1 ? 1 : 0;
    int n = 0;
    const Feed *secs = tab == 1 ? sources_tt_sections(&n) : sources_qq_sections(&n);
    draw_topbar(a, "‹ 书架", tab == 0 ? "腾讯新闻 · 板块" : "今日头条 · 板块");

    int ty = 78, th = 48, tw = 246;
    int tx[2] = {PAGE_M, 600 - PAGE_M - tw};
    for (int i = 0; i < 2; i++) {
        int active = (i == tab);
        /* 切换按钮：无背景块；选中 = 粗黑边框 + 粗体字，未选中 = 细灰边框 + 常规字 */
        canvas_round_frame(c, ui_u(ui, (float)tx[i]), ui_u(ui, (float)ty), ui_u(ui, (float)tw),
                           ui_u(ui, (float)th), ui_u(ui, (float)(th / 2)),
                           active ? line_px(ui, 2.0f, 2) : line_px(ui, 1.0f, 1),
                           active ? G_INK : G_LINE);
        ui_text_center(ui, tx[i] + tw / 2, ty + 32, i == 0 ? "腾讯新闻" : "今日头条", -1, 22,
                       active ? 1 : 0, G_INK);
        add_hit(a, tx[i], ty, tw, th, ACT_CHANNELS_TAB, i);
    }

    int gtop = ty + th + 18, gap = 12;
    int cellw = (CONTENT_W - gap) / 2, cellh = 92;
    int bottom_top = hu - 64;
    int rows = (bottom_top - 6 - gtop + gap) / (cellh + gap);
    if (rows < 1) rows = 1;
    if (rows > 6) rows = 6;
    int per = rows * 2;
    a->channels_per = per;
    int pages = (n + per - 1) / per;
    if (pages < 1) pages = 1;
    if (a->channels_page > pages - 1) a->channels_page = pages - 1;
    if (a->channels_page < 0) a->channels_page = 0;

    int start = a->channels_page * per;
    for (int k = 0; k < per && start + k < n; k++) {
        int col = k % 2, row = k / 2;
        int x = PAGE_M + col * (cellw + gap);
        int y = gtop + row * (cellh + gap);
        /* 板块格子：白底 + 灰色圆角边框 */
        canvas_round_frame(c, ui_u(ui, (float)x), ui_u(ui, (float)y), ui_u(ui, (float)cellw),
                           ui_u(ui, (float)cellh), ui_u(ui, 14), line_px(ui, 1.0f, 1), G_LINE);
        char num[16];
        snprintf(num, sizeof(num), "%02d", start + k + 1);
        a_text(a, x + 18, y + 30, num, 16, 0, G_MUTED);
        ui_text_ellipsis(ui, x + 18, y + 68, secs[start + k].name, 28, 0, G_INK, cellw - 52);
        ui_text_right(ui, x + cellw - 14, y + 58, "›", -1, 26, 0, G_MUTED);
        add_hit(a, x, y, cellw, cellh, ACT_OPEN_FEED, tab * 100 + 1 + start + k);
    }
    draw_bottom_pager(a, ACT_CHANNELS_PREV, ACT_CHANNELS_NEXT, a->channels_page, pages);
}

/* ------------------------------------------------------------------ */
/* 渲染：目录                                                            */
/* ------------------------------------------------------------------ */

static char *list_meta(const Item *it, const OfflineEntry *oe) {
    if (oe) return xstrdup((oe->meta && *oe->meta) ? oe->meta : (oe->source ? oe->source : ""));
    Buf b;
    buf_init(&b);
    int parts = 0;
    if (it->source && *it->source) {
        buf_puts(&b, it->source);
        parts++;
    }
    if (it->time_text && *it->time_text) {
        if (parts) buf_puts(&b, " · ");
        buf_puts(&b, it->time_text);
        parts++;
    }
    if (it->hot > 0) {
        char hb[32];
        format_hot(it->hot, hb, sizeof(hb));
        if (parts) buf_puts(&b, " · ");
        buf_printf(&b, "%s 热度", hb);
        parts++;
    }
    if (it->kind) {
        if (strcmp(it->kind, "tt_micro") == 0) {
            if (parts) buf_puts(&b, " · ");
            buf_puts(&b, "微头条");
            parts++;
        } else if (strcmp(it->kind, "tt_topic") == 0) {
            const char *lab = "";
            if (it->label && strcmp(it->label, "hot") == 0) lab = "热";
            else if (it->label && strcmp(it->label, "new") == 0) lab = "新";
            if (*lab) {
                if (parts) buf_puts(&b, " · ");
                buf_puts(&b, lab);
                parts++;
            }
        }
    }
    if (!parts) buf_puts(&b, "文章");
    return buf_detach(&b);
}

static void draw_list_row(App *a, const Item *it, const OfflineEntry *oe, int idx, int y,
                          int row_h) {
    Ui *ui = &a->ui;
    Canvas *c = &a->canvas;
    char num[16];
    snprintf(num, sizeof(num), "%d", idx + 1);
    int pad = row_h - 50;
    if (pad < 8) pad = 8;
    int top = y + pad / 2;
    int title_base = top + 24, meta_base = top + 47;
    a_text(a, PAGE_M, title_base - 2, num, 17, 1, G_INK);
    int tx = PAGE_M + 34, tw = 600 - PAGE_M - tx;
    ui_text_ellipsis(ui, tx, title_base, it->title ? it->title : "", 22, 0, G_INK, tw);
    char *meta = list_meta(it, oe);
    ui_text_ellipsis(ui, tx, meta_base, meta, 14, 0, G_SUB, tw);
    free(meta);
    canvas_hline(c, ui_u(ui, (float)PAGE_M), ui_u(ui, 556.0f) - 1,
                 ui_u(ui, (float)(y + row_h - 2)), G_LINE);
    add_hit(a, 16, y, 568, row_h, ACT_LIST_ROW, idx);
}

static void draw_loadmore_row(App *a, int loaded, int y, int row_h) {
    Canvas *c = &a->canvas;
    Ui *ui = &a->ui;
    int pad = row_h - 50;
    if (pad < 8) pad = 8;
    int top = y + pad / 2;
    a_text(a, PAGE_M + 34, top + 24, "加载更多…", 21, 1, G_INK);
    char buf[64];
    snprintf(buf, sizeof(buf), "已加载 %d 条 · 点按继续加载", loaded);
    a_text(a, PAGE_M + 34, top + 47, buf, 14, 0, G_SUB);
    canvas_hline(c, ui_u(ui, (float)PAGE_M), ui_u(ui, 556.0f) - 1,
                 ui_u(ui, (float)(y + row_h - 2)), G_LINE);
    add_hit(a, 16, y, 568, row_h, ACT_LIST_LOADMORE, 0);
}

static void draw_list(App *a) {
    Ui *ui = &a->ui;
    int hu = app_hu(a);
    int has_more_row = (!a->list_offline && a->has_more) ? 1 : 0;
    int total = a->items.n + has_more_row;
    int top = 66, bottom_top = hu - 64;
    int rows = LIST_ROWS;
    int row_h = (bottom_top - top - 4) / rows;
    if (row_h < 40) row_h = 40;
    a->list_rows = rows;
    int pages = (total + rows - 1) / rows;
    if (pages < 1) pages = 1;
    a->list_pages = pages;
    if (a->list_page > pages - 1) a->list_page = pages - 1;
    if (a->list_page < 0) a->list_page = 0;

    draw_topbar(a, "‹ 书架", a->list_title ? a->list_title : "");
    char cnt[64];
    if (!a->list_offline && a->list_updated[0])
        snprintf(cnt, sizeof(cnt), "%s 更新 · %d 条", a->list_updated, a->items.n);
    else
        snprintf(cnt, sizeof(cnt), "%d 条", a->items.n);
    ui_text_right(ui, 556, 42, cnt, 204, a->list_updated[0] && !a->list_offline ? 14 : 18, 0,
                  G_MUTED);
    if (!a->list_offline && a->feed) add_hit(a, 348, 0, 220, 62, ACT_LIST_REFRESH, 0);

    int start = a->list_page * rows;
    int y = top + 2;
    for (int k = 0; k < rows && start + k < total; k++) {
        int idx = start + k;
        if (idx < a->items.n) {
            const OfflineEntry *oe = NULL;
            if (a->list_offline && idx < a->offline.n) oe = &a->offline.v[idx];
            draw_list_row(a, &a->items.v[idx], oe, idx, y, row_h);
        } else {
            draw_loadmore_row(a, a->items.n, y, row_h);
        }
        y += row_h;
    }
    draw_bottom_pager(a, ACT_LIST_PREV, ACT_LIST_NEXT, a->list_page, pages);
}

/* ------------------------------------------------------------------ */
/* 渲染：阅读页                                                          */
/* ------------------------------------------------------------------ */

/* 右上角 ⋯ 按钮：打开阅读页操作菜单（上一篇/下一篇切换文章/保存离线/字体设置） */
static void draw_dots_button(App *a) {
    Ui *ui = &a->ui;
    Canvas *c = &a->canvas;
    int cy = 31, r = 3;
    for (int i = 0; i < 3; i++) {
        int cx = 524 + i * 14;
        canvas_round_rect(c, ui_u(ui, (float)(cx - r)), ui_u(ui, (float)(cy - r)),
                          ui_u(ui, (float)(2 * r)), ui_u(ui, (float)(2 * r)), ui_u(ui, (float)r),
                          G_INK);
    }
    add_hit(a, 492, 0, 92, 62, ACT_READER_MENU, 0);
}

/* 阅读页操作菜单（点击 ⋯ 呼出，锚定在右上角）：上一篇 / 下一篇 / 保存离线 / 字体设置 */
static void draw_reader_menu(App *a) {
    Canvas *c = &a->canvas;
    Ui *ui = &a->ui;
    int x = 322, w = 250, y = 66, row_h = 58, pad = 6;
    int h = pad * 2 + row_h * 4;
    canvas_round_rect(c, ui_u(ui, (float)x), ui_u(ui, (float)y), ui_u(ui, (float)w),
                      ui_u(ui, (float)h), ui_u(ui, 14), G_PAPER);
    canvas_frame(c, ui_u(ui, (float)x), ui_u(ui, (float)y), ui_u(ui, (float)w), ui_u(ui, (float)h),
                 G_INK);
    static const char *labels[4] = {"上一篇", "下一篇", "保存离线", "字体设置"};
    static const int actions[4] = {ACT_READER_PREV_ARTICLE, ACT_READER_NEXT_ARTICLE, ACT_SAVE,
                                   ACT_SETTINGS_OPEN};
    for (int i = 0; i < 4; i++) {
        int ry = y + pad + i * row_h;
        if (i > 0)
            canvas_hline(c, ui_u(ui, (float)(x + 16)), ui_u(ui, (float)(x + w - 16)) - 1,
                         ui_u(ui, (float)ry), G_LINE);
        a_text(a, x + 22, ry + 37, labels[i], 22, 0, G_INK);
        if (i == 2 && a->reader_saved)
            ui_text_right(ui, x + w - 18, ry + 36, "已保存", -1, 17, 0, G_INK);
        if (i == 3) {
            char cur[48];
            snprintf(cur, sizeof(cur), "%d%% · %s", a->font_pct,
                     font_weight_name(a->font_weight));
            ui_text_right(ui, x + w - 18, ry + 36, cur, -1, 16, 0, G_INK);
        }
        add_hit(a, x, ry, w, row_h, actions[i], 0);
    }
}

/* 统一「字体设置」面板：顶部三个标签（字号 / 粗细 / 字体），内容随标签切换。
   三个设置都在同一个面板内即时生效并写入 settings.txt，不需要来回进出菜单。 */
#define SETTINGS_TABS_N 3
static const char *const SETTINGS_TAB_NAMES[SETTINGS_TABS_N] = {"字号", "粗细", "字体"};
#define SETTINGS_TABS_DY 64   /* 标签栏相对面板顶部的 y */
#define SETTINGS_TABS_H 44
#define SETTINGS_CONTENT_DY 124 /* 标签下方内容区相对面板顶部的 y */

static int settings_tab_w(int w) { return (w - 32) / SETTINGS_TABS_N; }

static void draw_settings_chrome(App *a, int x, int y, int w, int h) {
    Canvas *c = &a->canvas;
    Ui *ui = &a->ui;
    canvas_round_rect(c, ui_u(ui, (float)x), ui_u(ui, (float)y), ui_u(ui, (float)w),
                      ui_u(ui, (float)h), ui_u(ui, 16), G_PAPER);
    canvas_frame(c, ui_u(ui, (float)x), ui_u(ui, (float)y), ui_u(ui, (float)w), ui_u(ui, (float)h),
                 G_INK);
    a_text(a, x + 24, y + 42, "‹ 返回", 21, 0, G_INK);
    add_hit(a, x, y, 130, 56, ACT_READER_PANEL_CLOSE, 0);
    ui_text_center(ui, 300, y + 42, "字体设置", -1, 24, 1, G_INK);
    canvas_hline(c, ui_u(ui, (float)(x + 18)), ui_u(ui, (float)(x + w - 18)) - 1,
                 ui_u(ui, (float)(y + 58)), G_LINE);

    int tab = a->settings_tab;
    if (tab < 0 || tab >= SETTINGS_TABS_N) tab = 0;
    int x0 = x + 16;
    int tw = settings_tab_w(w);
    int ty = y + SETTINGS_TABS_DY;
    for (int i = 0; i < SETTINGS_TABS_N; i++) {
        int tx = x0 + i * tw;
        int sel = (i == tab);
        /* 与板块页切换按钮同一描边风格：选中 = 黑粗边 + 粗体，未选中 = 灰细边 + 常规，不用底色块 */
        canvas_round_frame(c, ui_u(ui, (float)(tx + 3)), ui_u(ui, (float)(ty + 3)),
                           ui_u(ui, (float)(tw - 6)), ui_u(ui, (float)(SETTINGS_TABS_H - 6)),
                           ui_u(ui, 12), sel ? line_px(ui, 2.0f, 2) : line_px(ui, 1.0f, 1),
                           sel ? G_INK : G_LINE);
        ui_text_center(ui, tx + tw / 2, ty + 30, SETTINGS_TAB_NAMES[i], -1, 20, sel ? 1 : 0, G_INK);
        add_hit(a, tx, ty - 2, tw, SETTINGS_TABS_H + 4, ACT_SETTINGS_TAB, i);
    }
    canvas_hline(c, ui_u(ui, (float)(x + 18)), ui_u(ui, (float)(x + w - 18)) - 1,
                 ui_u(ui, (float)(y + 116)), G_LINE);
}

/* 字号标签：10 个预设档位，每行给出当前粗细下的正文示例 */
static void draw_settings_size_tab(App *a, int x, int y, int w, int h) {
    Canvas *c = &a->canvas;
    Ui *ui = &a->ui;
    int ct = y + SETTINGS_CONTENT_DY;
    int avail = y + h - 10 - ct;
    if (avail < 200) avail = 200;
    int row_h = avail / FONT_PRESET_N;
    if (row_h > 76) row_h = 76;
    int start = ct + (avail - row_h * FONT_PRESET_N) / 2;
    int st = font_weight_style(a->font_weight);
    for (int i = 0; i < FONT_PRESET_N; i++) {
        int pct = FONT_PRESETS[i];
        int ry = start + i * row_h;
        int sel = (pct == a->font_pct);
        if (sel)
            canvas_round_frame(c, ui_u(ui, (float)(x + 12)), ui_u(ui, (float)(ry + 3)),
                               ui_u(ui, (float)(w - 24)), ui_u(ui, (float)(row_h - 6)),
                               ui_u(ui, 10), line_px(ui, 1.5f, 2), G_INK);
        char label[16];
        snprintf(label, sizeof(label), "%d%%", pct);
        int mid = ry + row_h / 2;
        a_text(a, x + 34, mid + 7, label, 22, 1, G_INK);
        int body_u = (27 * pct + 50) / 100;
        if (body_u < 10) body_u = 10;
        if (body_u > row_h - 16) body_u = row_h - 16;
        int base_u = mid + (int)lroundf((float)body_u * 0.36f);
        ui_text_ellipsis(ui, x + 118, base_u, "新闻正文 Aa 123", body_u, st, G_INK, w - 118 - 96);
        if (sel) {
            int bw = 56, bh = 28;
            int bx = x + w - 24 - bw, by = mid - bh / 2;
            canvas_round_frame(c, ui_u(ui, (float)bx), ui_u(ui, (float)by), ui_u(ui, (float)bw),
                               ui_u(ui, (float)bh), ui_u(ui, 14), line_px(ui, 1.5f, 2), G_INK);
            ui_text_center(ui, bx + bw / 2, by + 20, "当前", -1, 16, 1, G_INK);
        }
        add_hit(a, x + 8, ry + 1, w - 16, row_h - 2, ACT_FONT_PICK, pct);
    }
}

/* 粗细标签：细 / 常规 / 中粗 / 粗 / 特粗，示例按当前字号与对应字重绘制 */
static void draw_settings_weight_tab(App *a, int x, int y, int w, int h) {
    Canvas *c = &a->canvas;
    Ui *ui = &a->ui;
    int ct = y + SETTINGS_CONTENT_DY;
    int avail = y + h - 10 - ct - 32;
    if (avail < 200) avail = 200;
    int row_h = avail / FONT_WEIGHT_N;
    if (row_h > 96) row_h = 96;
    int start = ct + (avail - row_h * FONT_WEIGHT_N) / 2;
    int body_u = fs_u(a, 27);
    for (int wi = 0; wi < FONT_WEIGHT_N; wi++) {
        int ry = start + wi * row_h;
        int sel = (wi == a->font_weight);
        if (sel)
            canvas_round_frame(c, ui_u(ui, (float)(x + 12)), ui_u(ui, (float)(ry + 3)),
                               ui_u(ui, (float)(w - 24)), ui_u(ui, (float)(row_h - 6)),
                               ui_u(ui, 10), line_px(ui, 1.5f, 2), G_INK);
        int mid = ry + row_h / 2;
        a_text(a, x + 34, mid + 7, font_weight_name(wi), 22, 1, G_INK);
        int bu = body_u;
        if (bu > row_h - 18) bu = row_h - 18;
        if (bu < 14) bu = 14;
        int base_u = mid + (int)lroundf((float)bu * 0.36f);
        ui_text_ellipsis(ui, x + 140, base_u, "新闻正文 Aa 123", bu,
                         font_weight_style(wi), G_INK, w - 140 - 96);
        if (sel) {
            int bw = 56, bh = 28;
            int bx = x + w - 24 - bw, by = mid - bh / 2;
            canvas_round_frame(c, ui_u(ui, (float)bx), ui_u(ui, (float)by), ui_u(ui, (float)bw),
                               ui_u(ui, (float)bh), ui_u(ui, 14), line_px(ui, 1.5f, 2), G_INK);
            ui_text_center(ui, bx + bw / 2, by + 20, "当前", -1, 16, 1, G_INK);
        }
        add_hit(a, x + 8, ry + 1, w - 16, row_h - 2, ACT_FONT_WEIGHT_PICK, wi);
    }
    ui_text_center(ui, 300, y + h - 26, "调整阅读文字的笔画粗细，选择后立即生效", -1, 15, 0, G_INK);
}

/* 字体标签：内置 + Kindle 系统字体库 + 字体文件夹，每行显示字体名与来源，底部翻页 */
static void draw_settings_font_tab(App *a, int x, int y, int w, int h) {
    Canvas *c = &a->canvas;
    Ui *ui = &a->ui;
    int n = a->font_catalog.n;
    int list_top = y + SETTINGS_CONTENT_DY;
    int pager_h = 56;
    int avail = y + h - 10 - list_top - pager_h;
    if (avail < 120) avail = 120;
    int rows = avail / 58;
    if (rows > 10) rows = 10;
    if (rows < 4) rows = 4;
    a->fontface_rows = rows;
    int pages = (n + rows - 1) / rows;
    if (pages < 1) pages = 1;
    if (a->fontface_page >= pages) a->fontface_page = pages - 1;
    if (a->fontface_page < 0) a->fontface_page = 0;
    int row_h = avail / rows;
    if (row_h > 78) row_h = 78;
    int start = a->fontface_page * rows;

    if (n == 0) {
        ui_text_center(ui, 300, list_top + 80, "没有找到可用字体", -1, 22, 0, G_INK);
    }
    for (int k = 0; k < rows && start + k < n; k++) {
        int idx = start + k;
        FontEntry *e = &a->font_catalog.v[idx];
        int ry = list_top + k * row_h;
        int current = (a->font_path && strcmp(e->path, a->font_path) == 0);
        if (current)
            canvas_round_frame(c, ui_u(ui, (float)(x + 12)), ui_u(ui, (float)(ry + 2)),
                               ui_u(ui, (float)(w - 24)), ui_u(ui, (float)(row_h - 4)),
                               ui_u(ui, 10), line_px(ui, 1.5f, 2), G_INK);
        int mid = ry + row_h / 2;
        int name_base = mid - 4;
        int meta_base = mid + 19;
        const char *base = strrchr(e->path, '/');
        base = base ? base + 1 : e->path;
        char meta[320];
        snprintf(meta, sizeof(meta), "%s · %s", e->source ? e->source : "", base ? base : "");
        ui_text_ellipsis(ui, x + 30, name_base, e->name ? e->name : "", 21, current ? 1 : 0, G_INK,
                         w - 30 - 100);
        ui_text_ellipsis(ui, x + 30, meta_base, meta, 13, 0, G_INK, w - 30 - 100);
        if (current) {
            int bw = 56, bh = 26;
            int bx = x + w - 22 - bw, by = mid - bh / 2;
            canvas_round_frame(c, ui_u(ui, (float)bx), ui_u(ui, (float)by), ui_u(ui, (float)bw),
                               ui_u(ui, (float)bh), ui_u(ui, 13), line_px(ui, 1.5f, 2), G_INK);
            ui_text_center(ui, bx + bw / 2, by + 19, "当前", -1, 15, 1, G_INK);
        }
        add_hit(a, x + 8, ry + 1, w - 16, row_h - 2, ACT_FONT_FACE_PICK, idx);
    }

    int py = y + h - pager_h;
    canvas_hline(c, ui_u(ui, (float)(x + 18)), ui_u(ui, (float)(x + w - 18)) - 1,
                 ui_u(ui, (float)py), G_LINE);
    if (a->fontface_page > 0) {
        a_text(a, x + 26, py + 38, "‹ 上一页", 21, 0, G_INK);
        add_hit(a, x + 10, py, 170, pager_h, ACT_FONT_FACE_PREV, 0);
    }
    if (a->fontface_page + 1 < pages) {
        ui_text_right(ui, x + w - 26, py + 38, "下一页 ›", -1, 21, 0, G_INK);
        add_hit(a, x + w - 180, py, 170, pager_h, ACT_FONT_FACE_NEXT, 0);
    }
    char pg[64];
    snprintf(pg, sizeof(pg), "%d / %d", a->fontface_page + 1, pages);
    ui_text_center(ui, 300, py + 38, pg, -1, 20, 0, G_INK);
}

static void draw_settings_panel(App *a) {
    int x = 24, w = 552;
    int y = 68, h = app_hu(a) - y - 22;
    if (h < 300) h = 300;
    draw_settings_chrome(a, x, y, w, h);
    int tab = a->settings_tab;
    if (tab == 1)
        draw_settings_weight_tab(a, x, y, w, h);
    else if (tab == 2)
        draw_settings_font_tab(a, x, y, w, h);
    else
        draw_settings_size_tab(a, x, y, w, h);
}

static void draw_reader_panel(App *a) {
    a->panel_hit_start = a->nhits;
    if (a->reader_panel == 2) draw_settings_panel(a);
    else draw_reader_menu(a);
}

static void draw_reader(App *a) {
    Canvas *c = &a->canvas;
    Ui *ui = &a->ui;
    int hu = app_hu(a);
    int total = a->nrpages > 0 ? a->nrpages : 1;
    if (a->reader_page >= total) a->reader_page = total - 1;
    if (a->reader_page < 0) a->reader_page = 0;

    draw_topbar(a, "‹ 目录", NULL);
    draw_dots_button(a);

    if (a->reader_page < a->nrpages) {
        RPage *p = &a->rpages[a->reader_page];
        for (int i = 0; i < p->n; i++) {
            RLine *ln = &p->lines[i];
            if (ln->type == 0 && ln->text) {
                font_draw(c, a->font, ui_u(ui, (float)ln->x), ui_u(ui, (float)ln->y), ln->text,
                          (int)strlen(ln->text), ln->px, ln->bold, ln->gray);
            } else if (ln->type == 1) {
                canvas_hline(c, ui_u(ui, (float)ln->x), ui_u(ui, (float)(ln->x + ln->w)) - 1,
                             ui_u(ui, (float)ln->y), ln->gray);
            }
        }
    }

    /* 页脚页码 */
    char pg[48];
    snprintf(pg, sizeof(pg), "%d / %d", a->reader_page + 1, total);
    ui_text_center(ui, 300, hu - 24, pg, -1, 18, 0, G_INK);

    add_hit(a, 0, 64, 600, hu - 64 - 46, ACT_READER_TAP, 0);
    if (a->reader_panel) draw_reader_panel(a);
    else a->panel_hit_start = -1;
}

/* ------------------------------------------------------------------ */
/* 渲染：浮层                                                            */
/* ------------------------------------------------------------------ */

static void draw_toast(App *a) {
    if (!a->toast || !*a->toast) return;
    Ui *ui = &a->ui;
    Canvas *c = &a->canvas;
    int px = ui_u(ui, 22);
    if (px < 8) px = 8;
    int tw = font_measure(a->font, a->toast, (int)strlen(a->toast), px, 0);
    int max_w = ui_u(ui, 480);
    int drawn_w = tw < max_w ? tw : max_w;
    int box_w = drawn_w + ui_u(ui, 56);
    if (box_w > c->w - ui_u(ui, 20)) box_w = c->w - ui_u(ui, 20);
    int x = (c->w - box_w) / 2;
    int h = ui_u(ui, 56);
    int y = ui_u(ui, (float)(app_hu(a) - 60 - 72));
    if (y < 0) y = 0;
    canvas_round_rect(c, x, y, box_w, h, ui_u(ui, 14), G_INK);
    int baseline = y + h / 2 + (int)lroundf((float)px * 0.35f);
    int tx = (c->w - drawn_w) / 2;
    ui_draw_line_fitted(ui, tx, baseline, a->toast, px, 0, 255, drawn_w, 1);
    /* 记录本帧 toast 的像素范围（含 1px 余量），供下一帧局部刷新时清掉旧 toast */
    a->toast_rect_valid = 1;
    a->toast_rect_x = x > 0 ? x - 1 : 0;
    a->toast_rect_y = y > 0 ? y - 1 : 0;
    int rx1 = x + box_w < c->w ? x + box_w : c->w - 1;
    int ry1 = y + h < c->h ? y + h : c->h - 1;
    a->toast_rect_w = rx1 - a->toast_rect_x + 1;
    a->toast_rect_h = ry1 - a->toast_rect_y + 1;
}

static void draw_modal(App *a) {
    Ui *ui = &a->ui;
    Canvas *c = &a->canvas;
    int hu = app_hu(a);
    int box_w = 460;
    int x = (600 - box_w) / 2;

    if (a->modal == 1) {
        int box_h = 150;
        int y = (hu - box_h) / 2;
        canvas_round_rect(c, ui_u(ui, (float)x), ui_u(ui, (float)y), ui_u(ui, (float)box_w),
                          ui_u(ui, (float)box_h), ui_u(ui, 18), G_PAPER);
        canvas_frame(c, ui_u(ui, (float)x), ui_u(ui, (float)y), ui_u(ui, (float)box_w),
                     ui_u(ui, (float)box_h), G_INK);
        ui_text_center(ui, 300, y + 62, "正在加载…", -1, 26, 1, G_INK);
        const char *d = a->modal_text ? a->modal_text : "";
        int max_w = box_w - 60;
        if (ui_measure(ui, d, -1, 20, 0) <= ui_u(ui, (float)max_w)) {
            ui_text_center(ui, 300, y + 108, d, -1, 20, 0, G_SUB);
        } else {
            ui_text_ellipsis(ui, x + 30, y + 108, d, 20, 0, G_SUB, max_w);
        }
        return;
    }

    const char *msg = a->modal_text ? a->modal_text : "";
    int px_u = 23;
    int px = ui_u(ui, (float)px_u);
    if (px < 8) px = 8;
    int max_w = ui_u(ui, (float)(box_w - 64));
    WrapLines wl;
    wrap_lines_init(&wl);
    wrap_text(a->font, msg, strlen(msg), px, 0, max_w, &wl);
    int max_lines = 4;
    int n = wl.n < max_lines ? wl.n : max_lines;
    if (n < 1) n = 1;
    int line_h = 38;
    int box_h = 74 + n * line_h + 76;
    int y = (hu - box_h) / 2;
    if (y < 16) y = 16;
    canvas_round_rect(c, ui_u(ui, (float)x), ui_u(ui, (float)y), ui_u(ui, (float)box_w),
                      ui_u(ui, (float)box_h), ui_u(ui, 18), G_PAPER);
    canvas_frame(c, ui_u(ui, (float)x), ui_u(ui, (float)y), ui_u(ui, (float)box_w),
                 ui_u(ui, (float)box_h), G_INK);
    ui_text_center(ui, 300, y + 44, "提示", -1, 25, 1, G_INK);
    for (int i = 0; i < n; i++) {
        int baseline = y + 78 + i * line_h + 26;
        if (i == n - 1 && wl.n > n) {
            int full_w = font_measure(a->font, wl.lines[i], (int)strlen(wl.lines[i]), px, 0);
            int drawn_w = max_w < full_w ? max_w : full_w;
            int tx = (c->w - drawn_w) / 2;
            ui_draw_line_fitted(ui, tx, ui_u(ui, (float)baseline), wl.lines[i], px, 0, G_INK,
                                max_w, 1);
        } else if (i < wl.n) {
            ui_text_center(ui, 300, baseline, wl.lines[i], -1, px_u, 0, G_INK);
        }
    }
    wrap_lines_free(&wl);
    int bw = 150, bh = 46;
    int bx = 300 - bw / 2;
    int by = y + box_h - 64;
    canvas_round_rect(c, ui_u(ui, (float)bx), ui_u(ui, (float)by), ui_u(ui, (float)bw),
                      ui_u(ui, (float)bh), ui_u(ui, 23), G_INK);
    ui_text_center(ui, 300, by + 31, "确定", -1, 22, 1, 255);
}

/* ------------------------------------------------------------------ */
/* 公共接口                                                              */
/* ------------------------------------------------------------------ */

void app_init(App *a, int w, int h, Font *font, const char *home, FetchFn fetch, void *fetch_ctx,
              DisplayHooks display) {
    memset(a, 0, sizeof(*a));
    canvas_init(&a->canvas, w, h);
    /* 局部刷新校验用的上一帧快照（1.5 MB 左右，失败时退回整屏刷新即可） */
    a->prev_px = (unsigned char *)malloc((size_t)w * (size_t)h);
    a->prev_valid = 0;
    a->font = font;
    font_set_fallback(font); /* 自定义字体缺字时回退到传入的内置字体 */
    ui_init(&a->ui, &a->canvas, font);
    a->fetch = fetch;
    a->fetch_ctx = fetch_ctx;
    a->display = display;
    a->home = xstrdup(home ? home : ".");
    /* 默认字体（main 传入的内置字体）与来源身份 */
    const char *fp = font_regular_path(font);
    a->font_path = xstrdup(fp ? fp : "");
    a->font_dir = dir_name(a->font_path);
    a->font_name = font_display_name(a->font_path, 1);
    font_catalog_init(&a->font_catalog);
    a->screen = SCREEN_HOME;
    a->modal = 0;
    a->need_full = 0;
    a->reader_index = -1;
    a->panel_hit_start = -1;
    itemlist_init(&a->items);
    doc_init(&a->rdoc);
    offline_list_init(&a->offline);
    load_settings(a); /* 可能换成 settings.txt 里保存的自定义字体（a->font_owned） */
    ui_init(&a->ui, &a->canvas, a->font);
}

void app_free(App *a) {
    if (!a) return;
    free(a->prev_px);
    a->prev_px = NULL;
    free(a->modal_text);
    free(a->toast);
    free(a->hits);
    free(a->home);
    free(a->list_title);
    free(a->font_path);
    free(a->font_dir);
    free(a->font_name);
    if (a->font_owned) font_free(a->font_owned);
    font_catalog_free(&a->font_catalog);
    itemlist_free(&a->items);
    doc_free(&a->rdoc);
    free_rpages(a);
    offline_list_free(&a->offline);
    canvas_free(&a->canvas);
    memset(a, 0, sizeof(*a));
}

void app_start(App *a) {
    /* 启动即干净状态：清空列表/阅读缓存，首次点进热榜、板块必定重新请求最新资源 */
    reset_reader(a);
    reset_list_cache(a);
    a->reader_panel = 0;
    a->offline_loaded = 0;
    app_reload_offline(a);
    a->screen = SCREEN_HOME;
    a->modal = 0;
    free(a->modal_text);
    a->modal_text = NULL;
    toast_clear(a);
    /* 启动首帧也不做整屏带闪刷新：书架用无闪 REAGL 整屏重绘即可 */
    a->need_full = 0;
    app_render(a);
}

/* 待机唤醒：放弃休眠前的页面与缓存，回到书架并整屏（带闪 GC16）重绘，解决唤醒白屏 */
void app_on_resume(App *a) {
    if (!a) return;
    reset_reader(a);
    reset_list_cache(a);
    free(a->modal_text);
    a->modal_text = NULL;
    a->modal = 0;
    toast_clear(a);
    a->channels_page = 0;
    a->fontface_page = 0;
    a->settings_tab = 0;
    font_catalog_clear(&a->font_catalog);
    a->font_catalog_loaded = 0;
    a->offline_loaded = 0;
    app_reload_offline(a);
    a->screen = SCREEN_HOME;
    a->need_full = 1;
    app_render(a);
}

void app_set_now(App *a, long long epoch) { a->now_override = epoch; }

/* 停留在目录页超过 10 分钟：静默重新请求当前列表第一页。
 * 失败不打断阅读（保留旧列表）；成功后替换列表并刷新右上角时间。 */
void app_tick(App *a) {
    if (!a || a->screen != SCREEN_LIST || a->list_offline || !a->feed || a->modal) return;
    long long now = app_now(a);
    if (a->list_fetched_at <= 0) {
        a->list_fetched_at = now;
        return;
    }
    if (now - a->list_fetched_at < LIST_AUTO_REFRESH_SEC) return;
    a->list_fetched_at = now; /* 先记账：失败后 10 分钟内不再重试 */
    Cursor c;
    memset(&c, 0, sizeof(c));
    ItemList out;
    itemlist_init(&out);
    Cursor next = c;
    int has_more = 0;
    char *err = NULL;
    if (fetch_next(a, a->feed, c, NULL, &out, &next, &has_more, &err) != 0) {
        itemlist_free(&out);
        free(err);
        return;
    }
    if (out.n == 0) {
        itemlist_free(&out);
        free(err);
        return;
    }
    int keep_page = a->list_page;
    itemlist_free(&a->items);
    a->items = out;
    a->cursor = next;
    a->has_more = has_more;
    a->list_page = keep_page;
    format_local_now(a->list_updated, sizeof(a->list_updated));
    {
        const char *t1 = a->items.n > 0 && a->items.v[0].title ? a->items.v[0].title : "";
        const char *t10 = a->items.n >= 10 && a->items.v[9].title ? a->items.v[9].title : "";
        fprintf(stderr, "newsreader: %s 自动刷新成功：%d 条，更新于 %s，首条：%s，第10条：%s\n",
                a->list_title ? a->list_title : "列表", a->items.n, a->list_updated, t1, t10);
    }
    free(err);
    app_render(a);
}

/* 画布在矩形 (rx,ry,rw,rh) 之外是否与上一帧快照逐像素一致（局部刷新安全前提） */
static int canvas_same_outside(const Canvas *c, const unsigned char *prev, int rx, int ry, int rw,
                               int rh) {
    if (!prev) return 0;
    for (int y = 0; y < c->h; y++) {
        int inside_row = y >= ry && y < ry + rh;
        const unsigned char *cur = c->px + (size_t)y * c->w;
        const unsigned char *old = prev + (size_t)y * c->w;
        if (!inside_row) {
            if (memcmp(cur, old, (size_t)c->w) != 0) return 0;
        } else {
            if (rx > 0 && memcmp(cur, old, (size_t)rx) != 0) return 0;
            int right = rx + rw;
            if (right < c->w && memcmp(cur + right, old + right, (size_t)(c->w - right)) != 0) return 0;
        }
    }
    return 1;
}

void app_render(App *a) {
    ui_init(&a->ui, &a->canvas, a->font);
    canvas_clear(&a->canvas, G_PAPER);
    a->nhits = 0;
    a->panel_hit_start = -1;
    switch (a->screen) {
        case SCREEN_CHANNELS:
            draw_channels(a);
            break;
        case SCREEN_LIST:
            draw_list(a);
            break;
        case SCREEN_READER:
            draw_reader(a);
            break;
        case SCREEN_HOME:
        default:
            draw_home(a);
            break;
    }
    /* 上一帧 toast 的范围（用于判断这一帧是否需要顺带清掉它） */
    int old_toast_valid = a->toast_rect_valid;
    int ox = a->toast_rect_x, oy = a->toast_rect_y, ow = a->toast_rect_w, oh = a->toast_rect_h;
    a->toast_rect_valid = 0;
    if (a->toast && *a->toast) draw_toast(a);
    if (a->modal) draw_modal(a);
    int full = a->need_full;
    a->need_full = 0;
    int lpartial = a->loading_partial;
    a->loading_partial = 0;
    int presented_partial = 0;
    if (!full && a->modal == 1 && lpartial && a->display.present_partial && a->prev_valid &&
        a->prev_px) {
        /* 只刷居中加载框（460×150 设计单位）所在的一块，连同上一帧可能残留的 toast 区域；
         * 刷新前逐像素确认区域外与上一帧完全一致（菜单收起、列表被清空等变化会退回整屏刷新） */
        int hu = app_hu(a);
        int bx = (600 - 460) / 2, by = (hu - 150) / 2;
        int x0 = ui_u(&a->ui, (float)bx) - 2, y0 = ui_u(&a->ui, (float)by) - 2;
        int x1 = ui_u(&a->ui, (float)bx) + ui_u(&a->ui, 460.0f) + 2;
        int y1 = ui_u(&a->ui, (float)by) + ui_u(&a->ui, 150.0f) + 2;
        if (old_toast_valid) {
            if (ox < x0) x0 = ox;
            if (oy < y0) y0 = oy;
            if (ox + ow > x1) x1 = ox + ow;
            if (oy + oh > y1) y1 = oy + oh;
        }
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > a->canvas.w) x1 = a->canvas.w;
        if (y1 > a->canvas.h) y1 = a->canvas.h;
        if (x1 - x0 > 1 && y1 - y0 > 1 &&
            canvas_same_outside(&a->canvas, a->prev_px, x0, y0, x1 - x0, y1 - y0)) {
            a->display.present_partial(a->display.ctx, &a->canvas, x0, y0, x1 - x0, y1 - y0);
            presented_partial = 1;
        }
    }
    if (!presented_partial && a->display.present) {
        a->display.present(a->display.ctx, &a->canvas, full);
    }
    if (a->prev_px) {
        memcpy(a->prev_px, a->canvas.px, (size_t)a->canvas.w * (size_t)a->canvas.h);
        a->prev_valid = 1;
    }
}

void app_tap(App *a, int x, int y) {
    int had_toast = a->toast != NULL;
    toast_clear(a);
    if (a->modal) {
        if (a->modal == 2) {
            modal_close(a);
            app_render(a);
        }
        return;
    }
    if (a->screen == SCREEN_READER && a->reader_panel) {
        /* 浮层打开时只响应浮层自身命中区；点到外面关闭浮层 */
        int start = a->panel_hit_start >= 0 ? a->panel_hit_start : 0;
        for (int i = start; i < a->nhits; i++) {
            Hit *t = &a->hits[i];
            if (x >= t->x && x < t->x + t->w && y >= t->y && y < t->y + t->h) {
                int action = t->action, arg = t->arg;
                app_dispatch(a, action, arg);
                return;
            }
        }
        a->reader_panel = 0;
        a->need_full = 0;
        app_render(a);
        return;
    }
    Hit *h = NULL;
    for (int i = 0; i < a->nhits; i++) {
        Hit *t = &a->hits[i];
        if (x >= t->x && x < t->x + t->w && y >= t->y && y < t->y + t->h) {
            h = t;
            break;
        }
    }
    if (h) {
        app_dispatch(a, h->action, h->arg);
        return;
    }
    if (had_toast) app_render(a);
}

void app_swipe(App *a, int x0, int y0, int x1, int y1) {
    int had_toast = a->toast != NULL;
    toast_clear(a);
    if (a->modal) {
        if (a->modal == 2) {
            modal_close(a);
            app_render(a);
        }
        return;
    }
    if (a->screen == SCREEN_READER && a->reader_panel) {
        if (had_toast) app_render(a);
        return;
    }
    int dx = x1 - x0, dy = y1 - y0;
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    if (adx < 40 || adx < ady) {
        if (had_toast) app_render(a);
        return;
    }
    int forward = dx < 0;
    if (a->screen == SCREEN_READER) {
        app_dispatch(a, forward ? ACT_READER_NEXT : ACT_READER_PREV, 0);
        return;
    }
    if (a->screen == SCREEN_LIST) {
        int pages = a->list_pages > 0 ? a->list_pages : 1;
        int p = a->list_page + (forward ? 1 : -1);
        if (p < 0) p = 0;
        if (p >= pages) p = pages - 1;
        if (p != a->list_page) {
            a->list_page = p;
            a->need_full = 0;
            app_render(a);
        } else if (had_toast) {
            app_render(a);
        }
        return;
    }
    if (a->screen == SCREEN_CHANNELS) {
        int n = 0;
        if (a->channels_tab == 1) sources_tt_sections(&n);
        else sources_qq_sections(&n);
        int per = a->channels_per > 0 ? a->channels_per : 10;
        int pages = (n + per - 1) / per;
        if (pages < 1) pages = 1;
        int p = a->channels_page + (forward ? 1 : -1);
        if (p < 0) p = 0;
        if (p >= pages) p = pages - 1;
        if (p != a->channels_page) {
            a->channels_page = p;
            a->need_full = 0;
            app_render(a);
        } else if (had_toast) {
            app_render(a);
        }
        return;
    }
    if (had_toast) app_render(a);
}

void app_key(App *a, int key) {
    int had_toast = a->toast != NULL;
    toast_clear(a);
    if (a->modal) {
        if (a->modal == 2 && (key == APP_KEY_OK || key == APP_KEY_BACK)) {
            modal_close(a);
            app_render(a);
        }
        return;
    }
    if (a->screen == SCREEN_READER && a->reader_panel && key == APP_KEY_BACK) {
        a->reader_panel = 0;
        a->need_full = 0;
        app_render(a);
        return;
    }
    if (key == APP_KEY_BACK) {
        app_dispatch(a, ACT_BACK, 0);
        return;
    }
    if (a->screen == SCREEN_READER && a->reader_panel) {
        if (had_toast) app_render(a);
        return;
    }
    if (a->screen == SCREEN_READER) {
        if (key == APP_KEY_LEFT) app_dispatch(a, ACT_READER_PREV, 0);
        else if (key == APP_KEY_RIGHT || key == APP_KEY_OK) app_dispatch(a, ACT_READER_NEXT, 0);
        return;
    }
    if (a->screen == SCREEN_LIST) {
        if (key == APP_KEY_LEFT) app_dispatch(a, ACT_LIST_PREV, 0);
        else if (key == APP_KEY_RIGHT) app_dispatch(a, ACT_LIST_NEXT, 0);
        else if (had_toast) app_render(a);
        return;
    }
    if (a->screen == SCREEN_CHANNELS) {
        if (key == APP_KEY_LEFT) app_dispatch(a, ACT_CHANNELS_PREV, 0);
        else if (key == APP_KEY_RIGHT) app_dispatch(a, ACT_CHANNELS_NEXT, 0);
        else if (had_toast) app_render(a);
        return;
    }
    if (had_toast) app_render(a);
}
