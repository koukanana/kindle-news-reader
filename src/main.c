/* 新闻 · 原生 Kindle 应用入口
 *
 * 纯 C 运行在 Kindle 原生 Linux 上（越狱后）：直接写 /dev/fb0 + FBInk 刷新，
 * 直接读 /dev/input/event* 触摸与按键，不依赖 Android/KUAL 框架运行时。
 */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE 1 /* CLOCK_BOOTTIME */

#include "app.h"
#include "fb.h"
#include "input.h"
#include "util.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static void cb_tap(void *ctx, int x, int y) { app_tap((App *)ctx, x, y); }
static void cb_swipe(void *ctx, int x0, int y0, int x1, int y1) {
    app_swipe((App *)ctx, x0, y0, x1, y1);
}
static void cb_key(void *ctx, int key) { app_key((App *)ctx, key); }

typedef struct {
    FBDev *fb;
    const char *shot_dir;
    int frames;
    int shot_max;
} PresentCtx;

#ifndef CLOCK_BOOTTIME
#define CLOCK_BOOTTIME 7 /* 老 libc 头文件没有时用 Linux 通用编号；不支持则 clock_gettime 失败后自动跳过检测 */
#endif

static long long mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + (long long)(ts.tv_nsec / 1000000);
}

/* 含休眠时间的时钟（CLOCK_MONOTONIC 在待机期间暂停，BOOTTIME 继续走） */
static long long boot_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0) return -1;
    return (long long)ts.tv_sec * 1000 + (long long)(ts.tv_nsec / 1000000);
}

/* 呈现钩子：写帧缓冲并刷新；可选把每帧画布存 PNG（NEWSREADER_SHOT_DIR，最多 shot_max 帧）供排障 */
static void cb_present(void *ctx, Canvas *c, int full) {
    PresentCtx *p = (PresentCtx *)ctx;
    long long t0 = mono_ms();
    fb_present(p->fb, c, full);
    long long t1 = mono_ms();
    p->frames++;
    if (p->shot_dir && *p->shot_dir && p->frames <= p->shot_max) {
        char path[768];
        snprintf(path, sizeof(path), "%s/f%02d.png", p->shot_dir, p->frames);
        canvas_write_png(c, path);
    }
    long long t2 = mono_ms();
    fprintf(stderr, "newsreader: frame #%d %dx%d full=%d fb=%lldms png=%lldms\n", p->frames, c->w,
            c->h, full, t1 - t0, t2 - t1);
}

static int has_fonts(const char *dir) {
    if (!dir || !*dir) return 0;
    char p[1024];
    snprintf(p, sizeof(p), "%s/NotoSansSC-Regular.otf", dir);
    return file_exists(p);
}

/* 字体目录：NEWSREADER_FONTS > <应用目录>/fonts/noto > /mnt/us/newsreader/fonts/noto > /mnt/us/fonts/noto */
static char *pick_fonts_dir(const char *argv0) {
    const char *env = getenv("NEWSREADER_FONTS");
    if (env && *env) return xstrdup(env);
    char *cands[10];
    int n = 0;
    if (argv0 && strchr(argv0, '/')) {
        char *d1 = dir_name(argv0);
        char *d2 = dir_name(d1);
        cands[n++] = path_join(d1, "fonts/noto");
        cands[n++] = path_join(d2, "fonts/noto");
        free(d1);
        free(d2);
    }
    const char *appdir = getenv("NEWSREADER_APPDIR");
    if (appdir && *appdir) cands[n++] = path_join(appdir, "fonts/noto");
    cands[n++] = xstrdup("/mnt/us/newsreader/fonts/noto");
    cands[n++] = xstrdup("/mnt/us/fonts/noto");
    char *found = NULL;
    for (int i = 0; i < n; i++) {
        if (!found && has_fonts(cands[i])) found = xstrdup(cands[i]);
        free(cands[i]);
    }
    return found;
}

static char *pick_home(void) {
    const char *env = getenv("NEWSREADER_HOME");
    if (env && *env) return xstrdup(env);
    const char *appdir = getenv("NEWSREADER_APPDIR");
    if (appdir && *appdir) return path_join(appdir, "data");
    return xstrdup("/mnt/us/newsreader/data");
}

