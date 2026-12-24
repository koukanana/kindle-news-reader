#include "net.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef USE_LIBCURL
#include <curl/curl.h>
#endif
#if defined(USE_NATIVE_HTTP)
#include "http_native.h"
#endif

#ifndef _WIN32
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

void fetch_resp_free(FetchResp *r) {
    if (!r) return;
    free(r->body);
    free(r->error);
    memset(r, 0, sizeof(*r));
}

#if defined(USE_NATIVE_HTTP)

int net_fetch(void *ctx, const HttpRequest *req, FetchResp *resp) {
    return net_fetch_native(ctx, req, resp);
}

#elif defined(USE_LIBCURL)
typedef struct {
    char *body;
    size_t len;
    size_t cap;
} CurlBuf;

static size_t curl_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    CurlBuf *b = (CurlBuf *)userdata;
    size_t total = size * nmemb;
    if (b->len + total + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 4096;
        while (cap < b->len + total + 1) cap *= 2;
        b->body = xrealloc(b->body, cap);
        b->cap = cap;
    }
    memcpy(b->body + b->len, ptr, total);
    b->len += total;
    b->body[b->len] = '\0';
    return total;
}

int net_fetch(void *ctx, const HttpRequest *req, FetchResp *resp) {
    (void)ctx;
    memset(resp, 0, sizeof(*resp));
    static int inited = 0;
    if (!inited) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        inited = 1;
    }
    CURL *curl = curl_easy_init();
    if (!curl) {
        resp->error = xstrdup("libcurl 初始化失败");
        return -1;
    }
    CurlBuf buf;
    memset(&buf, 0, sizeof(buf));
    struct curl_slist *hdrs = NULL;
    for (int i = 0; i < req->nheaders; i++) hdrs = curl_slist_append(hdrs, req->headers[i]);
    curl_easy_setopt(curl, CURLOPT_URL, req->url);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 25L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
    if (strcmp(req->method, "POST") == 0) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req->body);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)strlen(req->body));
    }
    CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    if (rc == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        free(buf.body);
        resp->error = xstrdup(curl_easy_strerror(rc));
        return -1;
    }
    resp->status = (int)code;
    resp->body = buf.body ? buf.body : xstrdup("");
    resp->len = buf.len;
    return 0;
}

#else /* curl CLI fallback */

static int read_all_fd(int fd, char **out, size_t *out_len) {
    size_t cap = 4096, len = 0;
    char *buf = xmalloc(cap);
    for (;;) {
        if (len + 1024 > cap) {
            cap *= 2;
            buf = xrealloc(buf, cap);
        }
        ssize_t n = read(fd, buf + len, 1024);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        len += (size_t)n;
    }
    buf[len] = '\0';
    *out = buf;
    *out_len = len;
    return 0;
}

int net_fetch(void *ctx, const HttpRequest *req, FetchResp *resp) {
    (void)ctx;
    memset(resp, 0, sizeof(*resp));
    const char *curl = getenv("NEWSREADER_CURL");
    if (!curl || !*curl) curl = "curl";

    int outpipe[2], errpipe[2];
    if (pipe(outpipe) != 0) {
        resp->error = xstrdup("pipe 失败");
        return -1;
    }
    if (pipe(errpipe) != 0) {
        close(outpipe[0]);
        close(outpipe[1]);
        resp->error = xstrdup("pipe 失败");
        return -1;
    }
    /* 组装参数：最多 16 个头 */
    const char *argv[48];
    int argc = 0;
    char max_time[32], conn_time[32];
    snprintf(max_time, sizeof(max_time), "%d", 25);
    snprintf(conn_time, sizeof(conn_time), "%d", 10);
    argv[argc++] = curl;
    argv[argc++] = "-sS";
    argv[argc++] = "-L";
    argv[argc++] = "--max-time";
    argv[argc++] = max_time;
    argv[argc++] = "--connect-timeout";
    argv[argc++] = conn_time;
    argv[argc++] = "-H";
    argv[argc++] = "Expect:";
    for (int i = 0; i < req->nheaders && argc < 36; i++) {
        argv[argc++] = "-H";
        argv[argc++] = req->headers[i];
    }
    if (strcmp(req->method, "POST") == 0) {
        argv[argc++] = "-X";
        argv[argc++] = "POST";
        argv[argc++] = "--data-binary";
        argv[argc++] = req->body;
    }
    argv[argc++] = "-w";
    argv[argc++] = "\n__NR_HTTP_STATUS__:%{http_code}";
    argv[argc++] = req->url;
    argv[argc] = NULL;

    pid_t pid = fork();
    if (pid < 0) {
        close(outpipe[0]);
        close(outpipe[1]);
        close(errpipe[0]);
        close(errpipe[1]);
        resp->error = xstrdup("fork 失败");
        return -1;
    }
    if (pid == 0) {
        dup2(outpipe[1], STDOUT_FILENO);
        dup2(errpipe[1], STDERR_FILENO);
        close(outpipe[0]);
        close(outpipe[1]);
        close(errpipe[0]);
        close(errpipe[1]);
        execvp(curl, (char *const *)argv);
        _exit(127);
    }
    close(outpipe[1]);
    close(errpipe[1]);
    char *out = NULL, *errout = NULL;
    size_t out_len = 0, err_len = 0;
    read_all_fd(outpipe[0], &out, &out_len);
    read_all_fd(errpipe[0], &errout, &err_len);
    close(outpipe[0]);
    close(errpipe[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (out_len > 0 && out) {
        /* 截掉末尾状态标记 */
        const char *marker = "\n__NR_HTTP_STATUS__:";
        char *m = NULL;
        for (char *p = out; (p = strstr(p, marker)) != NULL; p++) m = p;
        if (m) {
            *m = '\0';
            out_len = (size_t)(m - out);
            resp->status = atoi(m + strlen(marker));
        }
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        if (errout && *errout) {
            char *nl = strchr(errout, '\n');
            if (nl) *nl = '\0';
            resp->error = xstrdup(errout);
        } else {
            char buf[64];
            snprintf(buf, sizeof(buf), "curl 退出码 %d", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
            resp->error = xstrdup(buf);
        }
        free(out);
        free(errout);
        return -1;
    }
    free(errout);
    resp->body = out ? out : xstrdup("");
    resp->len = out_len;
    return 0;
}
#endif
