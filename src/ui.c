#include "ui.h"
#include "util.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

void wrap_lines_init(WrapLines *w) {
    w->lines = NULL;
    w->n = w->cap = 0;
}

void wrap_lines_free(WrapLines *w) {
    for (int i = 0; i < w->n; i++) free(w->lines[i]);
    free(w->lines);
    w->lines = NULL;
    w->n = w->cap = 0;
}

static void wrap_push(WrapLines *w, char *s) {
    if (w->n == w->cap) {
        w->cap = w->cap ? w->cap * 2 : 8;
        w->lines = xrealloc(w->lines, (size_t)w->cap * sizeof(char *));
    }
    w->lines[w->n++] = s;
}

typedef struct {
    int off;
    int len;
    int cp;
} CP;

static int is_ascii_word(int cp) {
    return cp < 128 && (isalnum(cp) || cp == '_' || cp == '-' || cp == '.' || cp == '/' || cp == ':');
}

static int is_no_start(int cp) {
    switch (cp) {
        case 0xFF0C: /* ， */
        case 0x3002: /* 。 */
        case 0x3001: /* 、 */
        case 0xFF1B: /* ； */
        case 0xFF1A: /* ： */
        case 0xFF1F: /* ？ */
        case 0xFF01: /* ！ */
        case 0xFF09: /* ） */
        case 0x3011: /* 】 */
        case 0x300B: /* 》 */
        case 0x300D: /* 」 */
        case 0x300F: /* 』 */
        case 0x201D: /* ” */
        case 0x2019: /* ’ */
        case 0x2026: /* … */
        case 0xFF0E: /* ． */
        case ',': case '.': case ';': case ':': case '?': case '!': case ')': case ']':
        case '}': case '%':
            return 1;
        default:
            return 0;
    }
}

static int is_no_end(int cp) {
    switch (cp) {
        case 0xFF08: /* （ */
        case 0x3010: /* 【 */
        case 0x300A: /* 《 */
        case 0x300C: /* 「 */
        case 0x300E: /* 『 */
        case 0x201C: /* “ */
        case 0x2018: /* ‘ */
        case '(': case '[': case '{':
            return 1;
        default:
            return 0;
    }
}

static void wrap_paragraph(Font *f, const char *text, size_t nbytes, int px, int bold,
                           int max_width, WrapLines *out) {
    if (nbytes == 0) return;
    /* 解码为码点数组 */
    CP *cps = NULL;
    int n = 0, cap = 0;
    int i = 0;
    while ((size_t)i < nbytes) {
        int cp = 0;
        int used = utf8_decode(text + i, &cp);
        if (used <= 0) break;
        if (n == cap) {
            cap = cap ? cap * 2 : 32;
            cps = xrealloc(cps, (size_t)cap * sizeof(CP));
        }
        cps[n].off = i;
        cps[n].len = used;
        cps[n].cp = cp;
        n++;
        i += used;
    }
    if (n == 0) {
        free(cps);
        return;
    }
    int *width_cache = xmalloc((size_t)n * sizeof(int));
    for (int k = 0; k < n; k++) {
        char enc[4];
        int l = utf8_encode(cps[k].cp, enc);
        width_cache[k] = font_measure(f, enc, l, px, bold);
    }
    int ls = 0;
    int first_line = 1;
    while (ls < n) {
        int start = ls;
        if (!first_line) {
            while (start < n && cps[start].cp == ' ') start++;
            if (start == n) break;
        }
        int w = 0;
        int k = start;
        int brk = -1;
        while (k < n) {
            int cw = width_cache[k];
            if (k > start && w + cw > max_width) {
                brk = k;
                /* 避头：行首禁止标点 */
                if (is_no_start(cps[k].cp)) {
                    if (k - start > 1)
                        brk = k - 1;
                    else
                        brk = k + 1 <= n ? k + 1 : k; /* 实在放不下就挤进来 */
                    if (brk > n) brk = n;
                } else if (k - start > 1 && is_no_end(cps[k - 1].cp)) {
                    brk = k - 1;
                } else if (is_ascii_word(cps[k].cp) && is_ascii_word(cps[k - 1].cp)) {
                    int ws = k - 1;
                    while (ws > start && is_ascii_word(cps[ws - 1].cp)) ws--;
                    if (ws > start) brk = ws;
                }
                break;
            }
            w += cw;
            k++;
        }
        int end = brk >= 0 ? brk : n;
        if (end <= start) end = start + 1;
        /* 去掉行尾空格 */
        int e = end;
        while (e > start && cps[e - 1].cp == ' ') e--;
        Buf b;
        buf_init(&b);
        if (e > start) buf_putn(&b, text + cps[start].off, (size_t)(cps[e - 1].off + cps[e - 1].len - cps[start].off));
        wrap_push(out, buf_detach(&b));
        ls = end;
        if (brk < 0) break;
        first_line = 0;
    }
    free(width_cache);
    free(cps);
}

