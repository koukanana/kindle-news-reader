/* 新闻 · 原生 Kindle 应用入口
 *
 * 纯 C 运行在 Kindle 原生 Linux 上（越狱后）：直接写 /dev/fb0 + FBInk 刷新，
 * 直接读 /dev/input/event* 触摸与按键，不依赖 Android/KUAL 框架运行时。
 */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE 1   /* CLOCK_BOOTTIME（Linux/musl） */
#define _DARWIN_C_SOURCE 1  /* macOS 宿主机 syntax-check 时暴露 flock 常量 */

#include "app.h"
#include "fb.h"
#include "input.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif

static volatile sig_atomic_t g_stop = 0;
static long long g_t_start = 0;
static int g_lock_fd = -1;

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

/* 统一读取时钟毫秒值。Linux 上强制走 clock_gettime 系统调用，绕开 vDSO：
 * PW4（内核 4.1）的 vDSO CLOCK_BOOTTIME 会周期性跳变约 4295ms（2^32 ns 量级），
 * 曾被误判为"待机唤醒"，导致浏览目录时不断闪回书架并整屏闪刷。 */
static long long clock_ms(clockid_t clk) {
    struct timespec ts;
#if defined(__linux__) && defined(SYS_clock_gettime)
    if (syscall(SYS_clock_gettime, (long)clk, &ts) != 0) return -1;
#else
    if (clock_gettime(clk, &ts) != 0) return -1;
#endif
    return (long long)ts.tv_sec * 1000 + (long long)(ts.tv_nsec / 1000000);
}

static long long mono_ms(void) {
    long long t = clock_ms(CLOCK_MONOTONIC);
    return t < 0 ? 0 : t;
}

/* 含休眠时间的时钟（CLOCK_MONOTONIC 在待机期间暂停，BOOTTIME 继续走） */
static long long boot_ms(void) { return clock_ms(CLOCK_BOOTTIME); }

/* 单实例锁：避免两次点按/并发启动出现两个进程同时读触摸、画同一块屏，
 * 也避免旧进程还在退出收尾时新进程抢屏。锁文件优先放 /tmp（tmpfs 支持 flock，
 * 重启自动清理），失败再退回数据目录；文件系统不支持 flock 时放行不阻塞启动。
 * 返回 0 = 可以启动，1 = 已有实例在运行。 */
static int instance_lock(const char *home) {
    int fd = open("/tmp/newsreader.lock", O_RDWR | O_CREAT, 0644);
    if (fd < 0 && home && *home) {
        char p[1024];
        snprintf(p, sizeof(p), "%s/lock", home);
        fd = open(p, O_RDWR | O_CREAT, 0644);
    }
    if (fd < 0) return 0;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        int e = errno;
        close(fd);
        return (e == EWOULDBLOCK || e == EAGAIN) ? 1 : 0;
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    g_lock_fd = fd; /* 保持打开直到进程退出，锁由内核自动释放 */
    return 0;
}

/* 登记当前 pid：正常退出时自己清理，下次启动不会再见到过期 pid 去误判旧实例 */
static void pid_write(const char *home) {
    char p[1024];
    snprintf(p, sizeof(p), "%s/pid", home);
    FILE *f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "%ld\n", (long)getpid());
    fclose(f);
}

/* 仅当 pid 文件记录的仍是本进程时才删除，避免误删后来者的登记 */
static void pid_clear(const char *home) {
    char p[1024], buf[64];
    snprintf(p, sizeof(p), "%s/pid", home);
    FILE *f = fopen(p, "r");
    if (!f) return;
    char *r = fgets(buf, sizeof(buf), f);
    fclose(f);
    if (!r) return;
    char *end = NULL;
    long v = strtol(buf, &end, 10);
    if (end != buf && v == (long)getpid()) unlink(p);
}

