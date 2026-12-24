/* 原生 HTTP(S) 客户端：mbedtls 做 TLS，socket 收发，内置 Mozilla CA 根证书校验
 *
 * 支持：GET/POST、HTTP/1.1、https（TLS 1.2/1.3）、跟随 301/302/303/307/308 重定向（最多 5 次）、
 *      chunked 传输解码、Connection: close 读取、超时控制（连接 10s / 读写 25s）。
 * 不发送 Accept-Encoding: gzip，服务端按明文返回；若收到 gzip 会明确报错而不是返回乱码。
 */
#define _POSIX_C_SOURCE 200809L

#include "net.h"
#include "http_native.h"
#include "ca_bundle.h"
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define MAX_REDIRECTS 5
#define CONNECT_TIMEOUT_MS 10000
#define IO_TIMEOUT_SEC 25

typedef struct {
    char scheme[8];
    char host[256];
    int port;
    char path[1536];
} Url;

typedef struct {
    int fd;
    int tls;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    int ssl_init;
    int conf_init;
} Conn;

/* 进程内复用：CA 链只解析一次，RNG 只初始化一次（单线程使用） */
static mbedtls_x509_crt g_ca;
static int g_ca_state = 0; /* 0 未加载，1 就绪，-1 失败 */
static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_drbg;
static int g_rng_ready = 0;

static char *mbed_err(const char *what, int ret) {
    char desc[192];
    desc[0] = '\0';
    mbedtls_strerror(ret, desc, sizeof(desc));
    char buf[400];
    snprintf(buf, sizeof(buf), "%s：%s (-0x%04X)", what, desc[0] ? desc : "未知错误",
             (unsigned)(-ret));
    return xstrdup(buf);
}

static int parse_url(const char *url, Url *u, char **err) {
    memset(u, 0, sizeof(*u));
    const char *sep = strstr(url, "://");
    if (!sep) {
        *err = xstrdup("URL 缺少协议头");
        return -1;
    }
    size_t sl = (size_t)(sep - url);
    if (sl >= sizeof(u->scheme)) sl = sizeof(u->scheme) - 1;
    for (size_t i = 0; i < sl; i++) u->scheme[i] = (char)tolower((unsigned char)url[i]);
    u->scheme[sl] = '\0';
    if (strcmp(u->scheme, "http") != 0 && strcmp(u->scheme, "https") != 0) {
        *err = xstrdup("仅支持 http/https 协议");
        return -1;
    }
    const char *p = sep + 3;
    const char *slash = strpbrk(p, "/?#");
    const char *host_end = slash ? slash : p + strlen(p);
    const char *colon = (const char *)memchr(p, ':', (size_t)(host_end - p));
    const char *host_stop = colon ? colon : host_end;
    size_t hl = (size_t)(host_stop - p);
    if (hl == 0 || hl >= sizeof(u->host)) {
        *err = xstrdup("URL 主机名无效");
        return -1;
    }
    memcpy(u->host, p, hl);
    u->host[hl] = '\0';
    u->port = strcmp(u->scheme, "https") == 0 ? 443 : 80;
    if (colon) {
        int pr = atoi(colon + 1);
        if (pr > 0 && pr < 65536) u->port = pr;
    }
    if (slash) {
        if (*slash == '/') {
            if (strlen(slash) >= sizeof(u->path)) {
                *err = xstrdup("URL 过长");
                return -1;
            }
            strcpy(u->path, slash);
        } else {
            snprintf(u->path, sizeof(u->path), "/%s", slash);
        }
    } else {
        snprintf(u->path, sizeof(u->path), "/");
    }
    char *hash = strchr(u->path, '#');
    if (hash) *hash = '\0';
    return 0;
}