void wrap_text(Font *f, const char *text, size_t nbytes, int px, int bold, int max_width,
               WrapLines *out) {
    if (!text) return;
    if (nbytes == (size_t)-1) nbytes = strlen(text);
    if (max_width < px) max_width = px;
    size_t start = 0;
    for (size_t i = 0; i <= nbytes; i++) {
        if (i == nbytes || text[i] == '\n') {
            if (i > start) wrap_paragraph(f, text + start, i - start, px, bold, max_width, out);
            else if (i == nbytes && start == nbytes && out->n == 0) {
                /* 空文本：不产生行 */
            }
            start = i + 1;
        }
    }
    if (out->n == 0) {
        char *empty = xstrdup("");
        wrap_push(out, empty);
    }
}

void ui_init(Ui *ui, Canvas *c, Font *font) {
    ui->c = c;
    ui->font = font;
    ui->w = c->w;
    ui->h = c->h;
    ui->s = (float)c->w / 600.0f;
    if (ui->s < 0.5f) ui->s = 0.5f;
}

int ui_u(const Ui *ui, float u) { return (int)lroundf(u * ui->s); }

int ui_text(Ui *ui, int ux, int baseline_u, const char *text, int nbytes, int px_u, int bold,
            int gray) {
    if (!text) return 0;
    if (nbytes < 0) nbytes = (int)strlen(text);
    int px = ui_u(ui, (float)px_u);
    if (px < 7) px = 7;
    int x = ui_u(ui, (float)ux);
    int baseline = ui_u(ui, (float)baseline_u);
    return font_draw(ui->c, ui->font, x, baseline, text, nbytes, px, bold, gray);
}

int ui_measure(Ui *ui, const char *text, int nbytes, int px_u, int bold) {
    if (!text) return 0;
    if (nbytes < 0) nbytes = (int)strlen(text);
    int px = ui_u(ui, (float)px_u);
    if (px < 7) px = 7;
    return font_measure(ui->font, text, nbytes, px, bold);
}

static int ellipsis_width(Ui *ui, int px_u, int bold) {
    return ui_measure(ui, "…", -1, px_u, bold);
}

void ui_text_ellipsis(Ui *ui, int ux, int baseline_u, const char *text, int px_u, int bold,
                      int gray, int max_w_u) {
    if (!text) return;
    int max_w = ui_u(ui, (float)max_w_u);
    if (ui_measure(ui, text, -1, px_u, bold) <= max_w) {
        ui_text(ui, ux, baseline_u, text, -1, px_u, bold, gray);
        return;
    }
    int ell_w = ellipsis_width(ui, px_u, bold);
    int limit = max_w - ell_w;
    if (limit < 0) limit = 0;
    Buf b;
    buf_init(&b);
    const char *p = text;
    int w = 0;
    while (*p) {
        int cp;
        int used = utf8_decode(p, &cp);
        if (used <= 0) break;
        int cw = ui_measure(ui, p, used, px_u, bold);
        if (w + cw > limit) break;
        buf_putn(&b, p, (size_t)used);
        w += cw;
        p += used;
    }
    buf_puts(&b, "…");
    char *cut = buf_detach(&b);
    ui_text(ui, ux, baseline_u, cut, -1, px_u, bold, gray);
    free(cut);
}

