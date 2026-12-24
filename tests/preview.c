/* 宿主预览与冒烟测试：用夹具假网络驱动原生应用，逐帧写出 PNG 并断言状态机 */
#define _DARWIN_C_SOURCE 1
#define _POSIX_C_SOURCE 200809L

#include "app.h"
#include "util.h"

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
} FakeCtx;

typedef struct {
    const char *outdir;
    int seq;
    int frames;
    int capture;
    const char *label;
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

static int fake_fetch(void *vctx, const HttpRequest *req, FetchResp *resp) {
    FakeCtx *ctx = (FakeCtx *)vctx;
    memset(resp, 0, sizeof(*resp));
    ctx->requests++;
    if (ctx->fail_all) {
        resp->error = xstrdup("模拟断网");
        return -1;
    }
    const char *name = NULL;
    if (strstr(req->url, "r.inews.qq.com/gw/event/hot_ranking_list")) {
        name = "qq_rank.json";
    } else if (strstr(req->url, "i.news.qq.com/web_feed/getHotModuleList") ||
               strstr(req->url, "i.news.qq.com/web_feed/getPCList")) {
        int page = 1;
        const char *fp = strstr(req->body, "\"flush_num\":");
        if (fp) page = atoi(fp + 12);
        name = page > 1 ? "qq_channel_tech_p2.json" : "qq_channel_tech.json";
    } else if (strstr(req->url, "www.toutiao.com/hot-event/hot-board")) {
        name = "tt_hot.json";
    } else if (strstr(req->url, "i.snssdk.com/api/news/feed/v88")) {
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
    resp->status = 200;
    resp->body = data;
    resp->len = len;
    return 0;
}

static void present_hook(void *vctx, Canvas *c, int full) {
    PreviewCtx *pc = (PreviewCtx *)vctx;
    if (!pc->capture) return;
    pc->frames++;
    char path[1024];
    snprintf(path, sizeof(path), "%s/%02d_%s.png", pc->outdir, ++pc->seq,
             pc->label ? pc->label : "screen");
    canvas_write_png(c, path);
    printf("  [frame %02d] %s (full=%d)\n", pc->seq, path, full);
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

/* 字号选择面板：每行高度与行心坐标（与 app.c draw_font_picker 一致） */
static int picker_row_h(const App *a) {
    int hu = app_hu_of(a);
    int y = 68, h = hu - y - 22;
    if (h < 240) h = 240;
    int ry0 = y + 66;
    int avail = y + h - 10 - ry0;
    int row_h = avail / 10;
    if (row_h > 76) row_h = 76;
    return row_h;
}

static float picker_row_cy(const App *a, int idx) {
    int hu = app_hu_of(a);
    int y = 68, h = hu - y - 22;
    if (h < 240) h = 240;
    int ry0 = y + 66;
    int avail = y + h - 10 - ry0;
    int row_h = picker_row_h(a);
    int start = ry0 + (avail - row_h * 10) / 2;
    return (float)(start + idx * row_h) + (float)row_h / 2.0f;
}

static int preset_index(int pct) { return (pct - 60) / 10; }

/* 阅读页菜单：行心 y（设计单位） */
static float menu_row_cy(int i) { return (float)(66 + 6 + i * 58 + 29); }
#define MENU_FONT_ROW_X 470.0f
#define DOTS_X 540.0f
#define DOTS_Y 31.0f

/* 取当前正文（非粗体）字号；找不到返回 0 */
static int body_px(const App *a) {
    for (int pg = 0; pg < a->nrpages; pg++)
        for (int i = 0; i < a->rpages[pg].n; i++) {
            RLine *ln = &a->rpages[pg].lines[i];
            if (ln->type == 0 && ln->bold == 0 && ln->text && *ln->text) return ln->px;
        }
    return 0;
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

static int open_font_picker(App *a, PreviewCtx *pc) {
    tap_u(a, pc, "reader_menu", DOTS_X, DOTS_Y);
    tap_u(a, pc, "reader_font_picker", MENU_FONT_ROW_X, menu_row_cy(3));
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

    FakeCtx fake;
    memset(&fake, 0, sizeof(fake));
    fake.fixtures = fixtures;
    PreviewCtx pc;
    memset(&pc, 0, sizeof(pc));
    pc.outdir = outdir;
    pc.label = "home";
    pc.capture = 1;

    DisplayHooks hooks;
    hooks.present = present_hook;
    hooks.ctx = &pc;

    App app;
    app_init(&app, CANVAS_W, CANVAS_H, font, home, fake_fetch, &fake, hooks);
    app_start(&app);
    CHECK(app.screen == SCREEN_HOME, "启动进入书架");
    CHECK(app.offline.n == 0, "初始无离线文章");
    CHECK(pc.frames == 1, "启动渲染一帧");

    /* 1. 腾讯新闻热榜 -> 目录（每页 10 条）-> 第 10 条 -> 返回 -> 第一篇 */
    tap_u(&app, &pc, "list_qq_hot", 300, 198);
    CHECK(app.screen == SCREEN_LIST, "热榜进入目录");
    CHECK(app.items.n == 50, "热榜 50 条");
    CHECK(app.has_more == 0, "热榜无更多");
    CHECK(app.list_title && strcmp(app.list_title, "腾讯新闻 · 热榜") == 0, "目录标题");
    CHECK(app.list_rows == 10, "目录每页 10 条");
    CHECK(app.list_pages == 5, "热榜 50 条分 5 页");
    CHECK(list_row_h(&app) == 76, "预览屏目录行高 76 单位");
    /* 一页内第 10 条可点开（证明 10 条都在本页可点区） */
    tap_u(&app, &pc, "reader_qq_10", 300, row_center_y(&app, 9));
    CHECK(app.screen == SCREEN_READER && app.reader_index == 9, "点击第 10 条打开第 10 篇");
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

    /* 2. 字号选择模式：⋯ → 字体大小 → 选档位（80% / 60% / 150% / 100%） */
    {
        int nr100 = app.nrpages;
        int px100 = body_px(&app);
        CHECK(app.font_pct == 100, "默认阅读字号 100%");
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
        /* 打开字号选择面板并取消 */
        pc.capture = 0;
        tap_u(&app, &pc, "menu_to_picker", DOTS_X, DOTS_Y);
        tap_u(&app, &pc, "picker_cancel", MENU_FONT_ROW_X, menu_row_cy(3));
        CHECK(app.reader_panel == 2, "菜单字体大小进入选择字号模式");
        pc.capture = 1;
        tap_u(&app, &pc, "picker_cancel", 80, 96);
        CHECK(app.reader_panel == 0 && app.font_pct == 100 && app.screen == SCREEN_READER,
              "字号面板返回不改变字号");

        /* 选 80%（较默认更小） */
        pc.capture = 1;
        tap_u(&app, &pc, "reader_menu_open", DOTS_X, DOTS_Y);
        tap_u(&app, &pc, "reader_font_picker", MENU_FONT_ROW_X, menu_row_cy(3));
        CHECK(app.reader_panel == 2, "再次进入字号选择");
        tap_u(&app, &pc, "reader_font_80", 300, picker_row_cy(&app, preset_index(80)));
        CHECK(app.reader_panel == 0 && app.screen == SCREEN_READER, "选字号后回到阅读页");
        CHECK(app.font_pct == 80, "选择 80% 字号");
        int px80 = body_px(&app);
        CHECK(px80 > 0 && px80 < px100, "80% 正文字号小于 100%");
        CHECK(app.nrpages <= nr100, "字号缩小页数不增加");
        CHECK(app.reader_page >= 0 && app.reader_page < app.nrpages, "选字号后页码有效");
        CHECK(settings_has(home, "reader_font=80"), "字号 80% 写入 settings.txt");

        /* 菜单里显示当前字号，并选 60%（更小档位） */
        tap_u(&app, &pc, "reader_menu_80", DOTS_X, DOTS_Y);
        tap_u(&app, &pc, "reader_font_picker_80", MENU_FONT_ROW_X, menu_row_cy(3));
        CHECK(app.reader_panel == 2 && app.font_pct == 80, "字号面板标记当前 80%");
        tap_u(&app, &pc, "reader_font_60", 300, picker_row_cy(&app, preset_index(60)));
        CHECK(app.font_pct == 60, "允许设定更小字号 60%");
        int px60 = body_px(&app);
        CHECK(px60 > 0 && px60 < px80, "60% 正文比 80% 更小");
        CHECK(app.nrpages <= nr100 && app.reader_page >= 0 && app.reader_page < app.nrpages,
              "60% 分页有效");
        CHECK(settings_has(home, "reader_font=60"), "字号 60% 写入 settings.txt");

        /* 选 150% 上限 */
        pc.capture = 0;
        open_reader_menu(&app, &pc);
        tap_u(&app, &pc, "to_picker", MENU_FONT_ROW_X, menu_row_cy(3));
        pc.capture = 1;
        tap_u(&app, &pc, "reader_font_150", 300, picker_row_cy(&app, preset_index(150)));
        CHECK(app.font_pct == 150, "选择上限 150%");
        int px150 = body_px(&app);
        CHECK(px150 > px100, "150% 正文比 100% 更大");
        CHECK(app.nrpages >= nr100 && app.reader_page >= 0 && app.reader_page < app.nrpages,
              "150% 分页有效");
        CHECK(text_fits_footer(&app), "150% 正文不压页脚");

        /* 选回 100% */
        pc.capture = 0;
        open_reader_menu(&app, &pc);
        tap_u(&app, &pc, "to_picker", MENU_FONT_ROW_X, menu_row_cy(3));
        pc.capture = 1;
        tap_u(&app, &pc, "reader_font_100", 300, picker_row_cy(&app, preset_index(100)));
        CHECK(app.font_pct == 100 && app.nrpages == nr100, "选回 100% 页数还原");
        CHECK(app.reader_page >= 0 && app.reader_page < app.nrpages, "恢复 100% 页码有效");
        CHECK(settings_has(home, "reader_font=100"), "字号 100% 写入 settings.txt");
    }

    /* 3. 菜单翻页（上一篇/下一篇）与正文点按、滑动翻页 */
    if (app.nrpages > 1) {
        pc.capture = 0;
        open_reader_menu(&app, &pc);
        tap_u(&app, &pc, "menu_next_page", MENU_FONT_ROW_X, menu_row_cy(1));
        CHECK(app.screen == SCREEN_READER && app.reader_index == 0 && app.reader_page == 1,
              "非末页菜单下一篇翻到下一页");
        open_reader_menu(&app, &pc);
        tap_u(&app, &pc, "menu_prev_page", MENU_FONT_ROW_X, menu_row_cy(0));
        CHECK(app.reader_index == 0 && app.reader_page == 0, "菜单上一篇回翻到第 1 页");

        pc.capture = 1;
        tap_u(&app, &pc, "reader_qq_2", 300, 420);
        CHECK(app.reader_index == 0 && app.reader_page == 1, "点按正文翻到第 2 页");
        pc.label = "reader_prev_swipe";
        app_swipe(&app, 160, 500, 640, 500);
        CHECK(app.reader_page == 0, "右滑回上一页");
        pc.label = "reader_next_swipe";
        app_swipe(&app, 640, 500, 160, 500);
        CHECK(app.reader_page == 1, "左滑翻下一页");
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

    /* 10. 错误弹层 */
    fake.fail_all = 1;
    pc.capture = 1;
    tap_u(&app, &pc, "modal_error", 300, 198);
    CHECK(app.screen == SCREEN_HOME && app.modal == 2, "断网显示错误弹层");
    tap_u(&app, &pc, "home_after_error", 300, 450);
    CHECK(app.modal == 0 && app.screen == SCREEN_HOME, "点按关闭错误弹层");
    fake.fail_all = 0;

    /* 11. 字号设置持久化：新实例读取同一 home 下的 settings.txt（越界/非档位值取最近预设档） */
    {
        char p[1024];
        DisplayHooks noop;
        noop.present = NULL;
        noop.ctx = NULL;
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
        app_free(&app2);
    }

    /* 12. 返回键退出 */
    pc.label = "quit";
    app_key(&app, APP_KEY_BACK);
    CHECK(app.quit == 1, "书架按返回键退出");

    app_free(&app);
    font_free(font);
    printf("frames: %d, checks: %d passed, %d failed\n", pc.frames, g_pass, g_fail);
    return g_fail ? 1 : 0;
}