static char *resolve_location(const Url *base, const char *loc) {
    if (strncasecmp(loc, "http://", 7) == 0 || strncasecmp(loc, "https://", 8) == 0)
        return xstrdup(loc);
    int defport = strcmp(base->scheme, "https") == 0 ? 443 : 80;
    char hostport[300];
    if (base->port == defport) snprintf(hostport, sizeof(hostport), "%s", base->host);
    else snprintf(hostport, sizeof(hostport), "%s:%d", base->host, base->port);
    char out[2048];
    if (loc[0] == '/') {
        snprintf(out, sizeof(out), "%s://%s%s", base->scheme, hostport, loc);
    } else if (loc[0] == '?') {
        snprintf(out, sizeof(out), "%s://%s%s%s", base->scheme, hostport, base->path, loc);
    } else {
        char dir[1536];
        snprintf(dir, sizeof(dir), "%s", base->path);
        char *q = strpbrk(dir, "?#");
        if (q) *q = '\0';
        char *last = strrchr(dir, '/');
        if (last) last[1] = '\0';
        else snprintf(dir, sizeof(dir), "/");
        snprintf(out, sizeof(out), "%s://%s%s%s", base->scheme, hostport, dir, loc);
    }
    return xstrdup(out);
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len) {
    Conn *c = (Conn *)ctx;
    ssize_t n = send(c->fd, buf, len, MSG_NOSIGNAL);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
    return (int)n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len) {
    Conn *c = (Conn *)ctx;
    ssize_t n = recv(c->fd, buf, len, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    return (int)n;
}

static int tls_start(Conn *c, const char *host, char **err) {
    if (!g_rng_ready) {
        mbedtls_entropy_init(&g_entropy);
        mbedtls_ctr_drbg_init(&g_drbg);
        int rc = mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_entropy,
                                       (const unsigned char *)"newsreader-native", 17);
        if (rc != 0) {
            *err = mbed_err("初始化随机数失败", rc);
            return -1;
        }
        g_rng_ready = 1;
    }
    if (g_ca_state == 0) {
        mbedtls_x509_crt_init(&g_ca);
        int rc = mbedtls_x509_crt_parse(&g_ca, (const unsigned char *)nr_ca_bundle_pem,
                                        nr_ca_bundle_len);
        if (rc != 0) {
            g_ca_state = -1;
            *err = mbed_err("解析内置 CA 证书失败", rc);
            return -1;
        }
        g_ca_state = 1;
    }
    if (g_ca_state < 0) {
        *err = xstrdup("内置 CA 证书不可用");
        return -1;
    }
    mbedtls_ssl_init(&c->ssl);
    c->ssl_init = 1;
    mbedtls_ssl_config_init(&c->conf);
    c->conf_init = 1;
    int rc = mbedtls_ssl_config_defaults(&c->conf, MBEDTLS_SSL_IS_CLIENT,
                                         MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) {
        *err = mbed_err("TLS 配置失败", rc);
        return -1;
    }
    mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&c->conf, &g_ca, NULL);
    mbedtls_ssl_conf_rng(&c->conf, mbedtls_ctr_drbg_random, &g_drbg);
    mbedtls_ssl_conf_read_timeout(&c->conf, IO_TIMEOUT_SEC * 1000);
    rc = mbedtls_ssl_setup(&c->ssl, &c->conf);
    if (rc != 0) {
        *err = mbed_err("TLS 会话初始化失败", rc);
        return -1;
    }
    rc = mbedtls_ssl_set_hostname(&c->ssl, host);
    if (rc != 0) {
        *err = mbed_err("TLS 设置主机名失败", rc);
        return -1;
    }
    mbedtls_ssl_set_bio(&c->ssl, c, bio_send, bio_recv, NULL);
    for (;;) {
        rc = mbedtls_ssl_handshake(&c->ssl);
        if (rc == 0) break;
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        *err = mbed_err("TLS 握手失败", rc);
        return -1;
    }
    uint32_t vr = mbedtls_ssl_get_verify_result(&c->ssl);
    if (vr != 0) {
        char vbuf[192];
        mbedtls_x509_crt_verify_info(vbuf, sizeof(vbuf), "", vr);
        char msg[400];
        char *nl = strchr(vbuf, '\n');
        if (nl) *nl = '\0';
        snprintf(msg, sizeof(msg), "TLS 证书校验失败：%s", vbuf);
        *err = xstrdup(msg);
        return -1;
    }
    c->tls = 1;
    return 0;
}

