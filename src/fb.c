/* Kindle 显示输出：/dev/fb0 写入 + FBInk CLI 刷新
 *
 * 思路参照 Isword-weread 等原生 Kindle 应用：直接写 Linux framebuffer，
 * 再用 FBInk 请求 eInk 控制器刷新（整屏 GC16+flash；翻页用 DU 快刷，
 * 每 10 次局部快刷插入一次 GC16 清理残影）。没有 FBInk 时仍会写入帧缓冲，
 * 但墨水屏不会立即刷新（首次失败时在 stderr 提示一次）。
 */
#define _POSIX_C_SOURCE 200809L

#include "fb.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

struct FBDev {
    int fd;
    unsigned char *mem;
    size_t mem_len;
    int w, h;
    int bpp;
    int line_len;
    char *fbink; /* NULL 表示运行时从 PATH 找 fbink */
    int warned;
    int partials;
};

static int file_executable(const char *path) { return path && *path && access(path, X_OK) == 0; }

/* 查找 FBInk：显式路径 > 常见安装位置 > 交给 execvp 在 PATH 中找 */
static void locate_fbink(FBDev *fb) {
    const char *env = getenv("NEWSREADER_FBINK");
    if (env && *env) {
        fb->fbink = xstrdup(env);
        return;
    }
    static const char *const cands[] = {
        "/mnt/us/koreader/fbink",
        "/mnt/us/extensions/fbink/bin/fbink",
        "/mnt/us/extensions/FBInk/bin/fbink",
        "/mnt/us/libkh/bin/fbink",
        "/mnt/us/fbink/fbink",
        "/usr/local/bin/fbink",
        "/usr/bin/fbink",
        NULL,
    };
    for (int i = 0; cands[i]; i++) {
        if (file_executable(cands[i])) {
            fb->fbink = xstrdup(cands[i]);
            return;
        }
    }
    fb->fbink = xstrdup("fbink");
}

FBDev *fb_open(const char *dev_path, char **err) {
    if (err) *err = NULL;
    int fd = open(dev_path, O_RDWR);
    if (fd < 0) {
        if (err) {
            char buf[512];
            snprintf(buf, sizeof(buf), "无法打开帧缓冲 %s（%s）", dev_path, strerror(errno));
            *err = xstrdup(buf);
        }
        return NULL;
    }
    struct fb_var_screeninfo vi;
    struct fb_fix_screeninfo fi;
    memset(&vi, 0, sizeof(vi));
    memset(&fi, 0, sizeof(fi));
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vi) != 0 || ioctl(fd, FBIOGET_FSCREENINFO, &fi) != 0) {
        if (err) *err = xstrdup("读取帧缓冲信息失败（FBIOGET_VSCREENINFO）");
        close(fd);
        return NULL;
    }
    if (vi.bits_per_pixel != 8 && vi.bits_per_pixel != 16 && vi.bits_per_pixel != 32) {
        if (err) *err = xstrdup("不支持的帧缓冲色深（仅支持 8/16/32 bpp）");
        close(fd);
        return NULL;
    }
    int line_len = (int)fi.line_length;
    if (line_len <= 0) line_len = (int)((vi.xres * vi.bits_per_pixel + 7) / 8);
    size_t need = (size_t)line_len * (size_t)vi.yres;
    size_t len = fi.smem_len >= need ? (size_t)fi.smem_len : need;
    void *mem = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        if (err) {
            char buf[256];
            snprintf(buf, sizeof(buf), "映射帧缓冲失败（mmap：%s）", strerror(errno));
            *err = xstrdup(buf);
        }
        close(fd);
        return NULL;
    }
    FBDev *fb = xcalloc(1, sizeof(*fb));
    fb->fd = fd;
    fb->mem = (unsigned char *)mem;
    fb->mem_len = len;
    fb->w = (int)vi.xres;
    fb->h = (int)vi.yres;
    fb->bpp = (int)vi.bits_per_pixel;
    fb->line_len = line_len;
    locate_fbink(fb);
    fprintf(stderr, "newsreader: fb %s %dx%d bpp=%d stride=%d smem=%u rotate=%u grayscale=%u fbink=%s\n",
            dev_path, (int)vi.xres, (int)vi.yres, (int)vi.bits_per_pixel, line_len,
            (unsigned)fi.smem_len, (unsigned)vi.rotate, (unsigned)vi.grayscale,
            fb->fbink ? fb->fbink : "(none)");
    return fb;
}

