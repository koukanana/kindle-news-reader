/* Kindle 输入：evdev 触摸屏与实体按键
 *
 * 触摸：同时兼容单点（ABS_X/ABS_Y + BTN_TOUCH）与多点协议 B
 * （ABS_MT_POSITION_X/Y + ABS_MT_TRACKING_ID）；按下到抬起位移 < 40px 视为点按，
 * 水平位移 ≥ 60px 视为滑动翻页。
 * 按键：左右 / OK / 返回（BACK、ESC、HOME）映射为 APP_KEY_*。
 * 可选环境变量：NEWSREADER_TOUCH_SWAP=1 交换 X/Y（面板方向不同时用），
 * NEWSREADER_TOUCH_INV_X=1 / NEWSREADER_TOUCH_INV_Y=1 反转坐标轴。
 */
#define _POSIX_C_SOURCE 200809L

#include "input.h"
#include "app.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define MAX_DEVS 24

typedef struct {
    int fd;
    int is_touch;
    int min_x, max_x, min_y, max_y;
    /* 原始坐标 */
    int raw_x, raw_y, have_pos;
    /* 触摸状态机 */
    int down, prev_down;
    int cur_x, cur_y;
    int start_x, start_y;
    long long start_ms;
} Dev;

struct Input {
    Dev devs[MAX_DEVS];
    int ndev;
    int w, h;
    int swap, inv_x, inv_y;
};

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static int test_bit(const unsigned long *bits, int bit) {
    return (int)((bits[bit / (int)(8 * sizeof(unsigned long))] >>
                  (bit % (int)(8 * sizeof(unsigned long)))) &
                 1UL);
}

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int scale_axis(int v, int lo, int hi, int size) {
    if (hi <= lo || size <= 1) return 0;
    long long r = (long long)(v - lo) * (long long)(size - 1) / (long long)(hi - lo);
    if (r < 0) r = 0;
    if (r > size - 1) r = size - 1;
    return (int)r;
}

static int map_key(int code) {
    switch (code) {
        case KEY_LEFT:
        case KEY_PREVIOUS:
        case KEY_PAGEUP:
            return APP_KEY_LEFT;
        case KEY_RIGHT:
        case KEY_NEXT:
        case KEY_PAGEDOWN:
            return APP_KEY_RIGHT;
        case KEY_OK:
        case KEY_ENTER:
        case KEY_SELECT:
            return APP_KEY_OK;
        case KEY_BACK:
        case KEY_ESC:
        case KEY_HOME:
            return APP_KEY_BACK;
        default:
            return -1;
    }
}

static void read_abs_range(int fd, int code, int *lo, int *hi) {
    struct input_absinfo ai;
    memset(&ai, 0, sizeof(ai));
    if (ioctl(fd, EVIOCGABS(code), &ai) == 0 && ai.maximum > ai.minimum) {
        *lo = ai.minimum;
        *hi = ai.maximum;
    }
}

static int device_is_touch(int fd, const unsigned long *evbits) {
    if (!test_bit(evbits, EV_ABS)) return 0;
    unsigned long absbits[(ABS_MAX / (8 * sizeof(unsigned long))) + 2];
    memset(absbits, 0, sizeof(absbits));
    if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits) < 0) return 0;
    if (test_bit(absbits, ABS_X) && test_bit(absbits, ABS_Y)) return 1;
    if (test_bit(absbits, ABS_MT_POSITION_X) && test_bit(absbits, ABS_MT_POSITION_Y)) return 1;
    return 0;
}

static int device_has_keys(int fd, const unsigned long *evbits) {
    if (!test_bit(evbits, EV_KEY)) return 0;
    unsigned long keybits[(KEY_MAX / (8 * sizeof(unsigned long))) + 2];
    memset(keybits, 0, sizeof(keybits));
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) < 0) return 0;
    static const int wanted[] = {KEY_LEFT,  KEY_RIGHT,   KEY_OK,       KEY_ENTER, KEY_SELECT,
                                 KEY_BACK,  KEY_HOME,    KEY_NEXT,     KEY_PREVIOUS,
                                 KEY_PAGEUP, KEY_PAGEDOWN, KEY_ESC};
    for (size_t i = 0; i < sizeof(wanted) / sizeof(wanted[0]); i++) {
        if (test_bit(keybits, wanted[i])) return 1;
    }
    return 0;
}