static void conn_close(Conn *c) {
    if (c->tls && c->ssl_init) mbedtls_ssl_close_notify(&c->ssl);
    if (c->ssl_init) mbedtls_ssl_free(&c->ssl);
    if (c->conf_init) mbedtls_ssl_config_free(&c->conf);
    if (c->fd >= 0) close(c->fd);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

static int connect_host(Conn *c, const Url *u, char **err) {
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    char portstr[16];
    snprintf(portstr, sizeof(portstr), "%d", u->port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    int rc = getaddrinfo(u->host, portstr, &hints, &res);
    if (rc != 0 || !res) {
        char b[300];
        snprintf(b, sizeof(b), "DNS 解析失败 %s：%s", u->host, gai_strerror(rc));
        *err = xstrdup(b);
        return -1;
    }
    int fd = -1, last_err = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            last_err = errno;
            continue;
        }
        int fl = fcntl(fd, F_GETFL, 0);
        if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        int cr = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (cr != 0 && errno == EINPROGRESS) {
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            int pr = poll(&pfd, 1, CONNECT_TIMEOUT_MS);
            if (pr > 0) {
                int soerr = 0;
                socklen_t sl = sizeof(soerr);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl) == 0 && soerr == 0) cr = 0;
                else {
                    errno = soerr;
                    cr = -1;
                }
            } else {
                errno = pr == 0 ? ETIMEDOUT : errno;
                cr = -1;
            }
        }
        if (cr == 0) break;
        last_err = errno;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        char b[300];
        snprintf(b, sizeof(b), "连接 %s:%d 失败：%s", u->host, u->port, strerror(last_err));
        *err = xstrdup(b);
        return -1;
    }
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
    struct timeval tv;
    tv.tv_sec = IO_TIMEOUT_SEC;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    tv.tv_sec = 10;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    c->fd = fd;
    if (strcmp(u->scheme, "https") == 0) {
        if (tls_start(c, u->host, err) != 0) {
            conn_close(c);
            return -1;
        }
    }
    return 0;
}

static int conn_write_all(Conn *c, const char *data, size_t len, char **err) {
    size_t off = 0;
    int stalls = 0;
    while (off < len) {
        int n;
        if (c->tls) {
            n = mbedtls_ssl_write(&c->ssl, (const unsigned char *)data + off, len - off);
            if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
                if (++stalls > 2000) {
                    *err = xstrdup("发送请求超时");
                    return -1;
                }
                continue;
            }
            if (n < 0) {
                *err = mbed_err("发送请求失败", n);
                return -1;
            }
        } else {
            ssize_t w = send(c->fd, data + off, len - off, MSG_NOSIGNAL);
            if (w < 0) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    if (++stalls > 2000) {
                        *err = xstrdup("发送请求超时");
                        return -1;
                    }
                    continue;
                }
                char b[160];
                snprintf(b, sizeof(b), "发送请求失败：%s", strerror(errno));
                *err = xstrdup(b);
                return -1;
            }
            n = (int)w;
        }
        off += (size_t)n;
        stalls = 0;
    }
    return 0;
}

static int conn_read_all(Conn *c, Buf *out, char **err) {
    char tmp[4096];
    for (;;) {
        int n;
        if (c->tls) {
            n = mbedtls_ssl_read(&c->ssl, (unsigned char *)tmp, sizeof(tmp));
            if (n == 0 || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) break;
            if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (n == MBEDTLS_ERR_SSL_TIMEOUT) break; /* 读超时：已收到的数据按完整响应处理 */
            if (n < 0) {
                *err = mbed_err("读取响应失败", n);
                return -1;
            }
        } else {
            ssize_t r = recv(c->fd, tmp, sizeof(tmp), 0);
            if (r == 0) break;
            if (r < 0) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                char b[160];
                snprintf(b, sizeof(b), "读取响应失败：%s", strerror(errno));
                *err = xstrdup(b);
                return -1;
            }
            n = (int)r;
        }
        buf_putn(out, tmp, (size_t)n);
    }
    return 0;
}

static int header_is(const char *line, const char *name) {
    size_t n = strlen(name);
    return strncasecmp(line, name, n) == 0 && line[n] == ':';
}

/* 去掉头部值两端空白，返回新串 */
static char *trim_value_dup(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) n--;
    return xstrndup(s, n);
}

