/* 离线文章保存与读取（HTML 供浏览器/KOReader 阅读，TXT 供本应用重开） */
#ifndef NR_STORE_H
#define NR_STORE_H

#include "sources.h"
#include "text.h"

typedef struct {
    char *title;
    char *source;
    char *meta;
    char *base;
    long long epoch;
} OfflineEntry;

typedef struct {
    OfflineEntry *v;
    int n, cap;
} OfflineList;

void offline_list_init(OfflineList *l);
void offline_list_free(OfflineList *l);

/* 保存文章；成功返回 0 并写出 base（可传 NULL） */
int store_save_article(const char *home, const Item *item, const Doc *doc, char **out_base,
                       char **err);
/* 读取离线索引，最新在前 */
void store_list_offline(const char *home, OfflineList *out);
/* 读取一篇离线文章，填充 item（kind=offline）与 doc */
int store_load_offline(const char *home, const char *base, Item *item, Doc *doc, char **err);
char *store_html_escape(const char *s);

#endif