static int env_flag(const char *name) {
    const char *v = getenv(name);
    return v && *v && strcmp(v, "0") != 0;
}

Input *input_open(int screen_w, int screen_h, char **err) {
    if (err) *err = NULL;
    Input *in = xcalloc(1, sizeof(*in));
    in->w = screen_w > 0 ? screen_w : 600;
    in->h = screen_h > 0 ? screen_h : 800;
    in->swap = env_flag("NEWSREADER_TOUCH_SWAP");
    in->inv_x = env_flag("NEWSREADER_TOUCH_INV_X");
    in->inv_y = env_flag("NEWSREADER_TOUCH_INV_Y");

    for (int i = 0; i < 32 && in->ndev < MAX_DEVS; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        unsigned long evbits[(EV_MAX / (8 * sizeof(unsigned long))) + 2];
        memset(evbits, 0, sizeof(evbits));
        if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits) < 0) {
            close(fd);
            continue;
        }
        int is_touch = device_is_touch(fd, evbits);
        int has_keys = device_has_keys(fd, evbits);
        if (!is_touch && !has_keys) {
            close(fd);
            continue;
        }
        Dev *d = &in->devs[in->ndev];
        memset(d, 0, sizeof(*d));
        d->fd = fd;
        d->is_touch = is_touch;
        if (is_touch) {
            d->min_x = 0;
            d->max_x = in->w - 1;
            d->min_y = 0;
            d->max_y = in->h - 1;
            read_abs_range(fd, ABS_X, &d->min_x, &d->max_x);
            read_abs_range(fd, ABS_Y, &d->min_y, &d->max_y);
            if (d->max_x <= d->min_x) read_abs_range(fd, ABS_MT_POSITION_X, &d->min_x, &d->max_x);
            if (d->max_y <= d->min_y) read_abs_range(fd, ABS_MT_POSITION_Y, &d->min_y, &d->max_y);
            d->raw_x = d->min_x;
            d->raw_y = d->min_y;
        }
        char nm[128];
        memset(nm, 0, sizeof(nm));
        if (ioctl(fd, EVIOCGNAME(sizeof(nm) - 1), nm) < 0) snprintf(nm, sizeof(nm), "(unknown)");
        fprintf(stderr, "newsreader: input %s name=\"%s\" touch=%d keys=%d x=[%d..%d] y=[%d..%d]\n",
                path, nm, is_touch, has_keys, d->min_x, d->max_x, d->min_y, d->max_y);
        in->ndev++;
    }
    if (in->ndev == 0) {
        if (err) *err = xstrdup("未找到可用的触摸屏或按键设备（/dev/input/event*）");
        free(in);
        return NULL;
    }
    return in;
}

void input_close(Input *in) {
    if (!in) return;
    for (int i = 0; i < in->ndev; i++) {
        if (in->devs[i].fd >= 0) close(in->devs[i].fd);
    }
    free(in);
}

static void touch_pos(const Input *in, const Dev *d, int *px, int *py) {
    int x, y;
    if (in->swap) {
        x = scale_axis(d->raw_y, d->min_y, d->max_y, in->w);
        y = scale_axis(d->raw_x, d->min_x, d->max_x, in->h);
    } else {
        x = scale_axis(d->raw_x, d->min_x, d->max_x, in->w);
        y = scale_axis(d->raw_y, d->min_y, d->max_y, in->h);
    }
    if (in->inv_x) x = in->w - 1 - x;
    if (in->inv_y) y = in->h - 1 - y;
    *px = clamp_int(x, 0, in->w - 1);
    *py = clamp_int(y, 0, in->h - 1);
}

