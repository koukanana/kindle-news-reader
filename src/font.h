/* 字体：OTF/TTF 字形光栅化 + 字形缓存（stb_truetype），以及字体目录扫描
 *
 * 字体来源（选择字体面板）：
 *   1. 内置字体目录（随应用分发的 Noto Sans SC，显示为「思源黑体」）
 *   2. 字体文件夹：/mnt/us/newsreader/fonts、/mnt/us/fonts、/mnt/us/koreader/fonts、
 *      /var/local/fonts，以及环境变量 NEWSREADER_FONT_DIRS（冒号分隔，测试/自定义用）
 *   3. Kindle 系统字体库：/usr/java/lib/fonts、/usr/share/fonts、/usr/local/fonts
 * 只收录能解析且含中文字形（「新」）的字体；Bold/Italic 变体不单独列出，选中 Regular 时
 * 自动在同一目录配对同族 Bold 文件，找不到就用 Regular 模拟粗体。
 */
#ifndef NR_FONT_H
#define NR_FONT_H

#include "canvas.h"

typedef struct Font Font;

/* 字体目录扫描结果（供「选择字体」面板使用） */
typedef struct {
    char *path;   /* 字体文件路径 */
    char *name;   /* 界面显示名（已去扩展名与 -Regular 等后缀；内置为「思源黑体」） */
    char *source; /* 内置 / Kindle 系统 / 字体文件夹 */
} FontEntry;

typedef struct {
    FontEntry *v;
    int n, cap;
} FontCatalog;

void font_catalog_init(FontCatalog *c);
void font_catalog_clear(FontCatalog *c);
void font_catalog_free(FontCatalog *c);
/* 扫描字体：bundled_dir 可为 NULL（不扫内置）；extra_dirs 为冒号分隔的额外目录（可 NULL）。
 * 返回收录条目数；先内置、再字体文件夹、再 Kindle 系统。 */
int font_catalog_scan(FontCatalog *c, const char *bundled_dir, const char *extra_dirs);

Font *font_load(const char *regular_path, const char *bold_path);
void font_free(Font *f);
int font_ready(const Font *f);
/* 缺字回退字体：当前字体缺少某字形（如系统字体没有的 ‹ › 等符号）时用回退字体（内置思源黑体）绘制。
 * 回退字体由调用方持有，font_free(回退字体) 会自动解除登记。 */
void font_set_fallback(Font *f);
const char *font_regular_path(const Font *f);
/* 同一目录下与 regular_path 同族（文件名 '-'/'_' 前缀相同）的 Bold 字体路径，找不到返回 NULL（malloc） */
char *font_bold_sibling(const char *regular_path);
/* 字体显示名（malloc）；bundled 非 0 时返回「思源黑体」 */
char *font_display_name(const char *path, int bundled);

/* 字形风格 / 字重码（font_draw / font_measure 的 style 参数，旧调用传 0 或 1 语义不变）：
 *   0 常规（Regular）
 *   1 粗体（同族 Bold 变体；字体没有 Bold 时用描边模拟）
 *   2 细体（Regular 笔画收细）
 *   3 中粗（Regular + 轻描边）
 *   4 特粗（Bold 变体 + 加粗描边；无 Bold 时更强的模拟描边）
 * 阅读页「字体粗细」5 档对应：细→2、常规→0、中粗→3、粗→1、特粗→4。 */
#define FONT_STYLE_REGULAR 0
#define FONT_STYLE_BOLD 1
#define FONT_STYLE_THIN 2
#define FONT_STYLE_MEDIUM 3
#define FONT_STYLE_HEAVY 4
#define FONT_WEIGHT_N 5
#define FONT_WEIGHT_DEFAULT 1 /* 常规 */
/* 阅读粗细档位（0 细、1 常规、2 中粗、3 粗、4 特粗）→ 字形风格码 */
int font_weight_style(int weight);
const char *font_weight_name(int weight);

/* 在 baseline_y 处绘制一段 UTF-8 文本（单行，不含换行），返回绘制后的 x。
 * style 见上方 FONT_STYLE_*（0/1 兼容原来的 bold 参数）。 */
int font_draw(Canvas *c, Font *f, int x, int baseline_y, const char *text, int nbytes,
              int px, int style, int gray);
int font_measure(Font *f, const char *text, int nbytes, int px, int style);
int font_codepoint_width(Font *f, int cp, int px, int style);

#endif
