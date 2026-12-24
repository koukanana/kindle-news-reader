/* HTML 清洗与正文抽取（从 KOReader 插件版移植） */
#ifndef NR_TEXT_H
#define NR_TEXT_H

#include "sources.h"

typedef struct {
    char **v;
    int n, cap;
} StrList;

void strlist_init(StrList *l);
void strlist_push(StrList *l, char *s); /* 接管所有权 */
void strlist_free(StrList *l);

typedef struct {
    char *title;
    char *source;
    char *time_text;
    char *abstract;
    char *meta_line; /* 已拼好的「来源 · 时间 · 热度」行；空则按字段拼 */
    char **paras;
    int nparas, cap;
    long long talk_count;
    long long read_count;
    int has_counts;
} Doc;

void doc_init(Doc *d);
void doc_free(Doc *d);
void doc_add_para(Doc *d, char *s); /* 接管所有权 */

char *text_decode_entities(const char *s);
StrList text_html_lines(const char *html);
char *text_html_to_text(const char *html);
char *text_clean_inline(const char *s);
char *text_clean_toutiao(const char *raw);
char *text_headline(const char *text, int max_chars);
char *text_truncate(const char *s, int max_chars);

int text_parse_qq_article(const char *html, const Item *item, Doc *doc, char **err);
int text_parse_toutiao_article(const char *html, const Item *item, Doc *doc, char **err);
int text_parse_toutiao_micro(const Item *item, Doc *doc, char **err);
int text_parse_toutiao_topic(const char *header, size_t hlen, const char *feed, size_t flen,
                             const Item *item, Doc *doc, char **err);

/* 拼出阅读页/离线页的元信息行，调用者 free */
char *text_meta_line(const Item *item, const Doc *doc);

#endif
