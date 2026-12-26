/* Kindle 显示输出：/dev/fb0 写入 + FBInk CLI 刷新（应用内 REAGL 整屏；加载遮罩局部区域刷新） */
#ifndef NR_FB_H
#define NR_FB_H

#include "canvas.h"

typedef struct FBDev FBDev;

/* 打开帧缓冲（8/16/32 bpp），失败返回 NULL 并填 *err（调用者 free） */
FBDev *fb_open(const char *dev_path, char **err);
void fb_close(FBDev *fb);
void fb_size(const FBDev *fb, int *w, int *h);
/* DisplayHooks.present 实现：把画布写进帧缓冲并触发一次刷新 */
void fb_present(void *ctx, Canvas *c, int full);
/* DisplayHooks.present_partial 实现：把画布写进帧缓冲后只刷新 (x,y,w,h) 这一矩形区域 */
void fb_present_region(void *ctx, Canvas *c, int x, int y, int w, int h);

#endif
