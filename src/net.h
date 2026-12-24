/* HTTP(S) 传输：编译期三选一——USE_NATIVE_HTTP（内置 mbedtls 客户端）> USE_LIBCURL > 调用系统 curl 可执行文件 */
#ifndef NR_NET_H
#define NR_NET_H

#include "sources.h"

typedef struct {
    int status;
    char *body;
    size_t len;
    char *error;
} FetchResp;

/* 成功完成传输返回 0（resp->status 为 HTTP 状态码）；传输层失败返回 -1 并填 resp->error */
typedef int (*FetchFn)(void *ctx, const HttpRequest *req, FetchResp *resp);

void fetch_resp_free(FetchResp *r);
int net_fetch(void *ctx, const HttpRequest *req, FetchResp *resp);

#endif
