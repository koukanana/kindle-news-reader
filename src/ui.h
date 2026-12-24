/* 排版工具（中文折行、省略号）与设计单位（600×800 基准）绘制辅助 */
#ifndef NR_UI_H
#define NR_UI_H

#include <stddef.h>

#include "canvas.h"
#include "font.h"

typedef struct {
    char **lines;
    int n, cap;
} WrapLines;

void wrap_lines_init(WrapLines *w);
void wrap_lines_free(WrapLines *w);
/* 按 max_width 像素折行；保留显式 '\n'；处理中文标点避头尾与英文单词 */
void wrap_text(Font *f, const char *text, size_t nbytes, int px, int bold, int max_width,
               WrapLines *out);

typedef struct {
    Canvas *c;
    Font *font;
    float s;
    int w, h;
} Ui;

/* 颜色：墨水屏上文字一律纯黑（0），保证最高对比度；仅卡片底色与分隔线用浅灰 */
#define G_PAPER 255
#define G_CARD 245
#define G_SOFT 238
#define G_INK 0
#define G_SUB 0
#define G_MUTED 0
#define G_LINE 200

void ui_init(Ui *ui, Canvas *c, Font *font);
int ui_u(const Ui *ui, float u);
int ui_text(Ui *ui, int ux, int baseline_u, const char *text, int nbytes, int px_u, int bold,
            int gray);
int ui_measure(Ui *ui, const char *text, int nbytes, int px_u, int bold);
void ui_text_ellipsis(Ui *ui, int ux, int baseline_u, const char *text, int px_u, int bold,
                      int gray, int max_w_u);
void ui_text_center(Ui *ui, int center_u, int baseline_u, const char *text, int nbytes, int px_u,
                    int bold, int gray);
void ui_text_right(Ui *ui, int right_u, int baseline_u, const char *text, int nbytes, int px_u,
                   int bold, int gray);

/* 像素级：单行绘制，超宽时截断并加「…」；返回实际绘制宽度 */
int ui_draw_line_fitted(Ui *ui, int x_px, int baseline_px, const char *text, int px_px, int bold,
                        int gray, int max_w_px, int with_ellipsis);
/* 像素级：自动折行绘制，最多 max_lines 行，末行放不下补「…」；返回绘制行数 */
int ui_draw_wrapped(Ui *ui, int x_px, int top_px, int line_h_px, const char *text, int px_px,
                    int bold, int gray, int max_w_px, int max_lines);

#endif
