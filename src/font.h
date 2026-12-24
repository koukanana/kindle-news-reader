/* Noto Sans SC（OTF/CFF）字形光栅化 + 字形缓存（基于 stb_truetype） */
#ifndef NR_FONT_H
#define NR_FONT_H

#include "canvas.h"

typedef struct Font Font;

Font *font_load(const char *regular_path, const char *bold_path);
void font_free(Font *f);
int font_ready(const Font *f);

/* 在 baseline_y 处绘制一段 UTF-8 文本（单行，不含换行），返回绘制后的 x */
int font_draw(Canvas *c, Font *f, int x, int baseline_y, const char *text, int nbytes,
              int px, int bold, int gray);
int font_measure(Font *f, const char *text, int nbytes, int px, int bold);
int font_codepoint_width(Font *f, int cp, int px, int bold);

#endif