static char *decode_chunked(const char *body, size_t len, size_t *out_len) {
    Buf b;
    buf_init(&b);
    size_t i = 0;
    while (i < len) {
        size_t ls = i;
        while (i < len && body[i] != '\n') i++;
        if (i >= len) break;
        size_t le = i;
        if (le > ls && body[le - 1] == '\r') le--;
        char hex[32];
        size_t hn = le - ls;
        if (hn >= sizeof(hex)) hn = sizeof(hex) - 1;
        memcpy(hex, body + ls, hn);
        hex[hn] = '\0';
        char *semi = strchr(hex, ';');
        if (semi) *semi = '\0';
        char *endp = NULL;
        unsigned long sz = strtoul(hex, &endp, 16);
        if (endp == hex) break;
        i++; /* 跳过 '\n' */
        if (sz == 0) break;
        if (i + sz > len) sz = len - i;
        buf_putn(&b, body + i, sz);
        i += sz;
        if (i < len && body[i] == '\r') i++;
        if (i < len && body[i] == '\n') i++;
    }
    *out_len = b.len;
    if (!b.s) return xstrdup("");
    return buf_detach(&b);
}

/* 发送单次请求并解析响应（不处理重定向） */
static int do_request(const HttpRequest *req, const Url *u, int *status_out, char **body_out,
                      size_t *len_out, char **location_out, char **err) {
    Conn c;
    memset(&c, 0, sizeof(c));
    c.fd = -1;
    if (connect_host(&c, u, err) != 0) return -1;

    const char *method = req->method[0] ? req->method : "GET";
    int is_post = strcmp(method, "POST") == 0;
    const char *body = (is_post && req->body[0]) ? req->body : "";
    size_t blen = strlen(body);

    Buf out;
    buf_init(&out);
    buf_printf(&out, "%s %s HTTP/1.1\r\n", method, u->path);
    int defport = strcmp(u->scheme, "https") == 0 ? 443 : 80;
    if (u->port == defport) buf_printf(&out, "Host: %s\r\n", u->host);
    else buf_printf(&out, "Host: %s:%d\r\n", u->host, u->port);
    int has_conn = 0, has_acc = 0, has_enc = 0, has_ct = 0, has_ua = 0;
    for (int i = 0; i < req->nheaders; i++) {
        const char *h = req->headers[i];
        if (!h || !*h) continue;
        if (header_is(h, "Host")) continue;
        if (header_is(h, "Connection")) has_conn = 1;
        if (header_is(h, "Accept")) has_acc = 1;
        if (header_is(h, "Accept-Encoding")) has_enc = 1;
        if (header_is(h, "Content-Type")) has_ct = 1;
        if (header_is(h, "User-Agent")) has_ua = 1;
        if (header_is(h, "Content-Length")) continue;
        buf_puts(&out, h);
        buf_puts(&out, "\r\n");
    }
    if (!has_conn) buf_puts(&out, "Connection: close\r\n");
    if (!has_acc) buf_puts(&out, "Accept: */*\r\n");
    if (!has_enc) buf_puts(&out, "Accept-Encoding: identity\r\n");
    if (!has_ua) buf_puts(&out, "User-Agent: Mozilla/5.0 (Kindle) AppleWebKit/537.36 Safari/537.36\r\n");
    if (is_post) {
        if (!has_ct) buf_puts(&out, "Content-Type: application/x-www-form-urlencoded\r\n");
        buf_printf(&out, "Content-Length: %zu\r\n", blen);
    }
    buf_puts(&out, "\r\n");
    if (is_post && blen > 0) buf_putn(&out, body, blen);

    if (conn_write_all(&c, out.s ? out.s : "", out.len, err) != 0) {
        buf_free(&out);
        conn_close(&c);
        return -1;
    }
    buf_free(&out);

    Buf raw;
    buf_init(&raw);
    if (conn_read_all(&c, &raw, err) != 0) {
        buf_free(&raw);
        conn_close(&c);
        return -1;
    }
    conn_close(&c);

    const char *data = raw.s ? raw.s : "";
    size_t dlen = raw.len;
    /* 找头部结束位置 */
    const char *hend = strstr(data, "\r\n\r\n");
    size_t hdr_len = 0, body_off = 0;
    if (hend) {
        hdr_len = (size_t)(hend - data);
        body_off = hdr_len + 4;
    } else {
        const char *hend2 = strstr(data, "\n\n");
        if (hend2) {
            hdr_len = (size_t)(hend2 - data);
            body_off = hdr_len + 2;
        } else {
            hdr_len = dlen;
            body_off = dlen;
        }
    }
    if (hdr_len == 0) {
        buf_free(&raw);
        *err = xstrdup("响应为空或格式异常");
        return -1;
    }
    char *head = xstrndup(data, hdr_len);

    /* 状态行 */
    int status = 0;
    if (strncmp(head, "HTTP/", 5) == 0) {
        const char *sp = strchr(head, ' ');
        if (sp) status = atoi(sp + 1);
    }
    if (status <= 0) {
        free(head);
        buf_free(&raw);
        *err = xstrdup("响应状态行异常");
        return -1;
    }

    char *location = NULL;
    int chunked = 0, gzipped = 0;
    long long content_len = -1;
    char *line = head;
    int first = 1;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        size_t ll = strlen(line);
        if (ll > 0 && line[ll - 1] == '\r') line[ll - 1] = '\0';
        if (first) {
            first = 0;
        } else if (header_is(line, "Location")) {
            free(location);
            location = trim_value_dup(line + 9);
        } else if (header_is(line, "Transfer-Encoding")) {
            const char *v = line + 18;
            if (ci_strstr(v, "chunked")) chunked = 1;
        } else if (header_is(line, "Content-Encoding")) {
            const char *v = line + 17;
            if (ci_strstr(v, "gzip")) gzipped = 1;
        } else if (header_is(line, "Content-Length")) {
            content_len = atoll(line + 15);
        }
        if (!nl) break;
        line = nl + 1;
    }
    free(head);

    const char *bptr = data + body_off;
    size_t blen_resp = dlen > body_off ? dlen - body_off : 0;
    char *body_res = NULL;
    size_t body_len = 0;
    if (gzipped) {
        buf_free(&raw);
        free(location);
        *err = xstrdup("服务端返回了 gzip 压缩响应，当前客户端未启用解压");
        return -1;
    }
    if (chunked) {
        body_res = decode_chunked(bptr, blen_resp, &body_len);
    } else if (content_len >= 0 && (size_t)content_len < blen_resp) {
        body_len = (size_t)content_len;
        body_res = xstrndup(bptr, body_len);
    } else {
        body_len = blen_resp;
        body_res = xstrndup(bptr, body_len);
    }
    buf_free(&raw);

    *status_out = status;
    *body_out = body_res;
    *len_out = body_len;
    *location_out = location;
    return 0;
}

