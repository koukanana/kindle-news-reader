/* 原生 Kindle 应用状态机与界面渲染：书架 / 板块 / 目录 / 阅读页 */
#ifndef NR_APP_H
#define NR_APP_H

#include "canvas.h"
#include "font.h"
#include "net.h"
#include "sources.h"
#include "store.h"
#include "text.h"
#include "ui.h"

enum {
    SCREEN_HOME = 0,
    SCREEN_CHANNELS,
    SCREEN_LIST,
    SCREEN_READER
};

enum {
    ACT_NONE = 0,
    ACT_OPEN_FEED,        /* arg: provider*100 + feed index (sources_*_feeds 下标) */
    ACT_OPEN_CHANNELS,    /* arg: provider 0/1 */
    ACT_CHANNELS_TAB,     /* arg: provider */
    ACT_CHANNELS_PREV,
    ACT_CHANNELS_NEXT,
    ACT_LIST_ROW,         /* arg: item index */
    ACT_LIST_PREV,
    ACT_LIST_NEXT,
    ACT_LIST_LOADMORE,
    ACT_BACK,
    ACT_REFRESH,
    ACT_READER_TAP,
    ACT_READER_PREV,
    ACT_READER_NEXT,
    ACT_SAVE,
    ACT_READER_MENU,      /* 右上角 ⋯：开关阅读页操作菜单 */
    ACT_READER_PANEL_CLOSE, /* 关闭菜单 / 字号选择面板 */
    ACT_FONT_OPEN,        /* 菜单「字体大小」→ 字号选择模式 */
    ACT_FONT_PICK,        /* arg: 选中的字号百分比 */
    ACT_MODAL_CLOSE,
    ACT_OPEN_OFFLINE,     /* arg: index in offline list */
    ACT_OFFLINE_ALL,
    ACT_QUIT
};

enum {
    APP_KEY_BACK = 0,
    APP_KEY_LEFT,
    APP_KEY_RIGHT,
    APP_KEY_OK
};

typedef struct {
    int x, y, w, h; /* 像素坐标 */
    int action;
    int arg;
} Hit;

typedef struct {
    int type; /* 0 文本，1 分隔线，2 占位（可带底色） */
    char *text;
    int x, y;      /* 设计单位：文本为基线 y，分隔线为 y；x 为左边界 */
    int w;         /* 设计单位：分隔线宽度 / 占位宽度 */
    int px;        /* 文本实际像素字号 */
    int bold, gray, line_h; /* line_h 为设计单位 */
    int bg;
} RLine;

typedef struct {
    RLine *lines;
    int n, cap;
} RPage;

typedef struct {
    void (*present)(void *ctx, Canvas *c, int full);
    void *ctx;
} DisplayHooks;

typedef struct App {
    Canvas canvas;
    Ui ui;
    Font *font;
    FetchFn fetch;
    void *fetch_ctx;
    DisplayHooks display;
    char *home;

    int screen;
    int modal; /* 0 无，1 加载中，2 消息 */
    char *modal_text;
    char *toast;
    int quit;
    int need_full;

    Hit *hits;
    int nhits, hits_cap;

    long long now_override;

    OfflineList offline;
    int offline_loaded;

    int channels_tab;
    int channels_page;
    int channels_per; /* 每页频道数，渲染时计算 */

    const Feed *feed;
    int list_offline;
    int list_from; /* 0 首页，1 板块 */
    char *list_title;
    ItemList items;
    Cursor cursor;
    int has_more;
    int list_page;
    int list_rows;  /* 每页行数，渲染时计算 */
    int list_pages; /* 总页数，渲染时计算 */

    int reader_index;
    Doc rdoc;
    int reader_page;
    RPage *rpages;
    int nrpages, rpages_cap;
    int reader_saved;
    int font_pct;   /* 阅读字号百分比（预设 60–150，默认 100），存 settings.txt */
    int reader_panel;     /* 阅读页浮层：0 无，1 操作菜单，2 字号选择 */
    int panel_hit_start;  /* 浮层命中区在 hits 中的起始下标 */
} App;

void app_init(App *a, int w, int h, Font *font, const char *home, FetchFn fetch, void *fetch_ctx,
              DisplayHooks display);
void app_free(App *a);
void app_start(App *a);
void app_render(App *a);
void app_tap(App *a, int x, int y);
void app_swipe(App *a, int x0, int y0, int x1, int y1);
void app_key(App *a, int key);
void app_set_now(App *a, long long epoch);
void app_reload_offline(App *a);

#endif
