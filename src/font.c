#include "font.h"
#include "util.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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
    int cp, px, style;
    int w, h, xoff, yoff, advance;
    unsigned char *alpha;
    struct GlyphNode *next;
} GlyphNode;

struct Font {
    unsigned char *data[2];
    size_t size[2];
    char *path[2];
    stbtt_fontinfo info[2];
    int loaded[2];
    GlyphNode *buckets[BUCKETS];
    int count;
};

static Font *g_fallback = NULL;

void font_set_fallback(Font *f) { g_fallback = f; }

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
    f->path[idx] = xstrdup(path);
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
    if (g_fallback == f) g_fallback = NULL;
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
    free(f->path[0]);
    free(f->path[1]);
    free(f);
}

int font_ready(const Font *f) { return f && f->loaded[0]; }

const char *font_regular_path(const Font *f) { return (f && f->loaded[0]) ? f->path[0] : NULL; }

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

static const char *const WEIGHT_NAMES[FONT_WEIGHT_N] = {"细", "常规", "中粗", "粗", "特粗"};
static const int WEIGHT_STYLES[FONT_WEIGHT_N] = {FONT_STYLE_THIN, FONT_STYLE_REGULAR, FONT_STYLE_MEDIUM,
                                                 FONT_STYLE_BOLD, FONT_STYLE_HEAVY};

int font_weight_style(int weight) {
    if (weight < 0) weight = 0;
    if (weight >= FONT_WEIGHT_N) weight = FONT_WEIGHT_N - 1;
    return WEIGHT_STYLES[weight];
}

const char *font_weight_name(int weight) {
    if (weight < 0) weight = 0;
    if (weight >= FONT_WEIGHT_N) weight = FONT_WEIGHT_N - 1;
    return WEIGHT_NAMES[weight];
}

/* 字形风格是否走同族 Bold 字形文件 */
static int style_uses_bold_face(const Font *f, int style) {
    if (style == FONT_STYLE_BOLD || style == FONT_STYLE_HEAVY) return f->loaded[1] ? 1 : 0;
    return 0;
}

/* 模拟描边宽度（屏幕像素）：0 = 不使用描边 */
static int style_stroke(const Font *f, int style, int px) {
    int has_bold = f->loaded[1];
    switch (style) {
        case FONT_STYLE_MEDIUM:
            return px >= 18 ? 1 : 0;
        case FONT_STYLE_BOLD:
            if (has_bold) return 0;
            return px >= 32 ? 2 : (px >= 18 ? 1 : 0);
        case FONT_STYLE_HEAVY:
            if (has_bold) return px >= 44 ? 2 : (px >= 18 ? 1 : 0);
            return px >= 44 ? 3 : (px >= 18 ? 2 : 0);
        default:
            return 0;
    }
}

/* 细体：把覆盖度 alpha 的低值削掉并把剩余部分重新拉满，视觉上笔画变细 */
static void thin_alpha(unsigned char *alpha, int n) {
    const int t = 40;
    for (int i = 0; i < n; i++) {
        int a = alpha[i];
        if (a <= t)
            alpha[i] = 0;
        else
            alpha[i] = (unsigned char)((a - t) * 255 / (255 - t));
    }
}

