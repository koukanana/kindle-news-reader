#include "canvas.h"
#include "util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int canvas_init(Canvas *c, int w, int h) {
    c->w = w;
    c->h = h;
    c->px = xmalloc((size_t)w * (size_t)h);
    memset(c->px, 255, (size_t)w * (size_t)h);
    return 0;
}

void canvas_free(Canvas *c) {
    free(c->px);
    c->px = NULL;
    c->w = c->h = 0;
}

void canvas_clear(Canvas *c, int gray) {
    if (!c || !c->px) return;
    memset(c->px, (unsigned char)gray, (size_t)c->w * (size_t)c->h);
}

void canvas_rect(Canvas *c, int x, int y, int w, int h, int gray) {
    if (!c || !c->px || w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > c->w ? c->w : x + w;
    int y1 = y + h > c->h ? c->h : y + h;
    if (x1 <= x0 || y1 <= y0) return;
    unsigned char g = (unsigned char)gray;
    for (int yy = y0; yy < y1; yy++) memset(c->px + (size_t)yy * c->w + x0, g, (size_t)(x1 - x0));
}

/* 圆角矩形在相对行 yy 处的水平内缩量（像素） */
static int rr_inset(int yy, int h, int r) {
    if (r <= 0) return 0;
    if (yy < r) {
        double dy = (double)(r - yy) - 0.5;
        double dx = (double)r - sqrt((double)r * r - dy * dy);
        return (int)ceil(dx);
    }
    if (yy >= h - r) {
        double dy = (double)(yy - (h - r)) + 0.5;
        double dx = (double)r - sqrt((double)r * r - dy * dy);
        return (int)ceil(dx);
    }
    return 0;
}

void canvas_round_rect(Canvas *c, int x, int y, int w, int h, int r, int gray) {
    if (!c || !c->px || w <= 0 || h <= 0) return;
    if (r <= 0) {
        canvas_rect(c, x, y, w, h, gray);
        return;
    }
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (int yy = 0; yy < h; yy++) {
        int py = y + yy;
        if (py < 0 || py >= c->h) continue;
        int inset = rr_inset(yy, h, r);
        int x0 = x + inset, x1 = x + w - inset;
        if (x0 < 0) x0 = 0;
        if (x1 > c->w) x1 = c->w;
        if (x1 > x0) memset(c->px + (size_t)py * c->w + x0, (unsigned char)gray, (size_t)(x1 - x0));
    }
}

/* 圆角矩形边框（只画描边、不填充内部）：厚度 t 像素，r 为外圆角半径 */
void canvas_round_frame(Canvas *c, int x, int y, int w, int h, int r, int t, int gray) {
    if (!c || !c->px || w <= 0 || h <= 0 || t <= 0) return;
    if (t * 2 >= w || t * 2 >= h) {
        canvas_round_rect(c, x, y, w, h, r, gray);
        return;
    }
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int ir = r - t;
    if (ir < 0) ir = 0;
    int ih = h - 2 * t;
    unsigned char g = (unsigned char)gray;
    for (int yy = 0; yy < h; yy++) {
        int py = y + yy;
        if (py < 0 || py >= c->h) continue;
        int oi = rr_inset(yy, h, r);
        int oL = x + oi, oR = x + w - oi; /* 外轮廓 [oL, oR) */
        unsigned char *row = c->px + (size_t)py * c->w;
        if (yy < t || yy >= h - t) {
            int x0 = oL < 0 ? 0 : oL, x1 = oR > c->w ? c->w : oR;
            if (x1 > x0) memset(row + x0, g, (size_t)(x1 - x0));
            continue;
        }
        int ii = rr_inset(yy - t, ih, ir);
        int iL = x + t + ii, iR = x + w - t - ii; /* 内轮廓 [iL, iR) */
        int lx0 = oL < 0 ? 0 : oL, lx1 = iL > c->w ? c->w : iL;
        if (lx1 > lx0) memset(row + lx0, g, (size_t)(lx1 - lx0));
        int rx0 = iR < 0 ? 0 : iR, rx1 = oR > c->w ? c->w : oR;
        if (rx1 > rx0) memset(row + rx0, g, (size_t)(rx1 - rx0));
    }
}

void canvas_frame(Canvas *c, int x, int y, int w, int h, int gray) {
    canvas_hline(c, x, x + w - 1, y, gray);
    canvas_hline(c, x, x + w - 1, y + h - 1, gray);
    canvas_vline(c, x, y, y + h - 1, gray);
    canvas_vline(c, x + w - 1, y, y + h - 1, gray);
}

void canvas_hline(Canvas *c, int x0, int x1, int y, int gray) {
    if (y < 0 || y >= c->h) return;
    if (x0 > x1) {
        int t = x0;
        x0 = x1;
        x1 = t;
    }
    if (x0 < 0) x0 = 0;
    if (x1 >= c->w) x1 = c->w - 1;
    if (x1 < x0) return;
    memset(c->px + (size_t)y * c->w + x0, (unsigned char)gray, (size_t)(x1 - x0 + 1));
}

void canvas_vline(Canvas *c, int x, int y0, int y1, int gray) {
    if (x < 0 || x >= c->w) return;
    if (y0 > y1) {
        int t = y0;
        y0 = y1;
        y1 = t;
    }
    if (y0 < 0) y0 = 0;
    if (y1 >= c->h) y1 = c->h - 1;
    for (int y = y0; y <= y1; y++) c->px[(size_t)y * c->w + x] = (unsigned char)gray;
}

void canvas_blit_alpha(Canvas *c, int x, int y, int w, int h, const unsigned char *alpha, int gray) {
    if (!c || !c->px || !alpha) return;
    for (int yy = 0; yy < h; yy++) {
        int py = y + yy;
        if (py < 0 || py >= c->h) continue;
        const unsigned char *row = alpha + (size_t)yy * w;
        unsigned char *dst = c->px + (size_t)py * c->w;
        for (int xx = 0; xx < w; xx++) {
            int px = x + xx;
            if (px < 0 || px >= c->w) continue;
            int a = row[xx];
            if (!a) continue;
            int old = dst[px];
            dst[px] = (unsigned char)((old * (255 - a) + gray * a) / 255);
        }
    }
}

/* ------------------------------------------------------------------ */
/* PNG（不压缩 deflate 存储块）                                           */
/* ------------------------------------------------------------------ */

static unsigned long crc_table[256];
static int crc_ready = 0;

static void crc_init(void) {
    for (unsigned long n = 0; n < 256; n++) {
        unsigned long c = n;
        for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320UL ^ (c >> 1)) : (c >> 1);
        crc_table[n] = c;
    }
    crc_ready = 1;
}

