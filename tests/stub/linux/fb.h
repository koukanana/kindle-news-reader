/* 仅用于宿主机语法检查的最小 Linux fb.h 桩（不参与 Kindle 构建） */
#ifndef NR_STUB_LINUX_FB_H
#define NR_STUB_LINUX_FB_H
#define FBIOGET_VSCREENINFO 0x4600
#define FBIOGET_FSCREENINFO 0x4602
struct fb_var_screeninfo {
    unsigned int xres, yres, xres_virtual, yres_virtual, xoffset, yoffset, bits_per_pixel, grayscale, rotate;
};
struct fb_fix_screeninfo {
    char id[16];
    unsigned long smem_start;
    unsigned int smem_len, type, type_aux, visual;
    unsigned short xpanstep, ypanstep, ywrapstep;
    unsigned int line_length;
};
#endif
