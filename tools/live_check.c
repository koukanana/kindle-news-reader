/* 联网冒烟：用当前启用的 net_fetch 走真实接口（QQ 热榜/头条热榜/频道/正文/话题）
 * 用法：cc -DUSE_NATIVE_HTTP ... tools/live_check.c ... -lm -o build/live_check && ./build/live_check
 */
#define _POSIX_C_SOURCE 200809L
#include "json.h"
#include "net.h"
#include "sources.h"
#include "text.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails = 0;

static int fetch_parse(const Feed *f, Cursor *cur, ItemList *out, int *has_more, Cursor *next) {
    HttpRequest req;
    sources_build_request(f, cur, &req);
    FetchResp resp;
    int rc = net_fetch(NULL, &req, &resp);
    if (rc != 0) {
        printf("  [FAIL] %s fetch: %s\n", f->key, resp.error ? resp.error : "?");
        fails++;
        fetch_resp_free(&resp);
        return -1;
    }
    char *err = NULL;
    int prc = sources_parse_page(f, resp.body, resp.len, cur, out, next, has_more, &err);
    printf("  [%s] %s http=%d bytes=%zu items=%d has_more=%d %s\n", prc == 0 ? "OK" : "FAIL", f->key,
           resp.status, resp.len, out->n, *has_more, err ? err : "");
    if (prc != 0) fails++;
    free(err);
    fetch_resp_free(&resp);
    return prc;
}