void ui_text_center(Ui *ui, int center_u, int baseline_u, const char *text, int nbytes, int px_u,
                    int bold, int gray) {
    if (!text) return;
    if (nbytes < 0) nbytes = (int)strlen(text);
    int w = ui_measure(ui, text, nbytes, px_u, bold);
    int cx = ui_u(ui, (float)center_u) - w / 2;
    int px = ui_u(ui, (float)px_u);
    if (px < 7) px = 7;
    font_draw(ui->c, ui->font, cx, ui_u(ui, (float)baseline_u), text, nbytes, px, bold, gray);
}


void ui_text_right(Ui *ui, int right_u, int baseline_u, const char *text, int nbytes, int px_u,
                   int bold, int gray) {
    if (!text) return;
    if (nbytes < 0) nbytes = (int)strlen(text);
    int px = ui_u(ui, (float)px_u);
    if (px < 7) px = 7;
    int w = font_measure(ui->font, text, nbytes, px, bold);
    font_draw(ui->c, ui->font, ui_u(ui, (float)right_u) - w, ui_u(ui, (float)baseline_u), text, nbytes,
              px, bold, gray);
}

int ui_draw_line_fitted(Ui *ui, int x_px, int baseline_px, const char *text, int px_px, int bold,
                        int gray, int max_w_px, int with_ellipsis) {
    if (!text) return 0;
    int total = font_measure(ui->font, text, (int)strlen(text), px_px, bold);
    if (total <= max_w_px || !with_ellipsis) {
        font_draw(ui->c, ui->font, x_px, baseline_px, text, (int)strlen(text), px_px, bold, gray);
        return total;
    }
    int ell_w = font_measure(ui->font, "…", (int)strlen("…"), px_px, bold);
    int limit = max_w_px - ell_w;
    if (limit < 0) limit = 0;
    const char *p = text;
    int w = 0;
    while (*p) {
        int cp;
        int used = utf8_decode(p, &cp);
        if (used <= 0) break;
        int cw = font_measure(ui->font, p, used, px_px, bold);
        if (w + cw > limit) break;
        w += cw;
        p += used;
    }
    int drawn = font_draw(ui->c, ui->font, x_px, baseline_px, text, (int)(p - text), px_px, bold, gray);
    font_draw(ui->c, ui->font, x_px + drawn, baseline_px, "…", (int)strlen("…"), px_px, bold, gray);
    return drawn + ell_w;
}

int ui_draw_wrapped(Ui *ui, int x_px, int top_px, int line_h_px, const char *text, int px_px,
                    int bold, int gray, int max_w_px, int max_lines) {
    if (!text || max_lines <= 0) return 0;
    WrapLines wl;
    wrap_lines_init(&wl);
    wrap_text(ui->font, text, strlen(text), px_px, bold, max_w_px, &wl);
    int n = wl.n < max_lines ? wl.n : max_lines;
    int ell_w = font_measure(ui->font, "…", (int)strlen("…"), px_px, bold);
    for (int i = 0; i < n; i++) {
        int baseline = top_px + i * line_h_px + line_h_px / 2 + (int)lroundf(px_px * 0.36f);
        if (i == n - 1 && wl.n > n) {
            ui_draw_line_fitted(ui, x_px, baseline, wl.lines[i], px_px, bold, gray,
                                max_w_px - ell_w, 0);
            int lw = font_measure(ui->font, wl.lines[i], (int)strlen(wl.lines[i]), px_px, bold);
            if (lw > max_w_px - ell_w) lw = max_w_px - ell_w;
            font_draw(ui->c, ui->font, x_px + lw, baseline, "…", (int)strlen("…"), px_px, bold, gray);
        } else {
            font_draw(ui->c, ui->font, x_px, baseline, wl.lines[i], (int)strlen(wl.lines[i]), px_px,
                      bold, gray);
        }
    }
    wrap_lines_free(&wl);
    return n;
}