int net_fetch_native(void *ctx, const HttpRequest *req, FetchResp *resp) {
    (void)ctx;
    memset(resp, 0, sizeof(*resp));
    if (!req || !req->url[0]) {
        resp->error = xstrdup("请求 URL 为空");
        return -1;
    }
    char *cur_url = xstrdup(req->url);
    char *method = xstrdup(req->method[0] ? req->method : "GET");
    char *req_body = xstrdup(req->body);

    for (int hop = 0; hop <= MAX_REDIRECTS; hop++) {
        Url u;
        char *err = NULL;
        if (parse_url(cur_url, &u, &err) != 0) {
            resp->error = err ? err : xstrdup("URL 解析失败");
            break;
        }
        HttpRequest r;
        memset(&r, 0, sizeof(r));
        snprintf(r.method, sizeof(r.method), "%s", method);
        snprintf(r.url, sizeof(r.url), "%s", cur_url);
        snprintf(r.body, sizeof(r.body), "%s", req_body);
        for (int i = 0; i < req->nheaders && i < 4; i++) r.headers[r.nheaders++] = req->headers[i];

        int status = 0;
        char *rb = NULL;
        size_t rl = 0;
        char *loc = NULL;
        if (do_request(&r, &u, &status, &rb, &rl, &loc, &err) != 0) {
            resp->error = err ? err : xstrdup("请求失败");
            free(loc);
            free(rb);
            break;
        }
        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) &&
            loc && *loc && hop < MAX_REDIRECTS) {
            char *next = resolve_location(&u, loc);
            if (status == 303 || ((status == 301 || status == 302) && strcmp(method, "POST") == 0)) {
                free(method);
                method = xstrdup("GET");
                free(req_body);
                req_body = xstrdup("");
            }
            free(loc);
            free(rb);
            free(cur_url);
            cur_url = next;
            continue;
        }
        resp->status = status;
        resp->body = rb ? rb : xstrdup("");
        resp->len = rl;
        free(loc);
        free(cur_url);
        free(method);
        free(req_body);
        return 0;
    }

    free(cur_url);
    free(method);
    free(req_body);
    if (!resp->error) resp->error = xstrdup("重定向次数过多");
    return -1;
}
