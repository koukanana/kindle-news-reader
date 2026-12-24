#include "sources.h"
#include "json.h"
#include "text.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define QQ_CHANNEL_URL "https://i.news.qq.com/web_feed/getHotModuleList"
#define QQ_PC_URL "https://i.news.qq.com/web_feed/getPCList"
#define QQ_RANK_URL "https://r.inews.qq.com/gw/event/hot_ranking_list?page_size=50"
#define TT_HOT_URL "https://www.toutiao.com/hot-event/hot-board/?origin=toutiao_pc"
#define TT_FEED_URL "https://i.snssdk.com/api/news/feed/v88/"

static const char *const HEADERS_MOBILE[] = {
    "User-Agent: Mozilla/5.0 (iPhone; CPU iPhone OS 16_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/16.0 Mobile/15E148 Safari/604.1",
    "Accept: application/json,text/html,*/*",
    NULL,
};
static const char *const HEADERS_DESKTOP[] = {
    "User-Agent: Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36",
    "Accept: application/json,text/html,*/*",
    "Referer: https://www.toutiao.com/",
    NULL,
};
static const char *const HEADERS_QQ_JSON[] = {
    "User-Agent: Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36",
    "Accept: application/json,text/plain,*/*",
    "Referer: https://news.qq.com/",
    "Content-Type: application/json",
    "Cache-Control: no-cache",
    "Pragma: no-cache",
    NULL,
};
static const char *const HEADERS_NO_CACHE[] = {
    "Cache-Control: no-cache",
    "Pragma: no-cache",
    NULL,
};

/* 列表接口每次请求都带唯一的 _t=<秒><序号> 参数，绕开任何中间缓存/CDN 缓存，确保拿到最新内容 */
static unsigned long cache_buster(void) {
    static unsigned long seq = 0;
    seq++;
    return (unsigned long)time(NULL) * 1000UL + (seq % 1000UL);
}

/* 给请求补上 no-cache 头（已带则不动）；列表与正文请求都使用，避免中间缓存返回旧内容 */
static void append_no_cache(HttpRequest *req) {
    for (int i = 0; i < req->nheaders; i++)
        if (strncmp(req->headers[i], "Cache-Control:", 14) == 0) return;
    for (int i = 0; HEADERS_NO_CACHE[i] && req->nheaders < 8; i++)
        req->headers[req->nheaders++] = HEADERS_NO_CACHE[i];
}

/* 腾讯新闻板块：26 个。前 20 个走 getHotModuleList，历史/育儿/理财/电视剧/北京/上海 走 getPCList。
 * 注：腾讯接口对不存在的 channel_id 会静默回退成要闻，增删前先用 tools/live_check 验证内容不重复。 */