static unsigned long crc32_buf(const unsigned char *buf, size_t len) {
    if (!crc_ready) crc_init();
    unsigned long c = 0xFFFFFFFFUL;
    for (size_t i = 0; i < len; i++) c = crc_table[(c ^ buf[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFUL;
}

static unsigned long adler32_buf(const unsigned char *buf, size_t len) {
    unsigned long a = 1, b = 0;
    for (size_t i = 0; i < len; i++) {
        a = (a + buf[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

static void put_be32(Buf *b, unsigned long v) {
    buf_putc(b, (char)((v >> 24) & 0xFF));
    buf_putc(b, (char)((v >> 16) & 0xFF));
    buf_putc(b, (char)((v >> 8) & 0xFF));
    buf_putc(b, (char)(v & 0xFF));
}

static void png_chunk(FILE *f, const char *type, const unsigned char *data, size_t len) {
    unsigned char hdr[4];
    hdr[0] = (unsigned char)(len >> 24);
    hdr[1] = (unsigned char)(len >> 16);
    hdr[2] = (unsigned char)(len >> 8);
    hdr[3] = (unsigned char)(len);
    fwrite(hdr, 1, 4, f);
    fwrite(type, 1, 4, f);
    if (len) fwrite(data, 1, len, f);
    Buf crcbuf;
    buf_init(&crcbuf);
    buf_putn(&crcbuf, type, 4);
    if (len) buf_putn(&crcbuf, (const char *)data, len);
    unsigned long crc = crc32_buf((const unsigned char *)crcbuf.s, crcbuf.len);
    buf_free(&crcbuf);
    unsigned char cb[4] = {(unsigned char)(crc >> 24), (unsigned char)(crc >> 16),
                           (unsigned char)(crc >> 8), (unsigned char)crc};
    fwrite(cb, 1, 4, f);
}

int canvas_write_png(const Canvas *c, const char *path) {
    if (!c || !c->px) return -1;
    size_t raw_len = (size_t)c->h * ((size_t)c->w + 1);
    unsigned char *raw = xmalloc(raw_len);
    for (int y = 0; y < c->h; y++) {
        raw[(size_t)y * ((size_t)c->w + 1)] = 0; /* filter: none */
        memcpy(raw + (size_t)y * ((size_t)c->w + 1) + 1, c->px + (size_t)y * c->w, (size_t)c->w);
    }
    /* zlib stream with stored blocks */
    Buf z;
    buf_init(&z);
    buf_putc(&z, 0x78);
    buf_putc(&z, 0x01);
    size_t off = 0;
    while (off < raw_len) {
        size_t chunk = raw_len - off;
        if (chunk > 65535) chunk = 65535;
        int final = (off + chunk >= raw_len);
        buf_putc(&z, final ? 1 : 0);
        buf_putc(&z, (char)(chunk & 0xFF));
        buf_putc(&z, (char)((chunk >> 8) & 0xFF));
        buf_putc(&z, (char)((~chunk) & 0xFF));
        buf_putc(&z, (char)(((~chunk) >> 8) & 0xFF));
        buf_putn(&z, (const char *)(raw + off), chunk);
        off += chunk;
    }
    unsigned long adler = adler32_buf(raw, raw_len);
    free(raw);
    put_be32(&z, adler);

    FILE *f = fopen(path, "wb");
    if (!f) {
        buf_free(&z);
        return -1;
    }
    static const unsigned char sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    fwrite(sig, 1, 8, f);
    unsigned char ihdr[13];
    ihdr[0] = (unsigned char)(c->w >> 24);
    ihdr[1] = (unsigned char)(c->w >> 16);
    ihdr[2] = (unsigned char)(c->w >> 8);
    ihdr[3] = (unsigned char)(c->w);
    ihdr[4] = (unsigned char)(c->h >> 24);
    ihdr[5] = (unsigned char)(c->h >> 16);
    ihdr[6] = (unsigned char)(c->h >> 8);
    ihdr[7] = (unsigned char)(c->h);
    ihdr[8] = 8; /* bit depth */
    ihdr[9] = 0; /* grayscale */
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    png_chunk(f, "IHDR", ihdr, sizeof(ihdr));
    png_chunk(f, "IDAT", (const unsigned char *)z.s, z.len);
    png_chunk(f, "IEND", NULL, 0);
    buf_free(&z);
    return fclose(f) == 0 ? 0 : -1;
}

int canvas_write_pgm(const Canvas *c, const char *path) {
    if (!c || !c->px) return -1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P5\n%d %d\n255\n", c->w, c->h);
    fwrite(c->px, 1, (size_t)c->w * (size_t)c->h, f);
    return fclose(f) == 0 ? 0 : -1;
}