void fb_close(FBDev *fb) {
    if (!fb) return;
    if (fb->mem && fb->mem != MAP_FAILED) munmap(fb->mem, fb->mem_len);
    if (fb->fd >= 0) close(fb->fd);
    free(fb->fbink);
    free(fb);
}

void fb_size(const FBDev *fb, int *w, int *h) {
    if (w) *w = fb ? fb->w : 0;
    if (h) *h = fb ? fb->h : 0;
}

static void fb_copy(FBDev *fb, const Canvas *c) {
    int w = fb->w < c->w ? fb->w : c->w;
    int h = fb->h < c->h ? fb->h : c->h;
    for (int y = 0; y < h; y++) {
        const unsigned char *src = c->px + (size_t)y * (size_t)c->w;
        unsigned char *dst = fb->mem + (size_t)y * (size_t)fb->line_len;
        if (fb->bpp == 8) {
            memcpy(dst, src, (size_t)w);
        } else if (fb->bpp == 16) {
            unsigned short *d = (unsigned short *)dst;
            for (int x = 0; x < w; x++) {
                unsigned int g = src[x];
                d[x] = (unsigned short)(((g >> 3) << 11) | ((g >> 2) << 5) | (g >> 3));
            }
        } else {
            unsigned int *d = (unsigned int *)dst;
            for (int x = 0; x < w; x++) {
                unsigned int g = src[x];
                d[x] = 0xFF000000u | (g << 16) | (g << 8) | g;
            }
        }
    }
}

/* 调用 `fbink -W <mode> [-f] -s` 刷新整屏（不依赖 FBInk 库 ABI，只走 CLI）
 *
 * 波形选择（真机 PW4 验证）：
 * - 翻页等局部变化此前用 DU 无闪刷新，但 FBInk 在 PW4 上 DU 整屏 `-s` 实际不更新画面
 *   （返回 0 但屏幕无变化）。NiLuJe 说明只有 GCn 系列波形会无条件重绘区域内全部像素，
 *   因此默认改用 GC16（不闪，整屏重绘，约 0.4s）；可用环境变量 NEWSREADER_PAGE_MODE
 *   换 GL16（更快）等，NEWSREADER_FULL_MODE 调整换屏刷新波形。
 * - 应用内跳转/翻页/弹层一律不带 -f 黑闪（GC16 整屏重绘即可清残影），避免每次点击黑屏闪屏；
 *   只有启动首帧与待机唤醒（full=1）保留带闪 GC16，用于彻底清掉唤醒白屏/旧残影。
 */
static void fb_refresh(FBDev *fb, const char *mode, int flash) {
    if (!fb->fbink) return;
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        char *argv[8];
        int n = 0;
        argv[n++] = fb->fbink;
        argv[n++] = "-W";
        argv[n++] = (char *)mode;
        if (flash) argv[n++] = "-f";
        argv[n++] = "-s";
        argv[n] = NULL;
        execvp(argv[0], argv);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        if (!fb->warned) {
            fb->warned = 1;
            int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            fprintf(stderr,
                    "newsreader: fbink 刷新失败（%s，退出码 %d，mode=%s）。请确认设备已安装 FBInk（如 KOReader 自带），"
                    "或设置 NEWSREADER_FBINK 指向 fbink 可执行文件\n",
                    fb->fbink ? fb->fbink : "fbink", code, mode);
        }
    }
}

static const char *env_mode(const char *name, const char *def) {
    const char *v = getenv(name);
    return (v && *v) ? v : def;
}

void fb_present(void *ctx, Canvas *c, int full) {
    FBDev *fb = (FBDev *)ctx;
    if (!fb || !c || !c->px) return;
    fb_copy(fb, c);
    if (full) {
        fb->partials = 0;
        fb_refresh(fb, env_mode("NEWSREADER_FULL_MODE", "GC16"), 1);
    } else {
        fb->partials++;
        if (fb->partials % 10 == 0) {
            /* 每 10 次交互做一次不带 -f 的 GC16 整屏重绘，清残影但不黑闪 */
            fb_refresh(fb, "GC16", 0);
        } else {
            fb_refresh(fb, env_mode("NEWSREADER_PAGE_MODE", "GC16"), 0);
        }
    }
}
