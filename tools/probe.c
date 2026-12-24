/* 设备诊断探针：把 /dev/fb0、/dev/input/event* 与网络连通性打印到 stdout
 * 仅用于 Kindle 真机首轮部署排障，可静态编译进 /mnt/us/newsreader/bin/nr-probe
 */
#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

static void dump_file(const char *path, int max_bytes) {
    FILE *f = fopen(path, "r");
    printf("--- %s ---\n", path);
    if (!f) {
        printf("(open failed: %s)\n", strerror(errno));
        return;
    }
    char buf[512];
    int total = 0;
    while (total < max_bytes && fgets(buf, sizeof(buf), f)) {
        fputs(buf, stdout);
        if (buf[strlen(buf) - 1] != '\n') fputc('\n', stdout);
        total += (int)strlen(buf);
    }
    fclose(f);
}

static void probe_fb(const char *path) {
    printf("=== fb %s ===\n", path);
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        printf("open: %s\n", strerror(errno));
        return;
    }
    struct fb_fix_screeninfo fi;
    struct fb_var_screeninfo vi;
    memset(&fi, 0, sizeof(fi));
    memset(&vi, 0, sizeof(vi));
    if (ioctl(fd, FBIOGET_FSCREENINFO, &fi) == 0) {
        printf("fix: id=%s smem_start=%lx smem_len=%u type=%u type_aux=%u visual=%u line_length=%u\n",
               fi.id, fi.smem_start, fi.smem_len, fi.type, fi.type_aux, fi.visual, fi.line_length);
    } else {
        printf("FBIOGET_FSCREENINFO: %s\n", strerror(errno));
    }
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vi) == 0) {
        printf("var: xres=%u yres=%u xres_virtual=%u yres_virtual=%u xoffset=%u yoffset=%u "
               "bpp=%u grayscale=%u nonstd=%u activate=%u height=%u width=%u rotate=%u\n",
               vi.xres, vi.yres, vi.xres_virtual, vi.yres_virtual, vi.xoffset, vi.yoffset,
               vi.bits_per_pixel, vi.grayscale, vi.nonstd, vi.activate, vi.height, vi.width,
               vi.rotate);
        printf("var.red: off=%u len=%u msb=%u  green: off=%u len=%u msb=%u  blue: off=%u len=%u msb=%u  transp: off=%u len=%u msb=%u\n",
               vi.red.offset, vi.red.length, vi.red.msb_right, vi.green.offset, vi.green.length,
               vi.green.msb_right, vi.blue.offset, vi.blue.length, vi.blue.msb_right,
               vi.transp.offset, vi.transp.length, vi.transp.msb_right);
    } else {
        printf("FBIOGET_VSCREENINFO: %s\n", strerror(errno));
    }
    close(fd);
}

static void probe_input(void) {
    printf("=== input devices ===\n");
    for (int i = 0; i < 16; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        char name[256];
        memset(name, 0, sizeof(name));
        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) < 0) snprintf(name, sizeof(name), "(unknown)");
        printf("%s name=\"%s\"\n", path, name);
        unsigned long evbits = 0;
        if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), &evbits) == 0) {
            printf("  evbits=0x%lx\n", evbits);
        }
        for (int code = 0; code <= ABS_MAX; code++) {
            struct input_absinfo ai;
            memset(&ai, 0, sizeof(ai));
            if (ioctl(fd, EVIOCGABS(code), &ai) == 0 && ai.maximum > ai.minimum) {
                printf("  abs code=%d (%s) value=%d min=%d max=%d fuzz=%d flat=%d res=%d\n", code,
                       code == ABS_X ? "ABS_X" : code == ABS_Y ? "ABS_Y"
                       : code == ABS_MT_POSITION_X ? "ABS_MT_POSITION_X"
                       : code == ABS_MT_POSITION_Y ? "ABS_MT_POSITION_Y"
                       : code == ABS_MT_TRACKING_ID ? "ABS_MT_TRACKING_ID" : "?",
                       ai.value, ai.minimum, ai.maximum, ai.fuzz, ai.flat, ai.resolution);
            }
        }
        unsigned long keybits[(KEY_MAX / (8 * sizeof(unsigned long))) + 2];
        memset(keybits, 0, sizeof(keybits));
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) == 0) {
            static const int wanted[] = {BTN_TOUCH, KEY_LEFT, KEY_RIGHT, KEY_OK, KEY_ENTER, KEY_SELECT,
                                         KEY_BACK, KEY_HOME, KEY_ESC, KEY_UP, KEY_DOWN, KEY_PAGEUP,
                                         KEY_PAGEDOWN, KEY_NEXT, KEY_PREVIOUS, KEY_POWER};
            for (size_t k = 0; k < sizeof(wanted) / sizeof(wanted[0]); k++) {
                int b = wanted[k];
                if (keybits[b / (8 * sizeof(unsigned long))] & (1UL << (b % (8 * sizeof(unsigned long)))))
                    printf("  key=%d supported\n", b);
            }
        }
        close(fd);
    }
    dump_file("/proc/bus/input/devices", 6000);
}

