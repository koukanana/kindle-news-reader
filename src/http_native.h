/* 原生 HTTP(S) 客户端：基于 mbedtls + 原生 socket，不依赖外部 curl */
#ifndef NR_HTTP_NATIVE_H
#define NR_HTTP_NATIVE_H

#include "net.h"

int net_fetch_native(void *ctx, const HttpRequest *req, FetchResp *resp);

#endif
