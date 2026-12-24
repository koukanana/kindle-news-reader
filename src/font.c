#include "font.h"
#include "util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#include "../vendor/stb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define BUCKETS 4096
#define MAX_GLYPHS 24000

typedef struct GlyphNode {
    int cp, px, bold;
    int w, h, xoff, yoff, advance;
    unsigned char *alpha;
    struct GlyphNode *next;
} GlyphNode;

struct Font {
    unsigned char *data[2];
    size_t size[2];
    stbtt_fontinfo info[2];
    int loaded[2];
    GlyphNode *buckets[BUCKETS];
    int count;
};

static int init_one(Font *f, int idx, const char *path) {
    size_t len = 0;
    unsigned char *data = (unsigned char *)read_file(path, &len);
    if (!data) return 0;
    int off = stbtt_GetFontOffsetForIndex(data, 0);
    if (off < 0 || !stbtt_InitFont(&f->info[idx], data, off)) {
        free(data);
        return 0;
    }
    f->data[idx] = data;
    f->size[idx] = len;
    f->loaded[idx] = 1;
    return 1;
}

Font *font_load(const char *regular_path, const char *bold_path) {
    if (!regular_path) return NULL;
    Font *f = xcalloc(1, sizeof(Font));
    if (!init_one(f, 0, regular_path)) {
        free(f);
        return NULL;
    }
    if (bold_path) init_one(f, 1, bold_path);
    return f;
}

void font_free(Font *f) {
    if (!f) return;
    for (int i = 0; i < BUCKETS; i++) {
        GlyphNode *n = f->buckets[i];
        while (n) {
            GlyphNode *next = n->next;
            free(n->alpha);
            free(n);
            n = next;
        }
    }
    free(f->data[0]);
    free(f->data[1]);
    free(f);
}

int font_ready(const Font *f) { return f && f->loaded[0]; }

static void clear_cache(Font *f) {
    for (int i = 0; i < BUCKETS; i++) {
        GlyphNode *n = f->buckets[i];
        while (n) {
            GlyphNode *next = n->next;
            free(n->alpha);
            free(n);
            n = next;
        }
        f->buckets[i] = NULL;
    }
    f->count = 0;
}

static GlyphNode *get_glyph(Font *f, int cp, int px, int bold) {
    if (bold && !f->loaded[1]) bold = 0;
    if (px < 1) px = 1;
    unsigned h = ((unsigned)cp * 2654435761u + (unsigned)px * 40503u + (unsigned)bold * 97u) %
                 (unsigned)BUCKETS;
    for (GlyphNode *n = f->buckets[h]; n; n = n->next) {
        if (n->cp == cp && n->px == px && n->bold == bold) return n;
    }
    if (f->count >= MAX_GLYPHS) clear_cache(f);
    GlyphNode *n = xcalloc(1, sizeof(GlyphNode));
    n->cp = cp;
    n->px = px;
    n->bold = bold;
    const stbtt_fontinfo *info = &f->info[bold];
    float scale = stbtt_ScaleForMappingEmToPixels(info, (float)px);
    int adv = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(info, cp, &adv, &lsb);
    n->advance = (int)lroundf((float)adv * scale);
    int w = 0, hgt = 0, xoff = 0, yoff = 0;
    unsigned char *bmp = stbtt_GetCodepointBitmap(info, scale, scale, cp, &w, &hgt, &xoff, &yoff);
    if (bmp && w > 0 && hgt > 0) {
        n->alpha = bmp;
        n->w = w;
        n->h = hgt;
        n->xoff = xoff;
        n->yoff = yoff;
    } else if (bmp) {
        stbtt_FreeBitmap(bmp, NULL);
    }
    n->next = f->buckets[h];
    f->buckets[h] = n;
    f->count++;
    return n;
}

int font_codepoint_width(Font *f, int cp, int px, int bold) {
    if (!font_ready(f)) return px / 2;
    return get_glyph(f, cp, px, bold)->advance;
}

int font_measure(Font *f, const char *text, int nbytes, int px, int bold) {
    if (!font_ready(f) || !text) return 0;
    int w = 0;
    int i = 0;
    while (i < nbytes) {
        int cp = 0;
        int used = utf8_decode(text + i, &cp);
        if (used <= 0) break;
        i += used;
        if (cp == '\n' || cp == '\r') continue;
        w += get_glyph(f, cp, px, bold)->advance;
    }
    return w;
}

int font_draw(Canvas *c, Font *f, int x, int baseline_y, const char *text, int nbytes,
              int px, int bold, int gray) {
    if (!font_ready(f) || !text) return x;
    int pen = x;
    int i = 0;
    while (i < nbytes) {
        int cp = 0;
        int used = utf8_decode(text + i, &cp);
        if (used <= 0) break;
        i += used;
        if (cp == '\n' || cp == '\r') continue;
        GlyphNode *g = get_glyph(f, cp, px, bold);
        if (g->alpha && g->w > 0 && g->h > 0) {
            canvas_blit_alpha(c, pen + g->xoff, baseline_y + g->yoff, g->w, g->h, g->alpha, gray);
        }
        pen += g->advance;
    }
    return pen;
}
