/* 宿主预览与冒烟测试：用夹具假网络驱动原生应用，逐帧写出 PNG 并断言状态机 */
#define _DARWIN_C_SOURCE 1
#define _POSIX_C_SOURCE 200809L

#include "app.h"
#include "util.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CANVAS_W 800
#define CANVAS_H 1200

typedef struct {
    const char *fixtures;
    int fail_all;
    int requests;
    int n_qqrank;   /* 腾讯热榜请求次数 */
    int n_qqch;     /* 腾讯板块（getHotModuleList / getPCList）请求次数 */
    int n_tthot;    /* 头条热榜请求次数 */
    int n_ttch;     /* 头条频道请求次数 */
    int qq_rank_fresh; /* 非 0 时腾讯热榜夹具返回“刷新后”的新标题，用于验证重新请求 */
    char last_qqrank_url[512]; /* 最近一次腾讯热榜请求 URL（含 _t 防缓存参数） */
    char last_qqch_url[512];   /* 最近一次腾讯板块请求 URL */
    int no_cache_seen;         /* 请求头里是否出现过 Cache-Control: no-cache */
} FakeCtx;

typedef struct {
    const char *outdir;
    int seq;
    int frames;
    int capture;
    const char *label;
    int last_full;   /* 最近一帧是否整屏刷新 */
    int full_frames; /* 整屏刷新次数 */
    /* v1.1.12 局部刷新（加载遮罩）校验 */
    int partial_frames;       /* 局部刷新次数（不受 capture 开关影响） */
    int partial_dirty_outside; /* 累计「刷新区域外像素与上一帧不一致」的局部帧数（应为 0） */
    int first_partial_valid, first_px, first_py, first_pw, first_ph; /* 第一次局部刷新的区域 */
    int last_px, last_py, last_pw, last_ph; /* 最近一次局部刷新区域 */
    unsigned char *prev_px;   /* 上一帧画布，用于逐像素核对局部刷新区域外是否未变 */
    int prev_w, prev_h;
} PreviewCtx;

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, what)                                                            \
    do {                                                                             \
        if (cond) {                                                                  \
            g_pass++;                                                                \
        } else {                                                                     \
            g_fail++;                                                                \
            fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, what);           \
        }                                                                            \
    } while (0)

static char *slurp(const char *dir, const char *name, size_t *len) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    return read_file(path, len);
}

/* 把 src 中首次出现的 from 替换为 to（malloc），用于模拟刷新后的新热榜内容 */
static char *replace_once(const char *src, const char *from, const char *to, size_t *out_len) {
    const char *p = strstr(src, from);
    if (!p) {
        *out_len = strlen(src);
        return xstrdup(src);
    }
    Buf b;
    buf_init(&b);
    buf_putn(&b, src, (size_t)(p - src));
    buf_puts(&b, to);
    buf_puts(&b, p + strlen(from));
    *out_len = b.len;
    return buf_detach(&b);
}

static int fake_fetch(void *vctx, const HttpRequest *req, FetchResp *resp) {
    FakeCtx *ctx = (FakeCtx *)vctx;
    memset(resp, 0, sizeof(*resp));
    ctx->requests++;
    if (ctx->fail_all) {
        resp->error = xstrdup("模拟断网");
        return -1;
    }
    const char *name = NULL;
    for (int hi = 0; hi < req->nheaders; hi++)
        if (req->headers[hi] && strcmp(req->headers[hi], "Cache-Control: no-cache") == 0)
            ctx->no_cache_seen = 1;
    if (strstr(req->url, "r.inews.qq.com/gw/event/hot_ranking_list")) {
        ctx->n_qqrank++;
        snprintf(ctx->last_qqrank_url, sizeof(ctx->last_qqrank_url), "%s", req->url);
        name = "qq_rank.json";
    } else if (strstr(req->url, "i.news.qq.com/web_feed/getHotModuleList") ||
               strstr(req->url, "i.news.qq.com/web_feed/getPCList")) {
        ctx->n_qqch++;
        snprintf(ctx->last_qqch_url, sizeof(ctx->last_qqch_url), "%s", req->url);
        int page = 1;
        const char *fp = strstr(req->body, "\"flush_num\":");
        if (fp) page = atoi(fp + 12);
        name = page > 1 ? "qq_channel_tech_p2.json" : "qq_channel_tech.json";
    } else if (strstr(req->url, "www.toutiao.com/hot-event/hot-board")) {
        ctx->n_tthot++;
        name = "tt_hot.json";
    } else if (strstr(req->url, "i.snssdk.com/api/news/feed/v88")) {
        ctx->n_ttch++;
        name = strstr(req->url, "max_behot_time") ? "tt_channel_finance_p2.json"
                                                 : "tt_channel_finance.json";
    } else if (strstr(req->url, "view.inews.qq.com/k/20261224A04ZSD00")) {
        name = "qq_article.html";
    } else if (strstr(req->url, "view.inews.qq.com/k/")) {
        name = "qq_channel_article.html";
    } else if (strstr(req->url, "m.toutiao.com/article/")) {
        name = "tt_article.html";
    } else if (strstr(req->url, "api/trending/topic/")) {
        name = "tt_topic.json";
    } else if (strstr(req->url, "api/feed/topic_innerflow/")) {
        name = "tt_feed.json";
    }
    if (!name) {
        resp->error = xstrdup("未配置夹具");
        return -1;
    }
    size_t len = 0;
    char *data = slurp(ctx->fixtures, name, &len);
    if (!data) {
        resp->error = xstrdup("夹具读取失败");
        return -1;
    }
    if (strcmp(name, "qq_rank.json") == 0 && ctx->qq_rank_fresh) {
        /* 替换夹具中所有同标题出现处（文章标题、hotEvent.title 等），列表显示 hotEvent.title */
        while (strstr(data, "这一年，世界这样读懂中国式现代化")) {
            char *fresh = replace_once(data, "这一年，世界这样读懂中国式现代化",
                                       "刷新验证：重新请求后的最新热榜标题", &len);
            free(data);
            data = fresh;
        }
    }
    resp->status = 200;
    resp->body = data;
    resp->len = len;
    return 0;
}

/* 记录一帧：局部帧先核对「区域外像素与上一帧完全一致」，再更新上一帧快照并写 PNG */
static void record_frame(PreviewCtx *pc, Canvas *c, int full, int partial, int rx, int ry, int rw,
                         int rh) {
    if (partial) {
        pc->partial_frames++;
        pc->last_px = rx;
        pc->last_py = ry;
        pc->last_pw = rw;
        pc->last_ph = rh;
        if (!pc->first_partial_valid) {
            pc->first_partial_valid = 1;
            pc->first_px = rx;
            pc->first_py = ry;
            pc->first_pw = rw;
            pc->first_ph = rh;
        }
        if (pc->prev_px && pc->prev_w == c->w && pc->prev_h == c->h) {
            int diff_out = 0;
            for (int y = 0; y < c->h && !diff_out; y++) {
                const unsigned char *cur = c->px + (size_t)y * c->w;
                const unsigned char *old = pc->prev_px + (size_t)y * c->w;
                int bad = 0, bx = -1;
                if (y < ry || y >= ry + rh) {
                    for (int x = 0; x < c->w; x++)
                        if (cur[x] != old[x]) { bad = 1; bx = x; break; }
                } else {
                    for (int x = 0; x < rx && !bad; x++)
                        if (cur[x] != old[x]) { bad = 1; bx = x; }
                    for (int x = rx + rw; x < c->w && !bad; x++)
                        if (cur[x] != old[x]) { bad = 1; bx = x; }
                }
                if (bad) {
                    diff_out = 1;
                    fprintf(stderr, "  局部帧区域外变化：label=%s rect=(%d,%d,%d,%d) at (%d,%d) %d->%d\n",
                            pc->label ? pc->label : "screen", rx, ry, rw, rh, bx, y, old[bx], cur[bx]);
                }
            }
            if (diff_out) pc->partial_dirty_outside++;
        }
    }
    if (!pc->prev_px || pc->prev_w != c->w || pc->prev_h != c->h) {
        free(pc->prev_px);
        pc->prev_px = (unsigned char *)malloc((size_t)c->w * (size_t)c->h);
        pc->prev_w = c->w;
        pc->prev_h = c->h;
    }
    if (pc->prev_px) memcpy(pc->prev_px, c->px, (size_t)c->w * (size_t)c->h);
    if (!pc->capture) return;
    pc->frames++;
    char path[1024];
    snprintf(path, sizeof(path), "%s/%02d_%s.png", pc->outdir, ++pc->seq,
             pc->label ? pc->label : "screen");
    canvas_write_png(c, path);
    if (partial) {
        printf("  [frame %02d] %s (partial=%d,%d,%d,%d)\n", pc->seq, path, rx, ry, rw, rh);
    } else {
        printf("  [frame %02d] %s (full=%d)\n", pc->seq, path, full);
    }
}