/* 呈现钩子：写帧缓冲并刷新；可选把每帧画布存 PNG（NEWSREADER_SHOT_DIR，最多 shot_max 帧）供排障 */
static void cb_present(void *ctx, Canvas *c, int full) {
    PresentCtx *p = (PresentCtx *)ctx;
    long long t0 = mono_ms();
    fb_present(p->fb, c, full);
    long long t1 = mono_ms();
    p->frames++;
    if (p->frames == 1 && g_t_start > 0) {
        fprintf(stderr, "newsreader: 首帧完成，启动耗时 %lld ms（含首帧绘制与刷新）\n",
                mono_ms() - g_t_start);
    }
    if (p->shot_dir && *p->shot_dir && p->frames <= p->shot_max) {
        char path[768];
        snprintf(path, sizeof(path), "%s/f%02d.png", p->shot_dir, p->frames);
        canvas_write_png(c, path);
    }
    long long t2 = mono_ms();
    fprintf(stderr, "newsreader: frame #%d %dx%d full=%d fb=%lldms png=%lldms\n", p->frames, c->w,
            c->h, full, t1 - t0, t2 - t1);
}

/* 局部刷新钩子（加载遮罩，v1.1.12）：只刷新 (x,y,w,h) 一块区域；帧日志记 partial=x,y,w,h 便于真机核对 */
static void cb_present_partial(void *ctx, Canvas *c, int x, int y, int w, int h) {
    PresentCtx *p = (PresentCtx *)ctx;
    long long t0 = mono_ms();
    fb_present_region(p->fb, c, x, y, w, h);
    long long t1 = mono_ms();
    p->frames++;
    if (p->shot_dir && *p->shot_dir && p->frames <= p->shot_max) {
        char path[768];
        snprintf(path, sizeof(path), "%s/f%02d.png", p->shot_dir, p->frames);
        canvas_write_png(c, path);
    }
    fprintf(stderr, "newsreader: frame #%d %dx%d partial=%d,%d,%d,%d fb=%lldms\n", p->frames, c->w,
            c->h, x, y, w, h, t1 - t0);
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
    g_t_start = mono_ms();

    /* 信号处理不设 SA_RESTART：poll 会被立刻打断，收到 SIGTERM 时快速退出，升级重启不用干等超时 */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    char *home = pick_home();
    if (home && *home) mkdir_p(home);
    if (instance_lock(home)) {
        fprintf(stderr, "newsreader: 已有实例在运行，忽略本次启动（pid=%ld）\n", (long)getpid());
        free(home);
        return 0;
    }
    if (home && *home) pid_write(home);

    int rc = 1;
    char *fonts_dir = NULL;
    Font *font = NULL;
    FBDev *fb = NULL;
    Input *input = NULL;
    App app;
    memset(&app, 0, sizeof(app));
    int app_inited = 0;

    fonts_dir = pick_fonts_dir(argv[0]);
    if (!fonts_dir || !has_fonts(fonts_dir)) {
        fprintf(stderr,
                "newsreader: 找不到字体（需要 NotoSansSC-Regular.otf 与 NotoSansSC-Bold.otf）。"
                "请把 fonts/noto 放到 /mnt/us/newsreader/fonts/noto，或设置 NEWSREADER_FONTS\n");
        goto done;
    }
    char reg[1024], bold[1024];
    snprintf(reg, sizeof(reg), "%s/NotoSansSC-Regular.otf", fonts_dir);
    snprintf(bold, sizeof(bold), "%s/NotoSansSC-Bold.otf", fonts_dir);
    font = font_load(reg, bold);
    if (!font_ready(font)) {
        fprintf(stderr, "newsreader: 字体加载失败：%s\n", reg);
        goto done;
    }

    const char *fbdev = getenv("NEWSREADER_FB_DEV");
    if (!fbdev || !*fbdev) fbdev = "/dev/fb0";
    char *err = NULL;
    fb = fb_open(fbdev, &err);
    if (!fb) {
        fprintf(stderr, "newsreader: 帧缓冲打开失败：%s\n", err ? err : fbdev);
        free(err);
        goto done;
    }
    int w = 0, h = 0;
    fb_size(fb, &w, &h);

    input = input_open(w, h, &err);
    if (!input) {
        fprintf(stderr, "newsreader: 输入设备打开失败：%s\n", err ? err : "未知错误");
        free(err);
        goto done;
    }

    fprintf(stderr, "newsreader: 启动 %dx%d pid=%ld home=%s fonts=%s\n", w, h, (long)getpid(),
            home ? home : "(null)", fonts_dir);
    {
        time_t now = time(NULL);
        struct tm lt, gt;
        memset(&lt, 0, sizeof(lt));
        memset(&gt, 0, sizeof(gt));
        localtime_r(&now, &lt);
        gmtime_r(&now, &gt);
        const char *tz = getenv("TZ");
        fprintf(stderr, "newsreader: 时区 TZ=%s 本机 %02d:%02d UTC %02d:%02d\n",
                tz && *tz ? tz : "(未设置)", lt.tm_hour, lt.tm_min, gt.tm_hour, gt.tm_min);
    }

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
    hooks.present_partial = cb_present_partial;
    hooks.ctx = &pctx;
    app_init(&app, w, h, font, home, net_fetch, NULL, hooks);
    app_inited = 1;
    app_start(&app);

    /* 主循环：最多 500ms 醒来一次，比较 BOOTTIME 与 MONOTONIC 差值判断是否经历待机唤醒。
     * 休眠期间 MONOTONIC 停走而 BOOTTIME 继续，两者差值突然变大（> 2s）即为从待机恢复。 */
    long long prev_boot = boot_ms();
    long long prev_mono = mono_ms();
    long long prev_real = clock_ms(CLOCK_REALTIME);
    /* PW4 内核 vDSO 跳变会周期性触发 sb>2000（已由 wake_from_suspend 忽略），
     * 同类日志 60 秒内最多记一行，避免每个轮询周期都写一次 run.log（v1.1.12） */
    long long last_skip_log = 0;
    if (prev_boot < 0) fprintf(stderr, "newsreader: CLOCK_BOOTTIME 不可用，待机唤醒检测关闭\n");
    while (!app.quit && !g_stop) {
        int prc = input_poll(input, 500, &app, cb_tap, cb_swipe, cb_key);
        if (prc < 0) {
            fprintf(stderr, "newsreader: 读取输入失败，退出\n");
            break;
        }
        long long nb = boot_ms();
        long long nm = mono_ms();
        long long nr = clock_ms(CLOCK_REALTIME);
        if (prev_boot > 0 && nb > 0) {
            long long db = nb - prev_boot;
            long long dm = nm - prev_mono;
            /* realtime 不可用时退化按 boottime 与 monotonic 一致处理 */
            long long dr = (prev_real > 0 && nr > 0) ? nr - prev_real : dm + (db - dm);
            long long sb = db - dm, sr = dr - dm;
            if (wake_from_suspend(db, dm, dr)) {
                fprintf(stderr,
                        "newsreader: 检测到待机唤醒（休眠约 %lld ms，realtime 约 %lld ms），回到书架并整屏刷新\n",
                        sb, sr);
                app_on_resume(&app);
            } else if (sb > 2000) {
                if (last_skip_log == 0 || nm - last_skip_log >= 60000) {
                    fprintf(stderr,
                            "newsreader: 忽略可疑时钟跳变（boottime +%lld ms，realtime +%lld ms；同类 60 秒内不再重复记录）\n",
                            sb, sr);
                    last_skip_log = nm;
                }
            }
        }
        prev_boot = nb;
        prev_mono = nm;
        prev_real = nr;
        app_tick(&app);
    }
    fprintf(stderr, "newsreader: 退出 pid=%ld\n", (long)getpid());
    rc = 0;

done:
    if (app_inited) app_free(&app);
    if (input) input_close(input);
    if (fb) fb_close(fb);
    if (font) font_free(font);
    free(fonts_dir);
    if (home) {
        pid_clear(home);
        free(home);
    }
    if (g_lock_fd >= 0) close(g_lock_fd);
    return rc;
}
