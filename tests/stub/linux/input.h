/* 仅用于宿主机语法检查的最小 Linux input.h 桩（不参与 Kindle 构建） */
#ifndef NR_STUB_LINUX_INPUT_H
#define NR_STUB_LINUX_INPUT_H
#include <sys/time.h>
#define EV_SYN 0
#define EV_KEY 1
#define EV_ABS 3
#define EV_MAX 0x1f
#define SYN_REPORT 0
#define ABS_X 0
#define ABS_Y 1
#define ABS_MT_POSITION_X 0x35
#define ABS_MT_POSITION_Y 0x36
#define ABS_MT_TRACKING_ID 0x39
#define ABS_MAX 0x3f
#define KEY_MAX 0x2ff
#define BTN_TOUCH 0x14a
#define KEY_OK 0x160
#define KEY_SELECT 0x161
#define KEY_ESC 1
#define KEY_LEFT 105
#define KEY_RIGHT 106
#define KEY_UP 103
#define KEY_DOWN 108
#define KEY_ENTER 28
#define KEY_HOME 102
#define KEY_PAGEDOWN 109
#define KEY_PAGEUP 104
#define KEY_NEXT 107
#define KEY_PREVIOUS 0x1a0
#define KEY_BACK 158
struct input_event { struct timeval time; unsigned short type, code; int value; };
struct input_absinfo { int value, minimum, maximum, fuzz, flat, resolution; };
#define EVIOCGABS(abs) (0x80000000u | ((unsigned)(abs) << 16))
#define EVIOCGBIT(ev, len) (0x80000000u | ((unsigned)(ev) << 16) | ((unsigned)(len) << 8))
#define EVIOCGNAME(len) (0x80000000u | ((unsigned)(len) << 16) | 0x06)
#endif