static void present_hook(void *vctx, Canvas *c, int full) {
    PreviewCtx *pc = (PreviewCtx *)vctx;
    pc->last_full = full;
    if (full) pc->full_frames++;
    record_frame(pc, c, full, 0, 0, 0, 0, 0);
}

static void present_partial_hook(void *vctx, Canvas *c, int x, int y, int w, int h) {
    PreviewCtx *pc = (PreviewCtx *)vctx;
    record_frame(pc, c, 0, 1, x, y, w, h);
}

static void tap_u(App *a, PreviewCtx *pc, const char *label, float ux, float uy) {
    pc->label = label;
    int x = (int)lroundf(ux * a->ui.s);
    int y = (int)lroundf(uy * a->ui.s);
    app_tap(a, x, y);
}

static int row_kind(const App *a, int i, const char *kind) {
    return i >= 0 && i < a->items.n && a->items.v[i].kind && strcmp(a->items.v[i].kind, kind) == 0;
}

static int app_hu_of(const App *a) {
    return (int)lroundf((float)a->canvas.h / a->ui.s);
}

/* 目录页每页行数与行心坐标（与 app.c 的布局一致，仅用于测试中定位点击坐标） */
static int list_row_h(const App *a) {
    int row_h = (app_hu_of(a) - 64 - 66 - 4) / 10;
    if (row_h < 40) row_h = 40;
    return row_h;
}

static float row_center_y(const App *a, int k) {
    int rh = list_row_h(a);
    return (float)(66 + 2 + k * rh) + (float)rh / 2.0f;
}

/* 统一「字体设置」面板布局（与 app.c draw_settings_* 一致，用于定位点击坐标） */
#define SETTINGS_TABS_DY 64
#define SETTINGS_TABS_H 44
#define SETTINGS_CONTENT_DY 124

static float settings_tab_x(int i) {
    int w = 552;
    int tw = (w - 32) / 3;
    return (float)(24 + 16 + i * tw + tw / 2);
}
static float settings_tab_y(void) { return (float)(68 + SETTINGS_TABS_DY + 22); }

static int settings_avail_h(const App *a, int extra_bottom) {
    int hu = app_hu_of(a);
    int y = 68, h = hu - y - 22;
    if (h < 300) h = 300;
    int ct = y + SETTINGS_CONTENT_DY;
    int avail = y + h - 10 - ct - extra_bottom;
    if (avail < 200) avail = 200;
    return avail;
}

static int picker_row_h(const App *a) {
    int row_h = settings_avail_h(a, 0) / 10;
    if (row_h > 76) row_h = 76;
    return row_h;
}

static float picker_row_cy(const App *a, int idx) {
    int hu = app_hu_of(a);
    int y = 68, h = hu - y - 22;
    if (h < 300) h = 300;
    int ct = y + SETTINGS_CONTENT_DY;
    int avail = settings_avail_h(a, 0);
    int row_h = picker_row_h(a);
    int start = ct + (avail - row_h * 10) / 2;
    return (float)(start + idx * row_h) + (float)row_h / 2.0f;
}

static int weight_row_h(const App *a) {
    int row_h = settings_avail_h(a, 32) / 5;
    if (row_h > 96) row_h = 96;
    return row_h;
}

static float weight_row_cy(const App *a, int idx) {
    int hu = app_hu_of(a);
    int y = 68, h = hu - y - 22;
    if (h < 300) h = 300;
    int ct = y + SETTINGS_CONTENT_DY;
    int avail = settings_avail_h(a, 32);
    int row_h = weight_row_h(a);
    int start = ct + (avail - row_h * 5) / 2;
    return (float)(start + idx * row_h) + (float)row_h / 2.0f;
}

static int preset_index(int pct) { return (pct - 60) / 10; }

/* 阅读页菜单：行心 y（设计单位） */
static float menu_row_cy(int i) { return (float)(66 + 6 + i * 58 + 29); }
#define MENU_FONT_ROW_X 470.0f
#define MENU_FONTFACE_ROW_X 470.0f
#define DOTS_X 540.0f
#define DOTS_Y 31.0f

/* 字体设置面板「字体」标签布局（与 app.c draw_settings_font_tab 一致） */
static int fontface_rows_of(const App *a) {
    int hu = app_hu_of(a);
    int y = 68, h = hu - y - 22;
    if (h < 300) h = 300;
    int list_top = y + SETTINGS_CONTENT_DY;
    int pager_h = 56;
    int avail = y + h - 10 - list_top - pager_h;
    if (avail < 120) avail = 120;
    int rows = avail / 58;
    if (rows > 10) rows = 10;
    if (rows < 4) rows = 4;
    return rows;
}

static float fontface_row_cy(const App *a, int k) {
    int hu = app_hu_of(a);
    int y = 68, h = hu - y - 22;
    if (h < 300) h = 300;
    int list_top = y + SETTINGS_CONTENT_DY;
    int pager_h = 56;
    int avail = y + h - 10 - list_top - pager_h;
    if (avail < 120) avail = 120;
    int rows = fontface_rows_of(a);
    int row_h = avail / rows;
    if (row_h > 78) row_h = 78;
    return (float)(list_top + k * row_h) + (float)row_h / 2.0f;
}

static float fontface_pager_cy(const App *a) {
    int hu = app_hu_of(a);
    int y = 68, h = hu - y - 22;
    if (h < 300) h = 300;
    return (float)(y + h - 56 + 28);
}

static int catalog_find(const App *a, const char *needle) {
    for (int i = 0; i < a->font_catalog.n; i++) {
        if (a->font_catalog.v[i].name && strstr(a->font_catalog.v[i].name, needle)) return i;
    }
    return -1;
}

static int settings_line_count(const char *home, const char *needle) {
    char p[1024];
    size_t sl = 0;
    snprintf(p, sizeof(p), "%s/settings.txt", home);
    char *s = read_file(p, &sl);
    int n = 0;
    if (s) {
        char *save = s;
        for (char *line = strtok(save, "\n"); line; line = strtok(NULL, "\n")) {
            if (strstr(line, needle)) n++;
        }
    }
    free(s);
    return n;
}

/* 取当前正文（非粗体）字号；找不到返回 0 */
static int body_px(const App *a) {
    for (int pg = 0; pg < a->nrpages; pg++)
        for (int i = 0; i < a->rpages[pg].n; i++) {
            RLine *ln = &a->rpages[pg].lines[i];
            if (ln->type == 0 && ln->bold == 0 && ln->text && *ln->text) return ln->px;
        }
    return 0;
}

/* 当前正文行的字重风格码（取文本行里出现最多的风格，正文行数远多于标题/元信息） */
static int body_style(const App *a) {
    int cnt[8];
    memset(cnt, 0, sizeof(cnt));
    for (int pg = 0; pg < a->nrpages; pg++)
        for (int i = 0; i < a->rpages[pg].n; i++) {
            RLine *ln = &a->rpages[pg].lines[i];
            if (ln->type == 0 && ln->text && *ln->text && ln->bold >= 0 && ln->bold < 8)
                cnt[ln->bold]++;
        }
    int best = 0;
    for (int i = 1; i < 8; i++)
        if (cnt[i] > cnt[best]) best = i;
    return best;
}