static const Feed QQ_FEEDS[] = {
    {"qq_board", "腾讯新闻", "热榜", "腾讯新闻 · 热榜", FEED_QQ_HOT, NULL},
    {"qq_top", "腾讯新闻", "要闻", "腾讯新闻 · 要闻", FEED_QQ_CHANNEL, "news_news_top"},
    {"qq_world", "腾讯新闻", "国际", "腾讯新闻 · 国际", FEED_QQ_CHANNEL, "news_news_world"},
    {"qq_mil", "腾讯新闻", "军事", "腾讯新闻 · 军事", FEED_QQ_CHANNEL, "news_news_mil"},
    {"qq_finance", "腾讯新闻", "财经", "腾讯新闻 · 财经", FEED_QQ_CHANNEL, "news_news_finance"},
    {"qq_tech", "腾讯新闻", "科技", "腾讯新闻 · 科技", FEED_QQ_CHANNEL, "news_news_tech"},
    {"qq_fx", "腾讯新闻", "AI", "腾讯新闻 · AI", FEED_QQ_CHANNEL, "news_news_fx"},
    {"qq_istock", "腾讯新闻", "股票", "腾讯新闻 · 股票", FEED_QQ_CHANNEL, "news_news_istock"},
    {"qq_lic", "腾讯新闻", "理财", "腾讯新闻 · 理财", FEED_QQ_PC, "news_news_lic"},
    {"qq_auto", "腾讯新闻", "汽车", "腾讯新闻 · 汽车", FEED_QQ_CHANNEL, "news_news_auto"},
    {"qq_house", "腾讯新闻", "房产", "腾讯新闻 · 房产", FEED_QQ_CHANNEL, "news_news_house"},
    {"qq_edu", "腾讯新闻", "教育", "腾讯新闻 · 教育", FEED_QQ_CHANNEL, "news_news_edu"},
    {"qq_health", "腾讯新闻", "健康", "腾讯新闻 · 健康", FEED_QQ_CHANNEL, "news_news_antip"},
    {"qq_sports", "腾讯新闻", "体育", "腾讯新闻 · 体育", FEED_QQ_CHANNEL, "news_news_sports"},
    {"qq_nba", "腾讯新闻", "NBA", "腾讯新闻 · NBA", FEED_QQ_CHANNEL, "news_news_nba"},
    {"qq_football", "腾讯新闻", "足球", "腾讯新闻 · 足球", FEED_QQ_CHANNEL, "news_news_football"},
    {"qq_esport", "腾讯新闻", "电竞", "腾讯新闻 · 电竞", FEED_QQ_CHANNEL, "news_news_esport"},
    {"qq_ent", "腾讯新闻", "娱乐", "腾讯新闻 · 娱乐", FEED_QQ_CHANNEL, "news_news_ent"},
    {"qq_movie", "腾讯新闻", "电影", "腾讯新闻 · 电影", FEED_QQ_CHANNEL, "news_news_movie"},
    {"qq_tv", "腾讯新闻", "电视剧", "腾讯新闻 · 电视剧", FEED_QQ_PC, "news_news_tv"},
    {"qq_game", "腾讯新闻", "游戏", "腾讯新闻 · 游戏", FEED_QQ_CHANNEL, "news_news_game"},
    {"qq_digi", "腾讯新闻", "数码", "腾讯新闻 · 数码", FEED_QQ_CHANNEL, "news_news_digi"},
    {"qq_kepu", "腾讯新闻", "科学", "腾讯新闻 · 科学", FEED_QQ_CHANNEL, "news_news_kepu"},
    {"qq_history", "腾讯新闻", "历史", "腾讯新闻 · 历史", FEED_QQ_PC, "news_news_history"},
    {"qq_baby", "腾讯新闻", "育儿", "腾讯新闻 · 育儿", FEED_QQ_PC, "news_news_baby"},
    {"qq_bj", "腾讯新闻", "北京", "腾讯新闻 · 北京", FEED_QQ_PC, "news_news_bj"},
    {"qq_sh", "腾讯新闻", "上海", "腾讯新闻 · 上海", FEED_QQ_PC, "news_news_sh"},
};
#define QQ_FEED_COUNT ((int)(sizeof(QQ_FEEDS) / sizeof(QQ_FEEDS[0])))

/* 今日头条板块：25 个，均为实测有独立内容的 category（未知值会回退成通用推荐流）。 */
static const Feed TT_FEEDS[] = {
    {"tt_board", "今日头条", "热榜", "今日头条 · 热榜", FEED_TT_HOT, NULL},
    {"tt_hot", "今日头条", "热点", "今日头条 · 热点", FEED_TT_CHANNEL, "news_hot"},
    {"tt_finance", "今日头条", "财经", "今日头条 · 财经", FEED_TT_CHANNEL, "news_finance"},
    {"tt_tech", "今日头条", "科技", "今日头条 · 科技", FEED_TT_CHANNEL, "news_tech"},
    {"tt_sports", "今日头条", "体育", "今日头条 · 体育", FEED_TT_CHANNEL, "news_sports"},
    {"tt_ent", "今日头条", "娱乐", "今日头条 · 娱乐", FEED_TT_CHANNEL, "news_entertainment"},
    {"tt_mil", "今日头条", "军事", "今日头条 · 军事", FEED_TT_CHANNEL, "news_military"},
    {"tt_world", "今日头条", "国际", "今日头条 · 国际", FEED_TT_CHANNEL, "news_world"},
    {"tt_health", "今日头条", "健康", "今日头条 · 健康", FEED_TT_CHANNEL, "news_health"},
    {"tt_edu", "今日头条", "教育", "今日头条 · 教育", FEED_TT_CHANNEL, "news_edu"},
    {"tt_history", "今日头条", "历史", "今日头条 · 历史", FEED_TT_CHANNEL, "news_history"},
    {"tt_food", "今日头条", "美食", "今日头条 · 美食", FEED_TT_CHANNEL, "news_food"},
    {"tt_travel", "今日头条", "旅游", "今日头条 · 旅游", FEED_TT_CHANNEL, "news_travel"},
    {"tt_baby", "今日头条", "育儿", "今日头条 · 育儿", FEED_TT_CHANNEL, "news_baby"},
    {"tt_game", "今日头条", "游戏", "今日头条 · 游戏", FEED_TT_CHANNEL, "news_game"},
    {"tt_essay", "今日头条", "美文", "今日头条 · 美文", FEED_TT_CHANNEL, "news_essay"},
    {"tt_house", "今日头条", "房产", "今日头条 · 房产", FEED_TT_CHANNEL, "news_house"},
    {"tt_agri", "今日头条", "三农", "今日头条 · 三农", FEED_TT_CHANNEL, "news_agriculture"},
    {"tt_regimen", "今日头条", "养生", "今日头条 · 养生", FEED_TT_CHANNEL, "news_regimen"},
    {"tt_media", "今日头条", "媒体", "今日头条 · 媒体", FEED_TT_CHANNEL, "news_media"},
    {"tt_stock", "今日头条", "股票", "今日头条 · 股票", FEED_TT_CHANNEL, "news_finance_stock"},
    {"tt_fitness", "今日头条", "健身", "今日头条 · 健身", FEED_TT_CHANNEL, "news_fitness"},
    {"tt_astrology", "今日头条", "星座", "今日头条 · 星座", FEED_TT_CHANNEL, "news_astrology"},
    {"tt_law", "今日头条", "法律", "今日头条 · 法律", FEED_TT_CHANNEL, "news_law"},
    {"tt_fashion", "今日头条", "时尚", "今日头条 · 时尚", FEED_TT_CHANNEL, "news_fashion"},
    {"tt_home", "今日头条", "家居", "今日头条 · 家居", FEED_TT_CHANNEL, "news_home"},
};
#define TT_FEED_COUNT ((int)(sizeof(TT_FEEDS) / sizeof(TT_FEEDS[0])))