int main(int argc, char **argv) {
    (void)argc;
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    signal(SIGPIPE, SIG_IGN);

    char *fonts_dir = pick_fonts_dir(argv[0]);
    if (!fonts_dir || !has_fonts(fonts_dir)) {
        fprintf(stderr,
                "newsreader: 找不到字体（需要 NotoSansSC-Regular.otf 与 NotoSansSC-Bold.otf）。"
                "请把 fonts/noto 放到 /mnt/us/newsreader/fonts/noto，或设置 NEWSREADER_FONTS\n");
        free(fonts_dir);
        return 1;
    }
    char reg[1024], bold[1024];
    snprintf(reg, sizeof(reg), "%s/NotoSansSC-Regular.otf", fonts_dir);
    snprintf(bold, sizeof(bold), "%s/NotoSansSC-Bold.otf", fonts_dir);
    Font *font = font_load(reg, bold);
    if (!font_ready(font)) {
        fprintf(stderr, "newsreader: 字体加载失败：%s\n", reg);
        font_free(font);
        free(fonts_dir);
        return 1;
    }

    const char *fbdev = getenv("NEWSREADER_FB_DEV");
    if (!fbdev || !*fbdev) fbdev = "/dev/fb0";
    char *err = NULL;
    FBDev *fb = fb_open(fbdev, &err);
    if (!fb) {
        fprintf(stderr, "newsreader: 帧缓冲打开失败：%s\n", err ? err : fbdev);
        free(err);
        font_free(font);
        free(fonts_dir);
        return 1;
    }
    int w = 0, h = 0;
    fb_size(fb, &w, &h);

    Input *input = input_open(w, h, &err);
    if (!input) {
        fprintf(stderr, "newsreader: 输入设备打开失败：%s\n", err ? err : "未知错误");
        free(err);
        fb_close(fb);
        font_free(font);
        free(fonts_dir);
        return 1;
    }

    char *home = pick_home();
    mkdir_p(home);
    fprintf(stderr, "newsreader: 启动 %dx%d home=%s fonts=%s\n", w, h, home, fonts_dir);

    PresentCtx pctx;
    memset(&pctx, 0, sizeof(pctx));
    pctx.fb = fb;
    pctx.shot_dir = getenv("NEWSREADER_SHOT_DIR");
    pctx.shot_max = 40;
    const char *smax = getenv("NEWSREADER_SHOT_MAX");
    if (smax && atoi(smax) > 0) pctx.shot_max = atoi(smax);
    if (pctx.shot_dir && *pctx.shot_dir) mkdir_p(pctx.shot_dir);
    DisplayHooks hooks;
    hooks.present = cb_present;
    hooks.ctx = &pctx;
    App app;
    app_init(&app, w, h, font, home, net_fetch, NULL, hooks);
    app_start(&app);

    /* 主循环：最多 500ms 醒来一次，比较 BOOTTIME 与 MONOTONIC 差值判断是否经历待机唤醒。
     * 休眠期间 MONOTONIC 停走而 BOOTTIME 继续，两者差值突然变大（> 2s）即为从待机恢复。 */
    long long prev_boot = boot_ms();
    long long prev_mono = mono_ms();
    if (prev_boot < 0) fprintf(stderr, "newsreader: CLOCK_BOOTTIME 不可用，待机唤醒检测关闭\n");
    while (!app.quit && !g_stop) {
        int rc = input_poll(input, 500, &app, cb_tap, cb_swipe, cb_key);
        if (rc < 0) {
            fprintf(stderr, "newsreader: 读取输入失败，退出\n");
            break;
        }
        long long nb = boot_ms();
        long long nm = mono_ms();
        if (prev_boot > 0 && nb > 0) {
            long long db = nb - prev_boot;
            long long dm = nm - prev_mono;
            if (db - dm > 2000) {
                fprintf(stderr, "newsreader: 检测到待机唤醒（休眠约 %lld ms），回到书架并整屏刷新\n",
                        db - dm);
                app_on_resume(&app);
            }
        }
        prev_boot = nb;
        prev_mono = nm;
    }
    fprintf(stderr, "newsreader: 退出\n");

    app_free(&app);
    free(home);
    free(fonts_dir);
    input_close(input);
    fb_close(fb);
    font_free(font);
    return 0;
}