/* 所有页的排版行都应位于页脚（页码）上方 */
static int text_fits_footer(const App *a) {
    int hu = app_hu_of(a);
    int limit = hu - 46;
    for (int pg = 0; pg < a->nrpages; pg++)
        for (int i = 0; i < a->rpages[pg].n; i++) {
            RLine *ln = &a->rpages[pg].lines[i];
            if (ln->type == 0 && ln->y > limit) return 0;
        }
    return 1;
}

/* 翻开目录到指定条目所在页（不落盘），返回该条目在本页的行号 */
static int goto_row(App *a, PreviewCtx *pc, int idx) {
    int rows = a->list_rows > 0 ? a->list_rows : 10;
    int want = idx / rows;
    int saved = pc->capture;
    pc->capture = 0;
    int guard = 0;
    while (a->list_page < want && guard++ < 40) tap_u(a, pc, "pg_next", 490, 868);
    while (a->list_page > want && guard++ < 80) tap_u(a, pc, "pg_prev", 90, 868);
    pc->capture = saved;
    return idx - a->list_page * rows;
}

static int open_reader_menu(App *a, PreviewCtx *pc) {
    tap_u(a, pc, "reader_menu", DOTS_X, DOTS_Y);
    return a->reader_panel;
}

static int settings_has(const char *home, const char *needle) {
    char p[1024];
    size_t sl = 0;
    snprintf(p, sizeof(p), "%s/settings.txt", home);
    char *s = read_file(p, &sl);
    int ok = s && strstr(s, needle) != NULL;
    free(s);
    return ok;
}