static void show_items(const ItemList *l, int max) {
    for (int i = 0; i < l->n && i < max; i++) {
        const Item *it = &l->v[i];
        printf("    #%d [%s] id=%s title=%.40s hot=%lld time=%s src=%s\n", i, it->kind, it->id, it->title,
               it->hot, it->time_text, it->source ? it->source : "");
    }
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    const char *keys[] = {"qq_board", "tt_board", "qq_tech", "qq_history", "tt_finance", "tt_home"};
    for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
        const Feed *f = sources_find(keys[k]);
        if (!f) {
            printf("feed %s not found\n", keys[k]);
            fails++;
            continue;
        }
        printf("== feed %s (%s)\n", f->key, f->name);
        Cursor cur;
        memset(&cur, 0, sizeof(cur));
        ItemList list;
        itemlist_init(&list);
        int has_more = 0;
        Cursor next;
        memset(&next, 0, sizeof(next));
        if (fetch_parse(f, &cur, &list, &has_more, &next) == 0) {
            show_items(&list, 3);
            /* 第二页（头条频道带 max_behot_time；QQ 板块 POST 带 flush_num） */
            Cursor cur2 = next;
            if (cur2.valid || f->mode == FEED_QQ_CHANNEL || f->mode == FEED_QQ_PC) {
                ItemList list2;
                itemlist_init(&list2);
                int hm2 = 0;
                Cursor nx2;
                memset(&nx2, 0, sizeof(nx2));
                printf("  -- page 2 (valid=%d page=%d max_behot=%lld)\n", cur2.valid, cur2.page,
                       cur2.max_behot_time);
                if (fetch_parse(f, &cur2, &list2, &hm2, &nx2) == 0) {
                    int fresh = 0;
                    for (int i = 0; i < list2.n; i++)
                        if (!itemlist_has_id(&list, list2.v[i].id)) fresh++;
                    printf("    page2 items=%d fresh=%d\n", list2.n, fresh);
                }
                itemlist_free(&list2);
            }
        }
        /* 打开文章：QQ 正文 / 头条正文 / 微头条 / 话题聚合 */
        {
            const Item *pick_qq = NULL, *pick_art = NULL, *pick_micro = NULL, *pick_topic = NULL;
            for (int i = 0; i < list.n; i++) {
                const Item *it = &list.v[i];
                if (!pick_qq && strncmp(f->key, "qq_", 3) == 0 && strcmp(it->kind, "qq") == 0) pick_qq = it;
                if (!pick_art && strcmp(it->kind, "tt_article") == 0) pick_art = it;
                if (!pick_micro && strcmp(it->kind, "tt_micro") == 0) pick_micro = it;
                if (!pick_topic && strcmp(it->kind, "tt_topic") == 0) pick_topic = it;
            }
            if (pick_qq) {
                HttpRequest req;
                sources_build_qq_article_request(pick_qq, &req);
                FetchResp resp;
                if (net_fetch(NULL, &req, &resp) == 0) {
                    Doc doc;
                    doc_init(&doc);
                    char *err = NULL;
                    int prc = text_parse_qq_article(resp.body, pick_qq, &doc, &err);
                    char *meta = text_meta_line(pick_qq, &doc);
                    printf("  [%s] qq article http=%d bytes=%zu title=%.36s paras=%d meta=%s %s\n",
                           prc == 0 ? "OK" : "FAIL", resp.status, resp.len, doc.title ? doc.title : "",
                           doc.nparas, meta ? meta : "", err ? err : "");
                    if (prc != 0) fails++;
                    free(meta);
                    free(err);
                    doc_free(&doc);
                } else {
                    printf("  [FAIL] qq article fetch: %s\n", resp.error ? resp.error : "?");
                    fails++;
                }
                fetch_resp_free(&resp);
            }
            if (pick_art) {
                HttpRequest req;
                sources_build_tt_article_request(pick_art, &req);
                FetchResp resp;
                if (net_fetch(NULL, &req, &resp) == 0) {
                    Doc doc;
                    doc_init(&doc);
                    char *err = NULL;
                    int prc = text_parse_toutiao_article(resp.body, pick_art, &doc, &err);
                    char *meta = text_meta_line(pick_art, &doc);
                    printf("  [%s] tt article http=%d bytes=%zu title=%.36s paras=%d meta=%s %s\n",
                           prc == 0 ? "OK" : "FAIL", resp.status, resp.len, doc.title ? doc.title : "",
                           doc.nparas, meta ? meta : "", err ? err : "");
                    if (prc != 0) fails++;
                    free(meta);
                    free(err);
                    doc_free(&doc);
                } else {
                    printf("  [FAIL] tt article fetch: %s\n", resp.error ? resp.error : "?");
                    fails++;
                }
                fetch_resp_free(&resp);
            } else {
                printf("  (no tt_article on this page)\n");
            }
            if (pick_micro) {
                Doc doc;
                doc_init(&doc);
                char *err = NULL;
                int prc = text_parse_toutiao_micro(pick_micro, &doc, &err);
                printf("  [%s] tt micro paras=%d first=%.30s %s\n", prc == 0 ? "OK" : "FAIL", doc.nparas,
                       doc.nparas > 0 && doc.paras ? doc.paras[0] : "", err ? err : "");
                if (prc != 0) fails++;
                free(err);
                doc_free(&doc);
            }
            if (pick_topic) {
                HttpRequest hreq, freq;
                sources_build_topic_requests(pick_topic, &hreq, &freq);
                FetchResp hr, fr;
                if (net_fetch(NULL, &hreq, &hr) == 0 && net_fetch(NULL, &freq, &fr) == 0) {
                    Doc doc;
                    doc_init(&doc);
                    char *err = NULL;
                    int prc = text_parse_toutiao_topic(hr.body, hr.len, fr.body, fr.len, pick_topic, &doc, &err);
                    char *meta = text_meta_line(pick_topic, &doc);
                    printf("  [%s] tt topic header=%zu feed=%zu title=%.36s paras=%d meta=%s %s\n",
                           prc == 0 ? "OK" : "FAIL", hr.len, fr.len, doc.title ? doc.title : "", doc.nparas,
                           meta ? meta : "", err ? err : "");
                    if (prc != 0) fails++;
                    free(meta);
                    free(err);
                    doc_free(&doc);
                } else {
                    printf("  [FAIL] tt topic fetch: %s / %s\n", hr.error ? hr.error : "ok", fr.error ? fr.error : "ok");
                    fails++;
                }
                fetch_resp_free(&hr);
                fetch_resp_free(&fr);
            }
        }
        itemlist_free(&list);
    }
    printf("live_check fails=%d\n", fails);
    return fails ? 1 : 0;
}