/* 处理一次 SYN_REPORT 后的触摸状态迁移；返回派发的动作数 */
static int touch_sync(const Input *in, Dev *d, void *ctx, InputTapFn on_tap,
                      InputSwipeFn on_swipe) {
    int x = 0, y = 0;
    touch_pos(in, d, &x, &y);
    int actions = 0;
    if (d->down && !d->prev_down) {
        d->start_x = x;
        d->start_y = y;
        d->cur_x = x;
        d->cur_y = y;
        d->start_ms = now_ms();
    } else if (d->down && d->prev_down) {
        d->cur_x = x;
        d->cur_y = y;
    } else if (!d->down && d->prev_down) {
        long long dt = now_ms() - d->start_ms;
        int dx = d->cur_x - d->start_x;
        int dy = d->cur_y - d->start_y;
        int adx = dx < 0 ? -dx : dx;
        int ady = dy < 0 ? -dy : dy;
        if (dt <= 800 && adx < 40 && ady < 40) {
            if (on_tap) on_tap(ctx, d->cur_x, d->cur_y);
            actions++;
        } else if (adx >= 60 && adx > ady) {
            if (on_swipe) on_swipe(ctx, d->start_x, d->start_y, d->cur_x, d->cur_y);
            actions++;
        }
    }
    d->prev_down = d->down;
    return actions;
}

static int handle_event(const Input *in, Dev *d, const struct input_event *ev, void *ctx,
                        InputTapFn on_tap, InputSwipeFn on_swipe, InputKeyFn on_key) {
    if (ev->type == EV_ABS) {
        switch (ev->code) {
            case ABS_X:
            case ABS_MT_POSITION_X:
                d->raw_x = ev->value;
                d->have_pos = 1;
                break;
            case ABS_Y:
            case ABS_MT_POSITION_Y:
                d->raw_y = ev->value;
                d->have_pos = 1;
                break;
            case ABS_MT_TRACKING_ID:
                d->down = ev->value >= 0 ? 1 : 0;
                break;
            default:
                break;
        }
        return 0;
    }
    if (ev->type == EV_KEY) {
        if (ev->code == BTN_TOUCH) {
            if (d->is_touch) d->down = ev->value != 0;
            return 0;
        }
        if (d->is_touch) return 0; /* 忽略 BTN_TOOL_FINGER 等触摸附加键 */
        if (ev->value == 1) {
            int k = map_key(ev->code);
            if (k >= 0) {
                if (on_key) on_key(ctx, k);
                return 1;
            }
        }
        return 0;
    }
    if (ev->type == EV_SYN && ev->code == SYN_REPORT) {
        if (d->is_touch && d->have_pos) return touch_sync(in, d, ctx, on_tap, on_swipe);
    }
    return 0;
}

int input_poll(Input *in, int timeout_ms, void *ctx, InputTapFn on_tap, InputSwipeFn on_swipe,
               InputKeyFn on_key) {
    if (!in || in->ndev <= 0) return 0;
    struct pollfd pfds[MAX_DEVS];
    for (int i = 0; i < in->ndev; i++) {
        pfds[i].fd = in->devs[i].fd;
        pfds[i].events = POLLIN;
        pfds[i].revents = 0;
    }
    int rc = poll(pfds, (nfds_t)in->ndev, timeout_ms);
    if (rc < 0) {
        if (errno == EINTR) return 0;
        return -1;
    }
    if (rc == 0) return 0;
    int actions = 0;
    for (int i = 0; i < in->ndev; i++) {
        if (!(pfds[i].revents & (POLLIN | POLLERR | POLLHUP))) continue;
        Dev *d = &in->devs[i];
        for (;;) {
            struct input_event evs[64];
            ssize_t bytes = read(d->fd, evs, sizeof(evs));
            if (bytes < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (bytes == 0) break;
            ssize_t cnt = bytes / (ssize_t)sizeof(struct input_event);
            for (ssize_t k = 0; k < cnt; k++) {
                actions += handle_event(in, d, &evs[k], ctx, on_tap, on_swipe, on_key);
            }
            if ((size_t)bytes < sizeof(evs)) break;
        }
    }
    return actions;
}