int main(int argc, char **argv) {
    const char *fixtures = argc > 1 ? argv[1] : "tests/fixtures";
    const char *fonts = argc > 2 ? argv[2] : "fonts/noto";
    const char *outdir = argc > 3 ? argv[3] : "preview";
    char home_tmpl[256];
    snprintf(home_tmpl, sizeof(home_tmpl), "/tmp/nr-preview-home-%ld-%ld", (long)getpid(),
             (long)time(NULL));
    mkdir_p(home_tmpl);
    const char *home = home_tmpl;
    char reg[1024], bold[1024];
    snprintf(reg, sizeof(reg), "%s/NotoSansSC-Regular.otf", fonts);
    snprintf(bold, sizeof(bold), "%s/NotoSansSC-Bold.otf", fonts);
    Font *font = font_load(reg, bold);
    if (!font_ready(font)) {
        fprintf(stderr, "字体加载失败：%s\n", reg);
        return 1;
    }

    /* 测试用字体文件夹（NEWSREADER_FONT_DIRS）：SampleSong（Regular/Bold 同族配对）、
     * SampleFont1..9（用于字体列表翻页）；macOS 上有冬青黑体则一并软链，截图更真实 */
    {
        char fdir[1200], absreg[PATH_MAX], absbold[PATH_MAX], dst[1400], src[PATH_MAX];
        snprintf(fdir, sizeof(fdir), "%s/userfonts", home);
        mkdir_p(fdir);
        if (realpath(reg, absreg) && realpath(bold, absbold)) {
            snprintf(dst, sizeof(dst), "%s/SampleSong-Regular.otf", fdir);
            if (symlink(absreg, dst) != 0) { /* 已存在则忽略 */ }
            snprintf(dst, sizeof(dst), "%s/SampleSong-Bold.otf", fdir);
            if (symlink(absbold, dst) != 0) { }
            for (int i = 1; i <= 9; i++) {
                snprintf(dst, sizeof(dst), "%s/SampleFont%d-Regular.otf", fdir, i);
                if (symlink(absreg, dst) != 0) { }
            }
        }
        if (access("/System/Library/Fonts/Hiragino Sans GB.ttc", R_OK) == 0) {
            snprintf(dst, sizeof(dst), "%s/Hiragino Sans GB.ttc", fdir);
            if (symlink("/System/Library/Fonts/Hiragino Sans GB.ttc", dst) != 0) { }
        }
        (void)src;
        setenv("NEWSREADER_FONT_DIRS", fdir, 1);
    }

    FakeCtx fake;
    memset(&fake, 0, sizeof(fake));
    fake.fixtures = fixtures;
    PreviewCtx pc;
    memset(&pc, 0, sizeof(pc));
    pc.outdir = outdir;
    pc.label = "home";
    pc.capture = 1;

    DisplayHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.present = present_hook;
    hooks.present_partial = present_partial_hook;
    hooks.ctx = &pc;

    App app;
    app_init(&app, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, hooks);
    app_start(&app);
    CHECK(app.screen == SCREEN_HOME, "启动进入书架");
    CHECK(app.offline.n == 0, "初始无离线文章");
    CHECK(pc.frames == 1, "启动渲染一帧");
    CHECK(pc.full_frames == 0 && pc.last_full == 0, "启动首帧不做整屏带闪刷新");
    CHECK(app.items.n == 0 && app.list_title == NULL && app.feed == NULL,
          "启动时列表缓存为空（进入热榜/板块必重新请求）");
    CHECK(fake.requests == 0, "启动不预取网络，进入热榜/板块时请求");
    CHECK(app.font_name && strcmp(app.font_name, "思源黑体") == 0, "默认字体为内置思源黑体");

    /* 1. 腾讯新闻热榜 -> 目录（每页 10 条）-> 第 10 条 -> 返回 -> 第一篇 */
    tap_u(&app, &pc, "list_qq_hot", 300, 198);
    CHECK(app.screen == SCREEN_LIST, "热榜进入目录");
    CHECK(pc.last_full == 0 && pc.full_frames == 0, "应用内进入目录不触发整屏带闪刷新");
    CHECK(pc.partial_frames == 1, "进入热榜的加载遮罩只做 1 次局部刷新");
    CHECK(pc.first_px == 91 && pc.first_py == 498 && pc.first_pw == 617 && pc.first_ph == 204,
          "加载遮罩局部刷新区域为居中提示框（预览屏 91,498,617,204）");
    CHECK(pc.partial_dirty_outside == 0, "加载遮罩局部刷新区域外像素与上一帧一致");
    CHECK(fake.n_qqrank == 1 && fake.n_qqch == 0, "进入腾讯热榜发起 1 次热榜请求");
    CHECK(app.items.n == 50, "热榜 50 条");
    CHECK(app.has_more == 0, "热榜无更多");
    CHECK(app.list_title && strcmp(app.list_title, "腾讯新闻 · 热榜") == 0, "目录标题");
    CHECK(app.list_rows == 10, "目录每页 10 条");
    CHECK(app.list_pages == 5, "热榜 50 条分 5 页");
    CHECK(list_row_h(&app) == 76, "预览屏目录行高 76 单位");
    /* 一页内第 10 条可点开（证明 10 条都在本页可点区） */
    tap_u(&app, &pc, "reader_qq_10", 300, row_center_y(&app, 9));
    CHECK(app.screen == SCREEN_READER && app.reader_index == 9, "点击第 10 条打开第 10 篇");
    CHECK(pc.last_full == 0 && pc.full_frames == 0, "打开文章及加载弹层不触发整屏带闪刷新");
    CHECK(app.rdoc.nparas > 0, "第 10 篇正文有内容");
    tap_u(&app, &pc, "list_back_from_10", 80, 30);
    CHECK(app.screen == SCREEN_LIST && app.list_page == 0, "返回目录仍在第 1 页");
    CHECK(app.items.n == 50, "返回目录条目仍在");

    tap_u(&app, &pc, "reader_qq_1", 300, row_center_y(&app, 0));
    CHECK(app.screen == SCREEN_READER, "打开第一篇");
    CHECK(app.reader_index == 0 && app.nrpages >= 1 && app.rdoc.nparas > 0, "正文与分页");
    CHECK(app.reader_saved == 0, "未保存标记");
    CHECK(app.rpages[0].n > 0, "首页有排版行");
    CHECK(text_fits_footer(&app), "正文排版不压页脚页码");

    /* 2. 统一字体设置面板：⋯ → 字体设置 → 字号标签（80% / 60% / 150% / 100%） */
    {
        int nr100 = app.nrpages;
        int px100 = body_px(&app);
        CHECK(app.font_pct == 100, "默认阅读字号 100%");
        CHECK(app.font_weight == FONT_WEIGHT_DEFAULT, "默认阅读粗细 常规");
        CHECK(px100 > 0, "正文有实际像素字号");

        /* ⋯ 打开菜单，点外面关闭且不翻页 */
        pc.capture = 0;
        CHECK(open_reader_menu(&app, &pc) == 1, "⋯ 打开阅读菜单");
        CHECK(app.screen == SCREEN_READER, "打开菜单不离开阅读页");
        tap_u(&app, &pc, "menu_outside", 100, 500);
        CHECK(app.reader_panel == 0 && app.reader_page == 0 && app.screen == SCREEN_READER,
              "点菜单外关闭菜单且不翻页");
        /* 返回键先关闭菜单 */
        open_reader_menu(&app, &pc);
        pc.label = "menu_back_key";
        app_key(&app, APP_KEY_BACK);
        CHECK(app.reader_panel == 0 && app.screen == SCREEN_READER, "返回键先关闭浮层");
        /* 菜单只剩 4 项：上一篇 / 下一篇 / 保存离线 / 字体设置；打开统一面板并返回 */
        pc.capture = 0;
        tap_u(&app, &pc, "menu_to_settings", DOTS_X, DOTS_Y);
        tap_u(&app, &pc, "settings_cancel", MENU_FONT_ROW_X, menu_row_cy(3));
        CHECK(app.reader_panel == 2 && app.settings_tab == 0, "菜单「字体设置」进入统一设置面板（字号标签）");
        pc.capture = 1;
        tap_u(&app, &pc, "settings_cancel", 80, 96);
        CHECK(app.reader_panel == 0 && app.font_pct == 100 && app.screen == SCREEN_READER,
              "设置面板返回不改变字号");

        /* 打开统一面板，在面板内连续选 80% / 60% / 150% / 100%，选完不用退出面板 */
        pc.capture = 1;
        tap_u(&app, &pc, "reader_menu_open", DOTS_X, DOTS_Y);
        tap_u(&app, &pc, "settings_size_tab", MENU_FONT_ROW_X, menu_row_cy(3));
        CHECK(app.reader_panel == 2 && app.settings_tab == 0, "再次进入统一设置面板");
        tap_u(&app, &pc, "reader_font_80", 300, picker_row_cy(&app, preset_index(80)));
        CHECK(app.reader_panel == 2 && app.settings_tab == 0, "选字号后留在统一设置面板");
        CHECK(app.screen == SCREEN_READER, "字号面板覆盖在阅读页上");
        CHECK(app.font_pct == 80, "选择 80% 字号");
        int px80 = body_px(&app);
        CHECK(px80 > 0 && px80 < px100, "80% 正文字号小于 100%");
        CHECK(app.nrpages <= nr100, "字号缩小页数不增加");
        CHECK(app.reader_page >= 0 && app.reader_page < app.nrpages, "选字号后页码有效");
        CHECK(settings_has(home, "reader_font=80"), "字号 80% 写入 settings.txt");

        tap_u(&app, &pc, "reader_font_60", 300, picker_row_cy(&app, preset_index(60)));
        CHECK(app.font_pct == 60 && app.reader_panel == 2, "面板内继续选更小字号 60%");
        int px60 = body_px(&app);
        CHECK(px60 > 0 && px60 < px80, "60% 正文比 80% 更小");
        CHECK(app.nrpages <= nr100 && app.reader_page >= 0 && app.reader_page < app.nrpages,
              "60% 分页有效");
        CHECK(settings_has(home, "reader_font=60"), "字号 60% 写入 settings.txt");

        tap_u(&app, &pc, "reader_font_150", 300, picker_row_cy(&app, preset_index(150)));
        CHECK(app.font_pct == 150 && app.reader_panel == 2, "面板内选上限 150%");
        int px150 = body_px(&app);
        CHECK(px150 > px100, "150% 正文比 100% 更大");
        CHECK(app.nrpages >= nr100 && app.reader_page >= 0 && app.reader_page < app.nrpages,
              "150% 分页有效");
        CHECK(text_fits_footer(&app), "150% 正文不压页脚");

        tap_u(&app, &pc, "reader_font_100", 300, picker_row_cy(&app, preset_index(100)));
        CHECK(app.font_pct == 100 && app.nrpages == nr100 && app.reader_panel == 2,
              "面板内选回 100% 页数还原");
        CHECK(app.reader_page >= 0 && app.reader_page < app.nrpages, "恢复 100% 页码有效");
        CHECK(settings_has(home, "reader_font=100"), "字号 100% 写入 settings.txt");
        pc.capture = 0;
        tap_u(&app, &pc, "settings_close_after_size", 80, 96);
        CHECK(app.reader_panel == 0 && app.screen == SCREEN_READER, "关闭设置面板回到阅读页");
    }

    /* 2b. 字体标签：⋯ → 字体设置 → 字体 → 扫描内置 + 字体文件夹 → 翻页 → 切换字体并持久化 */
    {
        int pages_before_font = app.nrpages;
        pc.capture = 0;
        CHECK(open_reader_menu(&app, &pc) == 1, "打开菜单准备选字体");
        tap_u(&app, &pc, "settings_open_for_font", MENU_FONT_ROW_X, menu_row_cy(3));
        CHECK(app.reader_panel == 2 && app.settings_tab == 0, "打开统一面板准备切到字体标签");
        tap_u(&app, &pc, "settings_font_tab", settings_tab_x(2), settings_tab_y());
        CHECK(app.reader_panel == 2 && app.settings_tab == 2, "面板内切到「字体」标签");
        CHECK(app.font_catalog.n >= 11, "字体列表含内置与字体文件夹字体");
        CHECK(app.fontface_rows == 10, "预览屏字体标签每页 10 行");
        int builtin_idx = catalog_find(&app, "思源黑体");
        int ss_idx = catalog_find(&app, "SampleSong");
        CHECK(builtin_idx == 0, "内置思源黑体排在字体列表第一位");
        CHECK(ss_idx >= 0, "字体列表含字体文件夹里的 SampleSong");
        int bold_listed = 0, src_folder = 0, src_builtin = 0;
        for (int i = 0; i < app.font_catalog.n; i++) {
            FontEntry *e = &app.font_catalog.v[i];
            if (strstr(e->path, "SampleSong-Bold") || strstr(e->name, "Bold")) bold_listed++;
            if (strcmp(e->source, "字体文件夹") == 0) src_folder++;
            if (strcmp(e->source, "内置") == 0) src_builtin++;
        }
        CHECK(bold_listed == 0, "Bold 变体不单独列在字体列表中");
        CHECK(src_builtin == 1 && src_folder >= 10, "字体来源标记为 内置 / 字体文件夹");
        int pages = (app.font_catalog.n + app.fontface_rows - 1) / app.fontface_rows;
        CHECK(pages >= 2 && ss_idx >= app.fontface_rows, "SampleSong 位于第 2 页（验证翻页）");
        pc.capture = 1;
        pc.label = "fontface_panel";
        app_render(&app);
        /* 下一页 / 上一页 */
        pc.label = "fontface_page2";
        tap_u(&app, &pc, "fontface_next", 470, fontface_pager_cy(&app));
        CHECK(app.fontface_page == 1, "字体列表翻到第 2 页");
        pc.capture = 0;
        tap_u(&app, &pc, "fontface_prev", 90, fontface_pager_cy(&app));
        CHECK(app.fontface_page == 0, "字体列表翻回第 1 页");
        tap_u(&app, &pc, "fontface_next_again", 470, fontface_pager_cy(&app));
        CHECK(app.fontface_page == 1, "再次翻到第 2 页准备选择 SampleSong");
        int row = ss_idx - app.fontface_page * app.fontface_rows;
        CHECK(row >= 0 && row < app.fontface_rows, "SampleSong 在本页行范围内");
        tap_u(&app, &pc, "reader_font_SampleSong", 300, fontface_row_cy(&app, row));
        CHECK(app.reader_panel == 2 && app.settings_tab == 2 && app.screen == SCREEN_READER,
              "选字体后留在统一设置面板的字体标签");
        CHECK(app.font_path && strstr(app.font_path, "SampleSong-Regular.otf") != NULL,
              "当前字体切换为 SampleSong-Regular");
        CHECK(app.font_name && strcmp(app.font_name, "SampleSong") == 0, "字体显示名去掉 -Regular 后缀");
        CHECK(app.font_owned && app.font == app.font_owned, "新字体由 App 加载并持有");
        CHECK(app.nrpages >= 1 && app.reader_page >= 0 && app.reader_page < app.nrpages &&
                  text_fits_footer(&app),
              "换字体后重新分页且页码有效、不压页脚");
        CHECK(settings_line_count(home, "reader_font_path=") == 1 &&
                  settings_has(home, "SampleSong-Regular.otf"),
              "字体路径写入 settings.txt（仅一行）");
        CHECK(app.font_pct == 100 && settings_has(home, "reader_font=100"), "换字体不影响字号设置");
        pc.capture = 1;
        pc.label = "fontface_selected";
        app_render(&app);
        pc.capture = 0;
        tap_u(&app, &pc, "close_settings_after_font", 80, 96);
        CHECK(app.reader_panel == 0 && app.screen == SCREEN_READER, "关闭设置面板回到阅读页（新字体）");
        pc.capture = 1;
        pc.label = "reader_font_SampleSong";
        app_render(&app);
        /* 再切回内置思源黑体：字体路径从 settings.txt 移除、页数还原 */
        pc.capture = 0;
        open_reader_menu(&app, &pc);
        tap_u(&app, &pc, "settings_open_for_builtin", MENU_FONT_ROW_X, menu_row_cy(3));
        tap_u(&app, &pc, "settings_font_tab_again", settings_tab_x(2), settings_tab_y());
        CHECK(app.reader_panel == 2 && app.settings_tab == 2 && app.fontface_page == 0,
              "再次打开字体标签从第 1 页开始（列表已缓存）");
        pc.capture = 1;
        tap_u(&app, &pc, "reader_font_builtin", 300, fontface_row_cy(&app, builtin_idx));
        CHECK(app.reader_panel == 2 && app.font_name && strcmp(app.font_name, "思源黑体") == 0,
              "切回内置思源黑体（面板保持打开）");
        CHECK(app.font_path && strstr(app.font_path, "NotoSansSC-Regular.otf") != NULL,
              "当前字体文件回到内置 NotoSansSC-Regular.otf");
        CHECK(settings_line_count(home, "reader_font_path=") == 0, "切回内置字体后 settings.txt 不再记录字体路径");
        CHECK(app.nrpages == pages_before_font && app.reader_page == 0, "切回内置字体后页数还原");
        CHECK(app.font_pct == 100, "字体切换不改变字号");
        pc.capture = 0;
        tap_u(&app, &pc, "close_settings_after_builtin", 80, 96);
        CHECK(app.reader_panel == 0, "关闭设置面板");
    }

    /* 2c. 粗细标签：细 / 常规 / 中粗 / 粗 / 特粗，五档即时生效、重排保位置并持久化 */
    {
        int nr_default = app.nrpages;
        pc.capture = 0;
        open_reader_menu(&app, &pc);
        tap_u(&app, &pc, "settings_open_for_weight", MENU_FONT_ROW_X, menu_row_cy(3));
        tap_u(&app, &pc, "settings_weight_tab", settings_tab_x(1), settings_tab_y());
        CHECK(app.reader_panel == 2 && app.settings_tab == 1, "面板内切到「粗细」标签");
        CHECK(app.font_weight == FONT_WEIGHT_DEFAULT && body_style(&app) == FONT_STYLE_REGULAR,
              "默认粗细为常规，正文使用常规字形");
        pc.capture = 1;
        pc.label = "settings_weight_panel";
        app_render(&app);

        tap_u(&app, &pc, "weight_thin", 300, weight_row_cy(&app, 0));
        CHECK(app.font_weight == 0 && app.settings_tab == 1, "选择「细」");
        CHECK(body_style(&app) == FONT_STYLE_THIN, "正文切换为细体字形");
        CHECK(app.nrpages >= 1 && app.reader_page >= 0 && app.reader_page < app.nrpages &&
                  text_fits_footer(&app),
              "细体重新分页且页码有效");
        CHECK(settings_has(home, "reader_weight=0"), "粗细 0 写入 settings.txt");

        tap_u(&app, &pc, "weight_medium", 300, weight_row_cy(&app, 2));
        CHECK(app.font_weight == 2 && body_style(&app) == FONT_STYLE_MEDIUM, "选择「中粗」使用中粗字形");
        CHECK(settings_has(home, "reader_weight=2"), "粗细 2 写入 settings.txt");
        CHECK(settings_has(home, "reader_font=100"), "调粗细不影响字号设置");

        tap_u(&app, &pc, "weight_bold", 300, weight_row_cy(&app, 3));
        CHECK(app.font_weight == 3 && body_style(&app) == FONT_STYLE_BOLD, "选择「粗」使用粗体字形");
        CHECK(app.nrpages >= 1 && app.reader_page >= 0 && app.reader_page < app.nrpages,
              "粗体分页有效");
        CHECK(settings_has(home, "reader_weight=3"), "粗细 3 写入 settings.txt");

        tap_u(&app, &pc, "weight_heavy", 300, weight_row_cy(&app, 4));
        CHECK(app.font_weight == 4 && body_style(&app) == FONT_STYLE_HEAVY, "选择「特粗」使用特粗字形");
        CHECK(settings_has(home, "reader_weight=4"), "粗细 4 写入 settings.txt");
        CHECK(app.nrpages >= 1 && app.reader_page >= 0 && app.reader_page < app.nrpages &&
                  text_fits_footer(&app),
              "特粗分页有效且不压页脚");

        /* 关闭面板看特粗正文实际排版，再进面板选回常规 */
        pc.capture = 1;
        pc.label = "reader_weight_heavy";
        app_key(&app, APP_KEY_BACK);
        CHECK(app.reader_panel == 0 && app.screen == SCREEN_READER, "特粗状态下关闭面板看正文");
        CHECK(app.font_weight == 4, "关闭面板不改变已选粗细");
        pc.capture = 0;
        open_reader_menu(&app, &pc);
        tap_u(&app, &pc, "settings_open_for_normal", MENU_FONT_ROW_X, menu_row_cy(3));
        tap_u(&app, &pc, "settings_weight_tab_again", settings_tab_x(1), settings_tab_y());
        CHECK(app.reader_panel == 2 && app.settings_tab == 1 && app.font_weight == 4,
              "再次进入粗细标签保留当前特粗标记");
        tap_u(&app, &pc, "weight_normal", 300, weight_row_cy(&app, 1));
        CHECK(app.font_weight == 1 && body_style(&app) == FONT_STYLE_REGULAR, "选回「常规」");
        CHECK(app.nrpages == nr_default, "恢复常规后页数与默认一致");
        CHECK(settings_has(home, "reader_weight=1"), "粗细 1 写入 settings.txt");
        pc.capture = 0;
        tap_u(&app, &pc, "settings_close_after_weight", 80, 96);
        CHECK(app.reader_panel == 0 && app.screen == SCREEN_READER, "关闭设置面板回到阅读页");
    }

    /* 3. 菜单「上一篇/下一篇」切换文章；正文点按、滑动翻页 */
    {
        pc.capture = 0;
        open_reader_menu(&app, &pc);
        tap_u(&app, &pc, "menu_next_article", MENU_FONT_ROW_X, menu_row_cy(1));
        CHECK(app.screen == SCREEN_READER && app.reader_index == 1 && app.reader_page == 0,
              "非末页菜单下一篇直接切到下一篇文章（不翻页）");
        CHECK(app.reader_panel == 0, "切换文章后菜单关闭");
        open_reader_menu(&app, &pc);
        tap_u(&app, &pc, "menu_prev_article", MENU_FONT_ROW_X, menu_row_cy(0));
        CHECK(app.screen == SCREEN_READER && app.reader_index == 0 && app.reader_page == 0,
              "菜单上一篇切回上一篇文章");
        CHECK(app.reader_panel == 0, "上一篇后菜单关闭");
    }
    if (app.nrpages > 1) {
        pc.capture = 1;
        tap_u(&app, &pc, "reader_qq_2", 300, 420);
        CHECK(app.reader_index == 0 && app.reader_page == 1, "点按正文翻到第 2 页");
        pc.label = "reader_prev_swipe";
        app_swipe(&app, 160, 500, 640, 500);
        CHECK(app.reader_index == 0 && app.reader_page == 0, "右滑回上一页");
        pc.label = "reader_next_swipe";
        app_swipe(&app, 640, 500, 160, 500);
        CHECK(app.reader_index == 0 && app.reader_page == 1, "左滑翻下一页");
    }
    /* 翻到本文末页，菜单「下一篇」切到下一篇文章 */
    {
        pc.capture = 0;
        int guard = 0;
        while (app.reader_index == 0 && app.reader_page + 1 < app.nrpages && guard++ < 200)
            tap_u(&app, &pc, "reader_flip", 300, 420);
        pc.capture = 1;
        CHECK(app.reader_index == 0 && app.reader_page == app.nrpages - 1, "翻到本文末页");
        tap_u(&app, &pc, "reader_menu_last", DOTS_X, DOTS_Y);
        tap_u(&app, &pc, "reader_qq_next_article", MENU_FONT_ROW_X, menu_row_cy(1));
        CHECK(app.screen == SCREEN_READER && app.reader_index == 1, "末页菜单下一篇切到下一篇文章");
        CHECK(app.reader_index == 1 && app.reader_page == 0, "新文章从第 1 页开始");
    }

    CHECK(pc.partial_frames >= 4, "进入列表/打开文章/换字体等加载遮罩均走局部刷新");
    CHECK(pc.partial_dirty_outside == 0, "加载遮罩局部帧的刷新区域外像素均未变化");

    /* 4. 菜单「保存离线」 */
    tap_u(&app, &pc, "reader_menu_save", DOTS_X, DOTS_Y);
    tap_u(&app, &pc, "reader_saved", MENU_FONT_ROW_X, menu_row_cy(2));
    CHECK(app.reader_panel == 0, "保存后菜单关闭");
    CHECK(app.reader_saved == 1, "保存离线标记");
    CHECK(app.offline.n == 1, "离线索引刷新");
    {
        char p[1024];
        snprintf(p, sizeof(p), "%s/offline/index.tsv", home);
        CHECK(file_exists(p), "index.tsv 已写出");
        snprintf(p, sizeof(p), "%s/offline/%s.html", home,
                 app.offline.n > 0 ? app.offline.v[0].base : "x");
        CHECK(file_exists(p), "离线 HTML 已写出");
    }

    tap_u(&app, &pc, "list_after_reader", 80, 30);
    CHECK(app.screen == SCREEN_LIST && app.list_offline == 0, "阅读页返回目录");
    tap_u(&app, &pc, "home_with_offline", 80, 30);
    CHECK(app.screen == SCREEN_HOME && app.offline.n == 1, "目录返回书架并显示离线");

    /* 5. 离线文章读取 */
    tap_u(&app, &pc, "reader_offline", 300, 644 + 35);
    CHECK(app.screen == SCREEN_READER && app.reader_saved == 1, "离线文章重开");
    CHECK(app.reader_index == 0 && app.rdoc.nparas > 0, "离线正文恢复");
    tap_u(&app, &pc, "list_offline", 80, 30);
    CHECK(app.screen == SCREEN_LIST && app.list_offline == 1 && app.items.n == 1, "离线列表");
    tap_u(&app, &pc, "home_after_offline", 80, 30);
    CHECK(app.screen == SCREEN_HOME, "离线列表返回书架");

    /* 5b. 刷新机制：从书架重新点进热榜必须重新请求第一页，显示最新内容 */
    {
        int before_rank = fake.n_qqrank;
        int before_req = fake.requests;
        char prev_qqrank_url[512];
        snprintf(prev_qqrank_url, sizeof(prev_qqrank_url), "%s", fake.last_qqrank_url);
        fake.qq_rank_fresh = 1;
        pc.capture = 1;
        tap_u(&app, &pc, "refresh_list_qq_hot", 300, 198);
        CHECK(app.screen == SCREEN_LIST && app.list_title &&
                  strcmp(app.list_title, "腾讯新闻 · 热榜") == 0,
              "重新点进腾讯热榜进入目录");
        CHECK(fake.n_qqrank == before_rank + 1 && fake.requests > before_req,
              "重新进入热榜重新发起请求");
        CHECK(strstr(fake.last_qqrank_url, "hot_ranking_list") != NULL &&
                  strstr(fake.last_qqrank_url, "_t=") != NULL &&
                  strcmp(fake.last_qqrank_url, prev_qqrank_url) != 0 &&
                  fake.no_cache_seen,
              "热榜请求带唯一 _t 防缓存参数与 Cache-Control: no-cache");
        CHECK(app.list_updated[0] != '\0' && strlen(app.list_updated) == 8 &&
                  app.list_updated[2] == ':' && app.list_updated[5] == ':',
              "目录页记录本次请求时间 HH:MM:SS（本机时区，非 UTC）");
        CHECK(app.list_page == 0 && app.items.n == 50, "重新进入从第 1 页重新加载 50 条");
        CHECK(app.items.n > 0 && app.items.v[0].title && strstr(app.items.v[0].title, "刷新验证") != NULL,
              "目录显示本次请求到的最新标题");
        /* 点目录右上角「更新时间」直接重新请求当前列表 */
        {
            int before_r2 = fake.n_qqrank;
            tap_u(&app, &pc, "refresh_list_topbar", 470, 31);
            CHECK(app.screen == SCREEN_LIST && fake.n_qqrank == before_r2 + 1,
                  "点目录右上角更新时间立即重新请求当前列表");
            CHECK(app.list_updated[0] != '\0' && strlen(app.list_updated) == 8,
                  "刷新后更新时间保留完整 HH:MM:SS");
        }
        /* 停留在目录页不离开：超过 10 分钟由主循环静默自动刷新最新列表 */
        {
            long long base = (long long)time(NULL);
            int before_r3 = fake.n_qqrank;
            app_set_now(&app, base);
            app_tick(&app);
            CHECK(fake.n_qqrank == before_r3, "目录页 10 分钟内不重复自动刷新");
            app_set_now(&app, base + 601);
            app_tick(&app);
            CHECK(fake.n_qqrank == before_r3 + 1 && app.screen == SCREEN_LIST,
                  "目录页停留超过 10 分钟自动重新请求最新列表");
            app_set_now(&app, 0);
        }
        fake.qq_rank_fresh = 0;
        tap_u(&app, &pc, "home_after_refresh", 80, 30);
        CHECK(app.screen == SCREEN_HOME, "刷新测试后返回书架");
    }

    /* 6. 板块页：腾讯 26 个板块（3 页）、头条 25 个板块（3 页），全部可翻到 */
    tap_u(&app, &pc, "channels_qq", 300, 302);
    CHECK(app.screen == SCREEN_CHANNELS && app.channels_tab == 0, "进入腾讯板块");
    CHECK(app.channels_per == 12, "腾讯板块每页 12 个");
    tap_u(&app, &pc, "channels_qq_p2", 470, 868);
    CHECK(app.channels_page == 1, "腾讯板块第 2 页");
    tap_u(&app, &pc, "channels_qq_p3", 470, 868);
    CHECK(app.channels_page == 2, "腾讯板块第 3 页");
    tap_u(&app, &pc, "channels_qq_p3_end", 470, 868);
    CHECK(app.channels_page == 2, "腾讯板块末页不越界（26 个板块共 3 页）");
    tap_u(&app, &pc, "channels_qq_back_to_p2", 80, 868);
    CHECK(app.channels_page == 1, "腾讯板块回到第 2 页");
    /* 第 2 页最后一格是「历史」（getPCList 板块），点开验证新板块能加载 */
    pc.capture = 1;
    tap_u(&app, &pc, "list_qq_history", 157, 710);
    CHECK(app.screen == SCREEN_LIST && app.list_title &&
              strcmp(app.list_title, "腾讯新闻 · 历史") == 0,
          "腾讯历史板块目录");
    CHECK(app.feed && strcmp(app.feed->key, "qq_history") == 0 && app.items.n > 0,
          "历史板块走 getPCList 加载到条目");
    tap_u(&app, &pc, "home_after_qq_history", 80, 30);
    CHECK(app.screen == SCREEN_HOME, "历史目录返回书架");
    pc.capture = 1;
    tap_u(&app, &pc, "channels_qq_again", 300, 302);
    CHECK(app.screen == SCREEN_CHANNELS && app.channels_page == 0, "重新进入腾讯板块从第 1 页开始");
    pc.capture = 0;
    tap_u(&app, &pc, "channels_tt", 433, 102);
    CHECK(app.channels_tab == 1 && app.channels_page == 0, "切到头条板块");
    pc.capture = 1;
    tap_u(&app, &pc, "channels_tt_p2", 470, 868);
    CHECK(app.channels_page == 1, "头条板块第 2 页");
    tap_u(&app, &pc, "channels_tt_p3", 470, 868);
    CHECK(app.channels_page == 2, "头条板块第 3 页");
    tap_u(&app, &pc, "channels_tt_p3_end", 470, 868);
    CHECK(app.channels_page == 2, "头条板块末页不越界（25 个板块共 3 页）");
    tap_u(&app, &pc, "channels_tt_p2_back", 80, 868);
    tap_u(&app, &pc, "channels_tt_p1_back", 80, 868);
    CHECK(app.channels_page == 0, "头条板块翻回第 1 页");
    pc.capture = 1;
    tap_u(&app, &pc, "list_tt_finance", 431, 190);
    CHECK(app.screen == SCREEN_LIST && app.list_title &&
              strcmp(app.list_title, "今日头条 · 财经") == 0,
          "头条财经目录");
    int n_fin = app.items.n;
    CHECK(n_fin >= 6 && app.has_more == 1, "头条财经首批条目与 has_more");
    CHECK(app.list_rows == 10, "头条目录每页 10 条");

    /* 7. 加载更多 + 滑动翻页 */
    {
        CHECK(n_fin <= 10, "首批条目不足一页（10 条内）");
        int k = goto_row(&app, &pc, n_fin);
        CHECK(app.list_page == 0 && k == n_fin, "加载更多行位于第 1 页");
        pc.capture = 1;
        tap_u(&app, &pc, "list_tt_finance_more", 300, row_center_y(&app, k));
        CHECK(app.items.n > n_fin, "加载更多追加条目");
        CHECK(app.list_page == n_fin / 10, "加载更多后定位到新内容页");
        int pages_after = app.list_pages;
        CHECK(pages_after >= 2, "加载更多后多于一页");
        if (pages_after >= 2 && app.list_page == 0) {
            pc.label = "list_tt_finance_swipe";
            app_swipe(&app, 720, 600, 240, 610);
            CHECK(app.list_page == 1, "左滑翻到第 2 页");
            pc.label = "list_tt_finance_swipe_back";
            app_swipe(&app, 240, 600, 720, 610);
            CHECK(app.list_page == 0, "右滑回第 1 页");
        }
    }

    /* 8. 微头条：无需网络直接阅读 */
    {
        int found = -1;
        for (int i = 0; i < app.items.n; i++) {
            if (row_kind(&app, i, "tt_micro")) {
                found = i;
                break;
            }
        }
        CHECK(found >= 0, "存在微头条条目");
        if (found >= 0) {
            int k = goto_row(&app, &pc, found);
            CHECK(k >= 0 && k < 10 && app.list_page == found / 10, "微头条定位在目录页内");
            int req_before = fake.requests;
            pc.capture = 1;
            tap_u(&app, &pc, "reader_tt_micro", 300, row_center_y(&app, k));
            CHECK(app.screen == SCREEN_READER && app.rdoc.nparas >= 1, "微头条阅读");
            CHECK(fake.requests == req_before, "微头条不发起网络请求");
            tap_u(&app, &pc, "list_after_micro", 80, 30);
            CHECK(app.screen == SCREEN_LIST, "微头条返回目录");
        }
    }
    pc.capture = 1;
    tap_u(&app, &pc, "home_after_tt", 80, 30);
    CHECK(app.screen == SCREEN_HOME, "回到书架");
    pc.capture = 1;

    /* 9. 今日头条热榜 -> 话题聚合 */
    tap_u(&app, &pc, "list_tt_hot", 300, 406);
    CHECK(app.screen == SCREEN_LIST && app.items.n == 50, "头条热榜 50 条");
    CHECK(app.list_rows == 10 && app.list_pages == 5, "头条热榜每页 10 条共 5 页");
    {
        int ti = -1;
        for (int i = 0; i < app.items.n; i++) {
            if (row_kind(&app, i, "tt_topic")) {
                ti = i;
                break;
            }
        }
        CHECK(ti >= 0, "热榜含话题条目");
        if (ti >= 0) {
            int k = goto_row(&app, &pc, ti);
            pc.capture = 1;
            tap_u(&app, &pc, "reader_tt_topic", 300, row_center_y(&app, k));
            CHECK(app.screen == SCREEN_READER && app.reader_index == ti, "话题聚合打开");
            CHECK(app.rdoc.nparas >= 1, "话题帖子正文");
            tap_u(&app, &pc, "list_after_topic", 80, 30);
            CHECK(app.screen == SCREEN_LIST, "话题返回目录");
        }
    }
    if (app.screen == SCREEN_LIST) tap_u(&app, &pc, "home_after_topic", 80, 30);
    CHECK(app.screen == SCREEN_HOME, "最终回到书架");

    /* 9b. 板块频道重新进入也重新请求（不复用上次列表） */
    {
        int ch0 = fake.n_qqch;
        char prev_ch_url[512];
        pc.capture = 0;
        tap_u(&app, &pc, "channels_qq_refresh", 300, 302);
        tap_u(&app, &pc, "chan_qq_top_first", 157, 190);
        CHECK(app.screen == SCREEN_LIST && app.list_title &&
                  strcmp(app.list_title, "腾讯新闻 · 要闻") == 0,
              "进入腾讯要闻板块");
        CHECK(fake.n_qqch == ch0 + 1, "首次进入板块频道发起请求");
        snprintf(prev_ch_url, sizeof(prev_ch_url), "%s", fake.last_qqch_url);
        tap_u(&app, &pc, "home_after_chan1", 80, 30);
        pc.capture = 1;
        tap_u(&app, &pc, "channels_qq_refresh2", 300, 302);
        tap_u(&app, &pc, "chan_qq_top_again", 157, 190);
        CHECK(app.screen == SCREEN_LIST && app.list_title &&
                  strcmp(app.list_title, "腾讯新闻 · 要闻") == 0,
              "重新进入腾讯要闻板块");
        CHECK(fake.n_qqch == ch0 + 2, "重新点进板块频道重新发起请求");
        CHECK(strstr(fake.last_qqch_url, "_t=") != NULL &&
                  strcmp(fake.last_qqch_url, prev_ch_url) != 0 && fake.no_cache_seen,
              "板块请求带唯一 _t 防缓存参数与 no-cache 头");
        CHECK(app.list_updated[0] != '\0', "板块目录也记录请求时间");
        CHECK(app.list_page == 0, "重新进入频道从第 1 页开始");
        tap_u(&app, &pc, "home_after_chan2", 80, 30);
        CHECK(app.screen == SCREEN_HOME, "板块刷新测试后回到书架");
    }

    /* 10. 错误弹层 */
    fake.fail_all = 1;
    pc.capture = 1;
    tap_u(&app, &pc, "modal_error", 300, 198);
    CHECK(app.screen == SCREEN_HOME && app.modal == 2, "断网显示错误弹层");
    tap_u(&app, &pc, "home_after_error", 300, 450);
    CHECK(app.modal == 0 && app.screen == SCREEN_HOME, "点按关闭错误弹层");
    fake.fail_all = 0;
    CHECK(pc.full_frames == 0 && pc.last_full == 0,
          "启动及全部应用内跳转/翻页/设置面板/弹层均不触发整屏带闪刷新");

    /* 11. 字号设置持久化：新实例读取同一 home 下的 settings.txt（越界/非档位值取最近预设档） */
    {
        char p[1024];
        DisplayHooks noop;
        memset(&noop, 0, sizeof(noop));
        App app2;
        snprintf(p, sizeof(p), "%s/settings.txt", home);
        write_file(p, "reader_font=130\n", strlen("reader_font=130\n"));
        app_init(&app2, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, noop);
        CHECK(app2.font_pct == 130, "启动时读取已保存字号 130%");
        app_start(&app2);
        CHECK(app2.screen == SCREEN_HOME && app2.font_pct == 130, "新实例启动正常并保留字号");
        app_free(&app2);
        write_file(p, "reader_font=999\n", strlen("reader_font=999\n"));
        app_init(&app2, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, noop);
        CHECK(app2.font_pct == 150, "settings.txt 越界上限钳制到 150%");
        app_free(&app2);
        write_file(p, "reader_font=10\n", strlen("reader_font=10\n"));
        app_init(&app2, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, noop);
        CHECK(app2.font_pct == 60, "settings.txt 越界下限钳制到 60%");
        app_free(&app2);
        write_file(p, "reader_font=85\n", strlen("reader_font=85\n"));
        app_init(&app2, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, noop);
        CHECK(app2.font_pct == 80, "settings.txt 非档位值 85% 取最近档 80%");
        app_free(&app2);
        write_file(p, "reader_font=110\n", strlen("reader_font=110\n"));
        app_init(&app2, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, noop);
        CHECK(app2.font_pct == 110, "settings.txt 110% 保持");
        CHECK(app2.font_weight == FONT_WEIGHT_DEFAULT, "未设置粗细时默认常规");
        app_free(&app2);
        /* 字体粗细持久化：合法值读取，越界钳制 */
        write_file(p, "reader_font=110\nreader_weight=3\n",
                   strlen("reader_font=110\nreader_weight=3\n"));
        app_init(&app2, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, noop);
        CHECK(app2.font_weight == 3, "启动读取 settings.txt 中的字体粗细（粗）");
        app_free(&app2);
        write_file(p, "reader_weight=99\n", strlen("reader_weight=99\n"));
        app_init(&app2, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, noop);
        CHECK(app2.font_weight == 4, "粗细越界上限钳制到 4 特粗");
        app_free(&app2);
        write_file(p, "reader_weight=-5\n", strlen("reader_weight=-5\n"));
        app_init(&app2, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, noop);
        CHECK(app2.font_weight == 0, "粗细越界下限钳制到 0 细");
        app_free(&app2);
    }

    /* 11a. 自定义字体持久化：新实例读取 settings.txt 的 reader_font_path；文件丢失则回退内置字体 */
    {
        char p[1024], fp[1200], content[1600];
        DisplayHooks noop;
        memset(&noop, 0, sizeof(noop));
        App app2;
        snprintf(fp, sizeof(fp), "%s/userfonts/SampleSong-Regular.otf", home);
        snprintf(p, sizeof(p), "%s/settings.txt", home);
        snprintf(content, sizeof(content), "reader_font=90\nreader_font_path=%s\n", fp);
        write_file(p, content, strlen(content));
        app_init(&app2, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, noop);
        CHECK(app2.font_pct == 90 && app2.font_name && strcmp(app2.font_name, "SampleSong") == 0,
              "启动读取 settings.txt 中的自定义字体与字号");
        CHECK(app2.font_path && strcmp(app2.font_path, fp) == 0 && app2.font_owned != NULL,
              "自定义字体加载成功并由 App 持有");
        CHECK(font_regular_path(app2.font) && strcmp(font_regular_path(app2.font), fp) == 0,
              "当前生效字体即设置里保存的字体文件");
        app_free(&app2);
        write_file(p, "reader_font=90\nreader_font_path=/nonexistent/missing-font.otf\n",
                   strlen("reader_font=90\nreader_font_path=/nonexistent/missing-font.otf\n"));
        app_init(&app2, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, noop);
        CHECK(app2.font_pct == 90 && app2.font_name && strcmp(app2.font_name, "思源黑体") == 0 &&
                  app2.font_owned == NULL,
              "保存的字体文件不存在时回退内置思源黑体");
        app_free(&app2);
    }

    /* 11b. 待机唤醒：阅读中（且打开菜单）醒来 → 回到书架、清空缓存并整屏刷新 */
    {
        pc.capture = 0;
        tap_u(&app, &pc, "resume_open_hot", 300, 198);
        CHECK(app.screen == SCREEN_LIST && app.items.n == 50, "唤醒前进入热榜");
        tap_u(&app, &pc, "resume_open_article", 300, row_center_y(&app, 0));
        CHECK(app.screen == SCREEN_READER && app.reader_index == 0, "唤醒前进入阅读页");
        open_reader_menu(&app, &pc);
        CHECK(app.reader_panel == 1, "唤醒前打开阅读菜单");
        int rank_before_resume = fake.n_qqrank;
        int full_before = pc.full_frames;
        int frames_before = pc.frames;
        pc.capture = 1;
        pc.label = "home_after_resume";
        app_on_resume(&app);
        CHECK(app.screen == SCREEN_HOME, "待机唤醒后回到书架");
        CHECK(app.reader_panel == 0 && app.reader_index == -1 && app.items.n == 0 && app.feed == NULL,
              "唤醒清空阅读页与列表缓存");
        CHECK(app.modal == 0 && app.toast == NULL, "唤醒关闭弹层与提示");
        CHECK(app.offline.n == 1, "唤醒后离线文章仍在书架");
        CHECK(pc.last_full == 1 && pc.full_frames > full_before, "唤醒后触发整屏带闪刷新（full=1）");
        CHECK(pc.frames == frames_before + 1, "唤醒重绘一帧书架");
        CHECK(fake.n_qqrank == rank_before_resume, "唤醒本身不发起网络请求");
        /* 唤醒回书架后重新点进热榜：重新请求最新资源 */
        pc.capture = 0;
        tap_u(&app, &pc, "resume_reenter_hot", 300, 198);
        CHECK(app.screen == SCREEN_LIST && fake.n_qqrank == rank_before_resume + 1,
              "唤醒回书架后重新点进热榜会重新请求");
        pc.capture = 1;
        tap_u(&app, &pc, "home_before_quit", 80, 30);
        CHECK(app.screen == SCREEN_HOME, "回到书架准备退出");
    }

    CHECK(pc.partial_frames >= 12, "全流程 12 处以上加载遮罩均为局部刷新（不整屏重绘）");
    CHECK(pc.partial_dirty_outside == 0, "全流程所有局部刷新帧的区域外像素均与上一帧完全一致");

    /* 12. 返回键退出 */
    pc.label = "quit";
    app_key(&app, APP_KEY_BACK);
    CHECK(app.quit == 1, "书架按返回键退出");

    app_free(&app);
    font_free(font);
    free(pc.prev_px);
    printf("frames: %d, checks: %d passed, %d failed\n", pc.frames, g_pass, g_fail);
    return g_fail ? 1 : 0;
}
