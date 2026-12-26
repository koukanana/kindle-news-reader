/* 8 位灰度画布 + PNG / PGM 导出（零依赖，存储块 deflate） */
#ifndef NR_CANVAS_H
#define NR_CANVAS_H

typedef struct {
    int w, h;
    unsigned char *px; /* 0 = 黑, 255 = 白 */
} Canvas;

int canvas_init(Canvas *c, int w, int h);
void canvas_free(Canvas *c);
void canvas_clear(Canvas *c, int gray);
void canvas_rect(Canvas *c, int x, int y, int w, int h, int gray);
void canvas_round_rect(Canvas *c, int x, int y, int w, int h, int r, int gray);
/* 圆角矩形边框（只描边不填充），t 为线宽像素、r 为外圆角半径 */
void canvas_round_frame(Canvas *c, int x, int y, int w, int h, int r, int t, int gray);
void canvas_frame(Canvas *c, int x, int y, int w, int h, int gray);
void canvas_hline(Canvas *c, int x0, int x1, int y, int gray);
void canvas_vline(Canvas *c, int x, int y0, int y1, int gray);
void canvas_blit_alpha(Canvas *c, int x, int y, int w, int h, const unsigned char *alpha, int gray);

int canvas_write_png(const Canvas *c, const char *path);
int canvas_write_pgm(const Canvas *c, const char *path);

#endif
