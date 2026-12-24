/* 腾讯新闻 / 今日头条 公开接口的请求构造与列表解析 */
#ifndef NR_SOURCES_H
#define NR_SOURCES_H

#include <stddef.h>

typedef struct {
    char *kind;     /* "qq" | "tt_topic" | "tt_article" | "tt_micro" | "offline" */
    char *id;
    char *title;
    char *source;
    char *time_text;
    char *abstract;
    char *text;     /* tt_micro 全文 / 离线正文 */
    char *url;
    char *cluster;  /* tt_topic */
    char *group_id; /* tt_article */
    char *label;    /* 热 / 新 */
    char *offline_base; /* offline: 离线文件名前缀 */
    long long hot;
    long long timestamp;
    int rank;
} Item;

typedef struct {
    Item *v;
    int n, cap;
} ItemList;

typedef struct {
    int valid;
    int page;
    long long max_behot_time;
} Cursor;

typedef enum {
    FEED_QQ_HOT = 0,
    FEED_QQ_CHANNEL,   /* POST getHotModuleList（要闻/科技/财经…） */
    FEED_QQ_PC,        /* POST getPCList（历史/育儿/理财/电视剧/北京/上海） */
    FEED_TT_HOT,
    FEED_TT_CHANNEL,
    FEED_OFFLINE
} FeedMode;

typedef struct {
    const char *key;
    const char *provider;
    const char *name;
    const char *title;
    FeedMode mode;
    const char *channel;
} Feed;

typedef struct {
    char method[8];
    char url[1024];
    char body[768];
    const char *headers[4];
    int nheaders;
} HttpRequest;

void item_free(Item *it);
void itemlist_init(ItemList *list);
void itemlist_push(ItemList *list, Item item);
void itemlist_free(ItemList *list);
int itemlist_has_id(const ItemList *list, const char *id);

const Feed *sources_qq_feeds(int *n);
const Feed *sources_tt_feeds(int *n);
const Feed *sources_qq_sections(int *n);
const Feed *sources_tt_sections(int *n);
const Feed *sources_find(const char *key);

void sources_build_request(const Feed *feed, const Cursor *cur, HttpRequest *req);

/* 正文相关请求 */
void sources_build_qq_article_request(const Item *item, HttpRequest *req);
void sources_build_tt_article_request(const Item *item, HttpRequest *req);
void sources_build_topic_requests(const Item *item, HttpRequest *header_req, HttpRequest *feed_req);

const char *sources_qq_article_url(const char *id, char *buf, size_t cap);
const char *sources_toutiao_article_url(const char *gid, char *buf, size_t cap);
const char *sources_toutiao_topic_url(const char *cluster, char *buf, size_t cap);
const char *sources_toutiao_feed_url(const char *cluster, char *buf, size_t cap);

int sources_parse_qq_rank(const char *body, size_t len, ItemList *out, char **err);
int sources_parse_qq_channel(const char *body, size_t len, ItemList *out, int *has_more, char **err);
int sources_parse_toutiao_hot(const char *body, size_t len, ItemList *out, char **err);
int sources_parse_toutiao_channel(const char *body, size_t len, ItemList *out, Cursor *next,
                                  int *has_more, char **err);

int sources_parse_page(const Feed *feed, const char *body, size_t len, const Cursor *cur,
                       ItemList *out, Cursor *next, int *has_more, char **err);

#endif