static GlyphNode *get_glyph(Font *f, int cp, int px, int style) {
    if (style < FONT_STYLE_REGULAR || style > FONT_STYLE_HEAVY) style = FONT_STYLE_REGULAR;
    int face = style_uses_bold_face(f, style);
    if (px < 1) px = 1;
    unsigned h = ((unsigned)cp * 2654435761u + (unsigned)px * 40503u + (unsigned)style * 97u) %
                 (unsigned)BUCKETS;
    for (GlyphNode *n = f->buckets[h]; n; n = n->next) {
        if (n->cp == cp && n->px == px && n->style == style) return n;
    }
    if (f->count >= MAX_GLYPHS) clear_cache(f);
    GlyphNode *n = xcalloc(1, sizeof(GlyphNode));
    n->cp = cp;
    n->px = px;
    n->style = style;
    const stbtt_fontinfo *info = &f->info[face];
    /* 当前字体缺该字形时回退到内置字体（例如拉丁/日文字体缺 ‹ › “” 等符号） */
    if (stbtt_FindGlyphIndex(info, cp) == 0 && g_fallback && font_ready(g_fallback)) {
        int fb = (face && g_fallback->loaded[1]) ? 1 : 0;
        if (stbtt_FindGlyphIndex(&g_fallback->info[fb], cp) != 0) info = &g_fallback->info[fb];
    }
    float scale = stbtt_ScaleForMappingEmToPixels(info, (float)px);
    int adv = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(info, cp, &adv, &lsb);
    n->advance = (int)lroundf((float)adv * scale);
    int w = 0, hgt = 0, xoff = 0, yoff = 0;
    unsigned char *bmp = stbtt_GetCodepointBitmap(info, scale, scale, cp, &w, &hgt, &xoff, &yoff);
    if (bmp && w > 0 && hgt > 0) {
        if (style == FONT_STYLE_THIN) thin_alpha(bmp, w * hgt);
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

int font_codepoint_width(Font *f, int cp, int px, int style) {
    if (!font_ready(f)) return px / 2;
    return get_glyph(f, cp, px, style)->advance;
}

int font_measure(Font *f, const char *text, int nbytes, int px, int style) {
    if (!font_ready(f) || !text) return 0;
    int w = 0;
    int i = 0;
    while (i < nbytes) {
        int cp = 0;
        int used = utf8_decode(text + i, &cp);
        if (used <= 0) break;
        i += used;
        if (cp == '\n' || cp == '\r') continue;
        w += get_glyph(f, cp, px, style)->advance;
    }
    return w;
}

int font_draw(Canvas *c, Font *f, int x, int baseline_y, const char *text, int nbytes,
              int px, int style, int gray) {
    if (!font_ready(f) || !text) return x;
    int stroke = style_stroke(f, style, px);
    int pen = x;
    int i = 0;
    while (i < nbytes) {
        int cp = 0;
        int used = utf8_decode(text + i, &cp);
        if (used <= 0) break;
        i += used;
        if (cp == '\n' || cp == '\r') continue;
        GlyphNode *g = get_glyph(f, cp, px, style);
        if (g->alpha && g->w > 0 && g->h > 0) {
            int gx = pen + g->xoff, gy = baseline_y + g->yoff;
            canvas_blit_alpha(c, gx, gy, g->w, g->h, g->alpha, gray);
            /* 模拟加粗：在右/下方向叠加同一字形，形成 1–2 像素的笔画增厚 */
            for (int dy = 0; dy <= stroke; dy++) {
                for (int dx = 0; dx <= stroke; dx++) {
                    if (!dx && !dy) continue;
                    if (dx + dy > stroke + 1) continue;
                    canvas_blit_alpha(c, gx + dx, gy + dy, g->w, g->h, g->alpha, gray);
                }
            }
        }
        pen += g->advance;
    }
    return pen;
}

/* ------------------------------------------------------------------ */
/* 字体目录扫描与显示名                                                   */
/* ------------------------------------------------------------------ */

#define FONT_SCAN_MAX 80
#define FONT_SCAN_DEPTH 3

void font_catalog_init(FontCatalog *c) {
    if (!c) return;
    memset(c, 0, sizeof(*c));
}

void font_catalog_clear(FontCatalog *c) {
    if (!c) return;
    for (int i = 0; i < c->n; i++) {
        free(c->v[i].path);
        free(c->v[i].name);
        free(c->v[i].source);
    }
    free(c->v);
    c->v = NULL;
    c->n = 0;
    c->cap = 0;
}

void font_catalog_free(FontCatalog *c) { font_catalog_clear(c); }

static char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int ascii_ieq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (ascii_lower(a[i]) != ascii_lower(b[i])) return 0;
    }
    return 1;
}

static int ascii_starts_ci(const char *s, const char *prefix, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (!s[i] || ascii_lower(s[i]) != ascii_lower(prefix[i])) return 0;
    }
    return 1;
}