static void probe_net_host(const char *host, int port) {
    char portstr[16];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int rc = getaddrinfo(host, portstr, &hints, &res);
    if (rc != 0 || !res) {
        printf("net %s:%d getaddrinfo failed: %s\n", host, port, gai_strerror(rc));
        return;
    }
    struct sockaddr_in *sin = (struct sockaddr_in *)res->ai_addr;
    char ip[64];
    inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip));
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        printf("net %s:%d socket failed: %s\n", host, port, strerror(errno));
        freeaddrinfo(res);
        return;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    int cr = connect(fd, res->ai_addr, res->ai_addrlen);
    int ok = 0, err = 0;
    if (cr == 0) {
        ok = 1;
    } else if (errno == EINPROGRESS) {
        struct pollfd pfd = {.fd = fd, .events = POLLOUT};
        int pr = poll(&pfd, 1, 4000);
        if (pr > 0) {
            int soerr = 0;
            socklen_t sl = sizeof(soerr);
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
            if (soerr == 0) ok = 1;
            else err = soerr;
        } else {
            err = ETIMEDOUT;
        }
    } else {
        err = errno;
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    printf("net %s:%d ip=%s %s (%ld ms)%s%s\n", host, port, ip, ok ? "OK" : "FAIL", ms,
           ok ? "" : ": ", ok ? "" : strerror(err));
    close(fd);
    freeaddrinfo(res);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== probe start %ld ===\n", (long)time(NULL));
    struct utsname u;
    if (uname(&u) == 0)
        printf("uname: sysname=%s release=%s version=%s machine=%s nodename=%s\n", u.sysname, u.release,
               u.version, u.machine, u.nodename);
    printf("getuid=%d geteuid=%d getgid=%d\n", getuid(), geteuid(), getgid());
    const char *paths[] = {"/lib/ld-linux-armhf.so.3", "/lib/ld-linux.so.3",
                           "/usr/bin/curl", "/usr/bin/wget", "/usr/bin/openssl", "/usr/bin/busybox",
                           "/usr/bin/python3", "/usr/bin/nc", "/mnt/us/koreader/fbink",
                           "/var/tmp/fbink", "/mnt/us/koreader/data/ca-bundle.crt", NULL};
    for (int i = 0; paths[i]; i++) {
        struct stat st;
        if (stat(paths[i], &st) == 0)
            printf("exists: %s size=%ld mode=%o\n", paths[i], (long)st.st_size, (unsigned)st.st_mode & 07777);
        else
            printf("missing: %s\n", paths[i]);
    }
    probe_fb("/dev/fb0");
    probe_fb("/dev/fb1");
    probe_input();
    dump_file("/proc/fb", 500);
    dump_file("/proc/cpuinfo", 1500);
    dump_file("/proc/meminfo", 700);
    dump_file("/sys/class/graphics/fb0/rotate", 100);
    dump_file("/sys/class/graphics/fb0/virtual_size", 100);
    dump_file("/sys/class/graphics/fb0/stride", 100);
    dump_file("/sys/class/graphics/fb0/bits_per_pixel", 100);
    printf("=== network ===\n");
    dump_file("/etc/resolv.conf", 600);
    dump_file("/proc/net/route", 600);
    probe_net_host("r.inews.qq.com", 443);
    probe_net_host("i.news.qq.com", 443);
    probe_net_host("www.toutiao.com", 443);
    probe_net_host("i.snssdk.com", 443);
    printf("=== env ===\n");
    for (char **e = environ; e && *e; e++) printf("%s\n", *e);
    printf("=== probe done ===\n");
    return 0;
}