const Feed *sources_qq_feeds(int *n) {
    if (n) *n = QQ_FEED_COUNT;
    return QQ_FEEDS;
}

const Feed *sources_tt_feeds(int *n) {
    if (n) *n = TT_FEED_COUNT;
    return TT_FEEDS;
}

const Feed *sources_qq_sections(int *n) {
    if (n) *n = QQ_FEED_COUNT - 1;
    return QQ_FEEDS + 1;
}

const Feed *sources_tt_sections(int *n) {
    if (n) *n = TT_FEED_COUNT - 1;
    return TT_FEEDS + 1;
}

const Feed *sources_find(const char *key) {
    if (!key) return NULL;
    for (int i = 0; i < QQ_FEED_COUNT; i++)
        if (strcmp(QQ_FEEDS[i].key, key) == 0) return &QQ_FEEDS[i];
    for (int i = 0; i < TT_FEED_COUNT; i++)
        if (strcmp(TT_FEEDS[i].key, key) == 0) return &TT_FEEDS[i];
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Item 容器                                                             */
/* ------------------------------------------------------------------ */

void item_free(Item *it) {
    if (!it) return;
    free(it->kind);
    free(it->id);
    free(it->title);
    free(it->source);
    free(it->time_text);
    free(it->abstract);
    free(it->text);
    free(it->url);
    free(it->cluster);
    free(it->group_id);
    free(it->label);
    free(it->offline_base);
    memset(it, 0, sizeof(*it));
}

void itemlist_init(ItemList *list) {
    list->v = NULL;
    list->n = list->cap = 0;
}

void itemlist_push(ItemList *list, Item item) {
    if (list->n == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 16;
        list->v = xrealloc(list->v, (size_t)list->cap * sizeof(Item));
    }
    list->v[list->n++] = item;
}

void itemlist_free(ItemList *list) {
    for (int i = 0; i < list->n; i++) item_free(&list->v[i]);
    free(list->v);
    list->v = NULL;
    list->n = list->cap = 0;
}

int itemlist_has_id(const ItemList *list, const char *id) {
    if (!id) return 0;
    for (int i = 0; i < list->n; i++) {
        if (list->v[i].id && strcmp(list->v[i].id, id) == 0) return 1;
    }
    return 0;
}

static void set_err(char **err, const char *msg) {
    if (err && !*err) *err = xstrdup(msg);
}

/* ------------------------------------------------------------------ */
/* URL                                                                   */
/* ------------------------------------------------------------------ */

const char *sources_qq_article_url(const char *id, char *buf, size_t cap) {
    snprintf(buf, cap, "https://view.inews.qq.com/k/%s", id ? id : "");
    return buf;
}

const char *sources_toutiao_article_url(const char *gid, char *buf, size_t cap) {
    snprintf(buf, cap, "https://m.toutiao.com/article/%s/", gid ? gid : "");
    return buf;
}

const char *sources_toutiao_topic_url(const char *cluster, char *buf, size_t cap) {
    snprintf(buf, cap, "https://api.toutiaoapi.com/api/trending/topic/%s/?rank=51",
             cluster ? cluster : "");
    return buf;
}

const char *sources_toutiao_feed_url(const char *cluster, char *buf, size_t cap) {
    snprintf(buf, cap,
             "https://api.toutiaoapi.com/api/feed/topic_innerflow/v1/"
             "?query_id=%s&offset=0&count=20&aid=13&category=topic_innerflow"
             "&ttfrom=amos_land_normal&stream_api_version=88"
             "&client_extra_params=%%7B%%22is_webview%%22%%3A%%221%%22%%2C%%22format%%22%%3A%%22jpeg%%22%%7D",
             cluster ? cluster : "");
    return buf;
}

static const char *toutiao_channel_url(const char *category, const Cursor *cur, char *buf, size_t cap) {
    int n = snprintf(buf, cap, "%s?category=%s&count=20&aid=13", TT_FEED_URL, category ? category : "news_hot");
    if (cur && cur->valid && cur->max_behot_time > 0 && n > 0 && (size_t)n < cap) {
        snprintf(buf + n, cap - (size_t)n, "&max_behot_time=%lld", cur->max_behot_time);
    }
    return buf;
}

static void json_quote(Buf *b, const char *s) {
    buf_putc(b, '"');
    for (const char *p = s ? s : ""; *p; p++) {
        if (*p == '"' || *p == '\\') buf_putc(b, '\\');
        buf_putc(b, *p);
    }
    buf_putc(b, '"');
}

void sources_build_request(const Feed *feed, const Cursor *cur, HttpRequest *req) {
    memset(req, 0, sizeof(*req));
    if (!feed) return;
    if (feed->mode == FEED_QQ_CHANNEL || feed->mode == FEED_QQ_PC) {
        int page = (cur && cur->valid && cur->page > 0) ? cur->page : 1;
        int pc = feed->mode == FEED_QQ_PC;
        snprintf(req->method, sizeof(req->method), "POST");
        snprintf(req->url, sizeof(req->url), "%s?_t=%lu", pc ? QQ_PC_URL : QQ_CHANNEL_URL,
                 cache_buster());
        Buf b;
        buf_init(&b);
        /* getHotModuleList 每页都带 forward=2；getPCList 只有首页带 2，翻页要带 1 才会返回新内容 */
        buf_puts(&b, "{\"base_req\":{\"from\":\"pc\"},\"forward\":\"");
        buf_puts(&b, (pc && page > 1) ? "1" : "2");
        buf_puts(&b, "\",\"qimei36\":\"\",\"device_id\":\"\",\"flush_num\":");
        buf_printf(&b, "%d", page);
        buf_puts(&b, ",\"channel_id\":");
        json_quote(&b, feed->channel);
        if (pc) buf_puts(&b, ",\"item_count\":20,\"is_local_chlid\":\"0\"}");
        else buf_puts(&b, ",\"item_count\":20}");
        snprintf(req->body, sizeof(req->body), "%s", b.s ? b.s : "");
        buf_free(&b);
        for (int i = 0; HEADERS_QQ_JSON[i]; i++) req->headers[req->nheaders++] = HEADERS_QQ_JSON[i];
    } else if (feed->mode == FEED_QQ_HOT) {
        snprintf(req->method, sizeof(req->method), "GET");
        snprintf(req->url, sizeof(req->url), "%s&_t=%lu", QQ_RANK_URL, cache_buster());
        for (int i = 0; HEADERS_MOBILE[i]; i++) req->headers[req->nheaders++] = HEADERS_MOBILE[i];
    } else if (feed->mode == FEED_TT_CHANNEL) {
        snprintf(req->method, sizeof(req->method), "GET");
        toutiao_channel_url(feed->channel, cur, req->url, sizeof(req->url));
        size_t ul = strlen(req->url);
        if (ul + 32 < sizeof(req->url))
            snprintf(req->url + ul, sizeof(req->url) - ul, "&_t=%lu", cache_buster());
        for (int i = 0; HEADERS_MOBILE[i]; i++) req->headers[req->nheaders++] = HEADERS_MOBILE[i];
    } else if (feed->mode == FEED_TT_HOT) {
        snprintf(req->method, sizeof(req->method), "GET");
        snprintf(req->url, sizeof(req->url), "%s&_t=%lu", TT_HOT_URL, cache_buster());
        for (int i = 0; HEADERS_DESKTOP[i]; i++) req->headers[req->nheaders++] = HEADERS_DESKTOP[i];
    }
    /* 所有列表请求都声明 no-cache（QQ 板块头里已带，其余在此补上） */
    append_no_cache(req);
}

void sources_build_qq_article_request(const Item *item, HttpRequest *req) {
    memset(req, 0, sizeof(*req));
    snprintf(req->method, sizeof(req->method), "GET");
    sources_qq_article_url(item->id, req->url, sizeof(req->url));
    for (int i = 0; HEADERS_MOBILE[i]; i++) req->headers[req->nheaders++] = HEADERS_MOBILE[i];
    append_no_cache(req);
}

void sources_build_tt_article_request(const Item *item, HttpRequest *req) {
    memset(req, 0, sizeof(*req));
    snprintf(req->method, sizeof(req->method), "GET");
    const char *gid = (item->group_id && *item->group_id) ? item->group_id : item->id;
    sources_toutiao_article_url(gid, req->url, sizeof(req->url));
    for (int i = 0; HEADERS_MOBILE[i]; i++) req->headers[req->nheaders++] = HEADERS_MOBILE[i];
    append_no_cache(req);
}

void sources_build_topic_requests(const Item *item, HttpRequest *header_req, HttpRequest *feed_req) {
    memset(header_req, 0, sizeof(*header_req));
    snprintf(header_req->method, sizeof(header_req->method), "GET");
    sources_toutiao_topic_url(item->cluster ? item->cluster : item->id, header_req->url,
                              sizeof(header_req->url));
    for (int i = 0; HEADERS_DESKTOP[i]; i++)
        header_req->headers[header_req->nheaders++] = HEADERS_DESKTOP[i];
    append_no_cache(header_req);
    memset(feed_req, 0, sizeof(*feed_req));
    snprintf(feed_req->method, sizeof(feed_req->method), "GET");
    sources_toutiao_feed_url(item->cluster ? item->cluster : item->id, feed_req->url,
                             sizeof(feed_req->url));
    for (int i = 0; HEADERS_DESKTOP[i]; i++)
        feed_req->headers[feed_req->nheaders++] = HEADERS_DESKTOP[i];
    append_no_cache(feed_req);
}

/* ------------------------------------------------------------------ */
/* 腾讯新闻 · 热榜                                                       */
/* ------------------------------------------------------------------ */

int sources_parse_qq_rank(const char *body, size_t len, ItemList *out, char **err) {
    char *jerr = NULL;
    JVal *root = json_parse(body, len, &jerr);
    if (!root || root->type != JSON_OBJ) {
        set_err(err, "榜单解析失败：invalid json");
        json_free(root);
        free(jerr);
        return -1;
    }
    const JVal *idlist = json_obj_get(root, "idlist");
    const JVal *first = json_arr_get(idlist, 0);
    const JVal *list = json_obj_get(first, "newslist");
    if (!list || list->type != JSON_ARR) {
        set_err(err, "榜单数据为空");
        json_free(root);
        return -1;
    }
    size_t n = json_len(list);
    for (size_t i = 0; i < n; i++) {
        const JVal *v = json_arr_get(list, i);
        const char *ts = json_str(v, "title");
        char *id = json_scalar_to_str(v, "id");
        if (!ts || !id || !*id) {
            free(id);
            continue;
        }
        const JVal *he = json_obj_get(v, "hotEvent");
        /* 与腾讯热点榜网页/App 一致：显示 hotEvent.title 的热搜词条标题；缺失时回退到文章标题 */
        const char *hts = json_str(he, "title");
        char *title = trim_dup(hts && *hts ? hts : ts);
        if (strncmp(id, "TIP", 3) == 0 || !*title) {
            free(id);
            free(title);
            continue;
        }
        Item it;
        memset(&it, 0, sizeof(it));
        it.kind = xstrdup("qq");
        it.id = id;
        it.title = title;
        it.hot = json_int(he, "hotScore", 0);
        it.rank = (int)json_int(he, "ranking", (long long)(out->n + 1));
        it.timestamp = json_int(v, "timestamp", 0);
        char tbuf[32];
        format_time_epoch(it.timestamp, tbuf, sizeof(tbuf));
        it.time_text = xstrdup(tbuf);
        const char *ab = json_str(v, "abstract");
        it.abstract = trim_dup(ab ? ab : "");
        const char *src = json_str(v, "source");
        it.source = trim_dup(src ? src : "");
        if (!*it.source) {
            free(it.source);
            it.source = xstrdup("腾讯新闻");
        }
        char ubuf[256];
        it.url = xstrdup(sources_qq_article_url(it.id, ubuf, sizeof(ubuf)));
        itemlist_push(out, it);
    }
    json_free(root);
    if (out->n == 0) {
        set_err(err, "榜单暂无内容");
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* 腾讯新闻 · 频道                                                       */
/* ------------------------------------------------------------------ */

int sources_parse_qq_channel(const char *body, size_t len, ItemList *out, int *has_more, char **err) {
    if (has_more) *has_more = 0;
    char *jerr = NULL;
    JVal *root = json_parse(body, len, &jerr);
    if (!root || root->type != JSON_OBJ) {
        set_err(err, "频道解析失败：invalid json");
        json_free(root);
        free(jerr);
        return -1;
    }
    const JVal *list = json_obj_get(root, "data");
    if (!list || list->type != JSON_ARR) {
        set_err(err, "频道数据为空");
        json_free(root);
        return -1;
    }
    size_t n = json_len(list);
    for (size_t i = 0; i < n; i++) {
        const JVal *v = json_arr_get(list, i);
        if (!json_scalar_is(v, "articletype", "0")) continue;
        const char *ts = json_str(v, "title");
        char *id = json_scalar_to_str(v, "id");
        if (!ts || !id || !*id) {
            free(id);
            continue;
        }
        char *title = trim_dup(ts);
        if (!*title || itemlist_has_id(out, id)) {
            free(id);
            free(title);
            continue;
        }
        Item it;
        memset(&it, 0, sizeof(it));
        it.kind = xstrdup("qq");
        it.id = id;
        it.title = title;
        const JVal *media = json_obj_get(v, "media_info");
        const char *chl = json_str(media, "chl_name");
        it.source = trim_dup(chl ? chl : "");
        if (!*it.source) {
            free(it.source);
            it.source = xstrdup("腾讯新闻");
        }
        const JVal *link = json_obj_get(v, "link_info");
        const char *link_url = json_str(link, "url");
        if (link_url && *link_url) {
            it.url = xstrdup(link_url);
        } else {
            char ubuf[256];
            it.url = xstrdup(sources_qq_article_url(id, ubuf, sizeof(ubuf)));
        }
        const char *sum = json_str(v, "long_summary");
        const char *desc = json_str(v, "desc");
        if (sum && *sum) it.abstract = trim_dup(sum);
        else if (desc) it.abstract = trim_dup(desc);
        else it.abstract = xstrdup("");
        const char *pt = json_str(v, "publish_time");
        char tbuf[32];
        format_datetime_prefix(pt, tbuf, sizeof(tbuf));
        it.time_text = xstrdup(tbuf);
        itemlist_push(out, it);
    }
    if (has_more) *has_more = n > 0;
    json_free(root);
    return 0;
}

/* ------------------------------------------------------------------ */
/* 今日头条 · 热榜                                                       */
/* ------------------------------------------------------------------ */

int sources_parse_toutiao_hot(const char *body, size_t len, ItemList *out, char **err) {
    char *jerr = NULL;
    JVal *root = json_parse(body, len, &jerr);
    if (!root || root->type != JSON_OBJ) {
        set_err(err, "热榜解析失败：invalid json");
        json_free(root);
        free(jerr);
        return -1;
    }
    const JVal *list = json_obj_get(root, "data");
    if (!list || list->type != JSON_ARR) {
        set_err(err, "热榜数据为空");
        json_free(root);
        return -1;
    }
    size_t n = json_len(list);
    for (size_t i = 0; i < n; i++) {
        const JVal *v = json_arr_get(list, i);
        const char *ts = json_str(v, "Title");
        char *cluster = json_scalar_to_str(v, "ClusterId");
        if (!ts || !cluster || !*cluster) {
            free(cluster);
            continue;
        }
        char *title = trim_dup(ts);
        if (!*title) {
            free(cluster);
            free(title);
            continue;
        }
        Item it;
        memset(&it, 0, sizeof(it));
        it.kind = xstrdup("tt_topic");
        it.id = cluster;
        it.cluster = xstrdup(cluster);
        it.rank = out->n + 1;
        it.title = title;
        it.hot = json_int(v, "HotValue", 0);
        const char *label = json_str(v, "Label");
        it.label = trim_dup(label ? label : "");
        char ubuf[256];
        snprintf(ubuf, sizeof(ubuf), "https://www.toutiao.com/trending/%s/", it.cluster);
        it.url = xstrdup(ubuf);
        itemlist_push(out, it);
    }
    json_free(root);
    if (out->n == 0) {
        set_err(err, "热榜暂无内容");
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* 今日头条 · 频道                                                       */
/* ------------------------------------------------------------------ */

int sources_parse_toutiao_channel(const char *body, size_t len, ItemList *out, Cursor *next,
                                  int *has_more, char **err) {
    if (has_more) *has_more = 0;
    if (next) memset(next, 0, sizeof(*next));
    char *jerr = NULL;
    JVal *root = json_parse(body, len, &jerr);
    if (!root || root->type != JSON_OBJ) {
        set_err(err, "频道解析失败：invalid json");
        json_free(root);
        free(jerr);
        return -1;
    }
    const JVal *list = json_obj_get(root, "data");
    if (!list || list->type != JSON_ARR) {
        set_err(err, "频道数据为空");
        json_free(root);
        return -1;
    }
    size_t n = json_len(list);
    long long last_behot = 0;
    /* 当前页内去重（result 里的 id 都以 a/m 前缀区分） */
    ItemList seen;
    itemlist_init(&seen);
    for (size_t i = 0; i < n; i++) {
        const JVal *raw = json_arr_get(list, i);
        const JVal *c = json_obj_get(raw, "content");
        JVal *owned = NULL;
        if (c && c->type == JSON_STR) {
            owned = json_parse(c->u.str.s, c->u.str.len, NULL);
            c = owned;
        }
        if (!c || c->type != JSON_OBJ) {
            json_free(owned);
            continue;
        }
        long long bt = json_int(c, "behot_time", 0);
        if (bt > 0 && (last_behot == 0 || bt < last_behot)) last_behot = bt;
        long long ct = json_int(c, "cell_type", 0);
        const JVal *user_info = json_obj_get(c, "user_info");
        const JVal *user = (user_info && user_info->type == JSON_OBJ) ? user_info : json_obj_get(c, "user");
        const char *uname = NULL;
        if (user && user->type == JSON_OBJ) {
            uname = json_str(user, "name");
            if (!uname || !*uname) uname = json_str(user, "screen_name");
        }
        const char *src0 = json_str(c, "source");
        if (!src0 || !*src0) src0 = json_str(c, "media_name");
        if (!src0 || !*src0) src0 = uname;
        char *source = trim_dup(src0 ? src0 : "");

        if (ct == 0) {
            const char *ts = json_str(c, "title");
            const char *aurl = json_str(c, "article_url");
            int has_video = json_bool(c, "has_video", 0);
            char *gid = json_scalar_to_str(c, "group_id");
            if (!gid || !*gid) {
                free(gid);
                gid = json_scalar_to_str(c, "item_id");
            }
            if (ts && *ts && !has_video && aurl && *aurl && gid && *gid) {
                Buf idb;
                buf_init(&idb);
                buf_puts(&idb, "a");
                buf_puts(&idb, gid);
                char *id = buf_detach(&idb);
                if (!itemlist_has_id(&seen, id)) {
                    Item it;
                    memset(&it, 0, sizeof(it));
                    it.kind = xstrdup("tt_article");
                    it.id = id;
                    it.group_id = gid;
                    it.title = trim_dup(ts);
                    it.source = xstrdup(*source ? source : "今日头条");
                    long long ptime = json_int(c, "publish_time", 0);
                    char tbuf[32];
                    format_time_epoch(ptime, tbuf, sizeof(tbuf));
                    it.time_text = xstrdup(tbuf);
                    const char *ab = json_str(c, "abstract");
                    it.abstract = trim_dup(ab ? ab : "");
                    it.url = xstrdup(aurl);
                    itemlist_push(out, it);
                    Item dup;
                    memset(&dup, 0, sizeof(dup));
                    dup.id = xstrdup(id);
                    itemlist_push(&seen, dup);
                    gid = NULL; /* 所有权转移 */
                    id = NULL;
                }
                free(id);
            }
            free(gid);
        } else if (ct == 32) {
            const char *rich = json_str(c, "rich_content");
            if (!rich || !*rich) rich = json_str(c, "content");
            char *raw_text = text_clean_toutiao(rich ? rich : "");
            char *text = trim_dup(raw_text);
            free(raw_text);
            char *tid = json_scalar_to_str(c, "thread_id");
            if (!tid || !*tid) {
                free(tid);
                tid = json_scalar_to_str(c, "group_id");
            }
            if (!tid || !*tid) {
                free(tid);
                tid = json_scalar_to_str(c, "rid");
            }
            if (*text && tid && *tid) {
                Buf idb;
                buf_init(&idb);
                buf_puts(&idb, "m");
                buf_puts(&idb, tid);
                char *id = buf_detach(&idb);
                if (!itemlist_has_id(&seen, id)) {
                    Item it;
                    memset(&it, 0, sizeof(it));
                    it.kind = xstrdup("tt_micro");
                    it.id = id;
                    it.title = text_headline(text, 24);
                    it.source = xstrdup(*source ? source : "头条用户");
                    long long ptime = json_int(c, "publish_time", 0);
                    char tbuf[32];
                    format_time_epoch(ptime, tbuf, sizeof(tbuf));
                    it.time_text = xstrdup(tbuf);
                    it.text = text;
                    text = NULL;
                    itemlist_push(out, it);
                    Item dup;
                    memset(&dup, 0, sizeof(dup));
                    dup.id = xstrdup(id);
                    itemlist_push(&seen, dup);
                    id = NULL;
                }
                free(id);
            }
            free(text);
            free(tid);
        }
        free(source);
        json_free(owned);
    }
    itemlist_free(&seen);
    int more_flag = json_bool(root, "has_more", 1);
    if (next && last_behot > 0) {
        next->valid = 1;
        next->max_behot_time = last_behot;
    }
    if (has_more) *has_more = (more_flag && last_behot > 0 && n > 0) ? 1 : 0;
    json_free(root);
    return 0;
}

/* ------------------------------------------------------------------ */
/* 统一分页入口                                                          */
/* ------------------------------------------------------------------ */

int sources_parse_page(const Feed *feed, const char *body, size_t len, const Cursor *cur,
                       ItemList *out, Cursor *next, int *has_more, char **err) {
    if (has_more) *has_more = 0;
    if (next) memset(next, 0, sizeof(*next));
    if (!feed) return -1;
    switch (feed->mode) {
        case FEED_QQ_HOT: {
            ItemList tmp;
            itemlist_init(&tmp);
            int rc = sources_parse_qq_rank(body, len, &tmp, err);
            if (rc != 0) {
                itemlist_free(&tmp);
                return -1;
            }
            for (int i = 0; i < tmp.n; i++) itemlist_push(out, tmp.v[i]);
            free(tmp.v);
            return 0;
        }
        case FEED_QQ_CHANNEL:
        case FEED_QQ_PC: {
            int hm = 0;
            int rc = sources_parse_qq_channel(body, len, out, &hm, err);
            if (rc != 0) return -1;
            int page = (cur && cur->valid && cur->page > 0) ? cur->page : 1;
            /* getPCList 只有前两页有效（第 3 页起与第 2 页完全相同），第 2 页之后不再显示「加载更多」 */
            if (has_more) *has_more = (feed->mode == FEED_QQ_PC && page >= 2) ? 0 : hm;
            if (next) {
                next->valid = 1;
                next->page = page + 1;
            }
            return 0;
        }
        case FEED_TT_HOT: {
            ItemList tmp;
            itemlist_init(&tmp);
            int rc = sources_parse_toutiao_hot(body, len, &tmp, err);
            if (rc != 0) {
                itemlist_free(&tmp);
                return -1;
            }
            for (int i = 0; i < tmp.n; i++) itemlist_push(out, tmp.v[i]);
            free(tmp.v);
            return 0;
        }
        case FEED_TT_CHANNEL: {
            Cursor nxt;
            int hm = 0;
            int rc = sources_parse_toutiao_channel(body, len, out, &nxt, &hm, err);
            if (rc != 0) return -1;
            if (has_more) *has_more = hm;
            if (next) *next = nxt;
            return 0;
        }
        default:
            set_err(err, "未知来源");
            return -1;
    }
}