static const char *base_name(const char *path) {
    if (!path) return "";
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static int has_font_ext(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    char e[8];
    size_t n = strlen(dot);
    if (n >= sizeof(e)) return 0;
    for (size_t i = 0; i <= n; i++) {
        char ch = dot[i];
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        e[i] = ch;
    }
    return strcmp(e, ".ttf") == 0 || strcmp(e, ".otf") == 0 || strcmp(e, ".ttc") == 0;
}

/* 文件名含 bold/italic/oblique 的视为变体：不单独列出，选同族常规字体时自动配对 */
static int is_variant_name(const char *name) {
    return ci_strstr(name, "bold") || ci_strstr(name, "italic") || ci_strstr(name, "oblique");
}

/* 校验字体文件：可被 stb_truetype 解析，且含中文字形「新」（纯英文字体/符号字体不收录） */
static int font_file_usable(const char *path) {
    size_t len = 0;
    unsigned char *data = (unsigned char *)read_file(path, &len);
    if (!data || len < 32 || len > (size_t)48 * 1024 * 1024) {
        free(data);
        return 0;
    }
    int ok = 0;
    int off = stbtt_GetFontOffsetForIndex(data, 0);
    stbtt_fontinfo info;
    if (off >= 0 && stbtt_InitFont(&info, data, off)) {
        if (stbtt_FindGlyphIndex(&info, 0x65B0) != 0) ok = 1;
    }
    free(data);
    return ok;
}

char *font_display_name(const char *path, int bundled) {
    if (bundled) return xstrdup("思源黑体");
    const char *base = base_name(path);
    char *stem = xstrdup(base ? base : "");
    char *dot = strrchr(stem, '.');
    if (dot) *dot = '\0';
    static const char *const suffixes[] = {"-Regular", "_Regular", " Regular", "-Normal",
                                           "_Normal",  " Normal",  "-Book",    "_Book",
                                           " Book",    "-Medium",  "_Medium",  " Medium", NULL};
    for (int i = 0; suffixes[i]; i++) {
        size_t sl = strlen(suffixes[i]);
        size_t tl = strlen(stem);
        if (tl > sl && ascii_ieq(stem + tl - sl, suffixes[i], sl)) {
            stem[tl - sl] = '\0';
            break;
        }
    }
    if (!*stem) {
        free(stem);
        return xstrdup(base);
    }
    return stem;
}

static void catalog_add(FontCatalog *c, char *path, char *name, const char *source) {
    if (c->n >= FONT_SCAN_MAX) {
        free(path);
        free(name);
        return;
    }
    const char *nb = base_name(path);
    for (int i = 0; i < c->n; i++) {
        const char *eb = base_name(c->v[i].path);
        if (strcmp(c->v[i].path, path) == 0 || ascii_ieq(eb, nb, strlen(eb) + 1)) {
            free(path);
            free(name);
            return;
        }
    }
    if (c->n == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 8;
        c->v = xrealloc(c->v, (size_t)c->cap * sizeof(FontEntry));
    }
    FontEntry *e = &c->v[c->n++];
    e->path = path;
    e->name = name;
    e->source = xstrdup(source);
}

static int cmp_strp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* 递归扫描一个目录（最多 FONT_SCAN_DEPTH 层）：按文件名排序保证顺序稳定 */
static void scan_dir_rec(FontCatalog *c, const char *dir, const char *source, int bundled,
                         int depth) {
    DIR *d = opendir(dir);
    if (!d) return;
    char **names = NULL;
    int nn = 0, cap = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (nn == cap) {
            cap = cap ? cap * 2 : 16;
            names = xrealloc(names, (size_t)cap * sizeof(char *));
        }
        names[nn++] = xstrdup(de->d_name);
    }
    closedir(d);
    if (nn > 1) qsort(names, (size_t)nn, sizeof(char *), cmp_strp);
    for (int i = 0; i < nn; i++) {
        char *full = path_join(dir, names[i]);
        struct stat st;
        if (stat(full, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                if (depth < FONT_SCAN_DEPTH) scan_dir_rec(c, full, source, bundled, depth + 1);
            } else if (S_ISREG(st.st_mode) && has_font_ext(names[i]) &&
                       !is_variant_name(names[i]) && font_file_usable(full)) {
                char *name = font_display_name(full, bundled);
                catalog_add(c, full, name, source);
                full = NULL; /* 所有权交给 catalog */
            }
        }
        free(full);
        free(names[i]);
    }
    free(names);
}

int font_catalog_scan(FontCatalog *c, const char *bundled_dir, const char *extra_dirs) {
    if (!c) return 0;
    font_catalog_clear(c);
    if (bundled_dir && *bundled_dir) scan_dir_rec(c, bundled_dir, "内置", 1, 0);
    if (extra_dirs && *extra_dirs) {
        char *copy = xstrdup(extra_dirs);
        char *p = copy;
        while (p) {
            char *colon = strchr(p, ':');
            if (colon) *colon = '\0';
            if (*p) scan_dir_rec(c, p, "字体文件夹", 0, 0);
            p = colon ? colon + 1 : NULL;
        }
        free(copy);
    }
    static const char *const user_dirs[] = {"/mnt/us/newsreader/fonts", "/mnt/us/fonts",
                                            "/mnt/us/koreader/fonts", "/var/local/fonts", NULL};
    for (int i = 0; user_dirs[i]; i++) scan_dir_rec(c, user_dirs[i], "字体文件夹", 0, 0);
    static const char *const sys_dirs[] = {"/usr/java/lib/fonts", "/usr/share/fonts",
                                           "/usr/local/fonts", "/opt/amazon/ebook/fonts", NULL};
    for (int i = 0; sys_dirs[i]; i++) scan_dir_rec(c, sys_dirs[i], "Kindle 系统", 0, 0);
    return c->n;
}

char *font_bold_sibling(const char *regular_path) {
    if (!regular_path || !*regular_path) return NULL;
    char *dir = dir_name(regular_path);
    const char *base = base_name(regular_path);
    size_t plen = strcspn(base, "-_ ");
    if (plen == 0) plen = strlen(base);
    char *found = NULL;
    DIR *d = opendir(dir);
    if (d) {
        char **names = NULL;
        int nn = 0, cap = 0;
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            if (nn == cap) {
                cap = cap ? cap * 2 : 16;
                names = xrealloc(names, (size_t)cap * sizeof(char *));
            }
            names[nn++] = xstrdup(de->d_name);
        }
        closedir(d);
        if (nn > 1) qsort(names, (size_t)nn, sizeof(char *), cmp_strp);
        for (int i = 0; i < nn; i++) {
            const char *nm = names[i];
            char sep = nm[plen];
            if (strcmp(nm, base) != 0 && has_font_ext(nm) && ci_strstr(nm, "bold") &&
                ascii_starts_ci(nm, base, plen) &&
                (sep == '-' || sep == '_' || sep == ' ' || sep == '.' || sep == '\0')) {
                found = path_join(dir, nm);
                break;
            }
        }
        for (int i = 0; i < nn; i++) free(names[i]);
        free(names);
    }
    free(dir);
    return found;
}
