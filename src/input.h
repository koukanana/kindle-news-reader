/* Kindle 输入：evdev 触摸屏（单点 / MT 协议 B）与实体按键 */
#ifndef NR_INPUT_H
#define NR_INPUT_H

typedef struct Input Input;

typedef void (*InputTapFn)(void *ctx, int x, int y);
typedef void (*InputSwipeFn)(void *ctx, int x0, int y0, int x1, int y1);
typedef void (*InputKeyFn)(void *ctx, int key);

/* 扫描 /dev/input/event*，打开触摸屏与带翻页/返回键的设备；失败返回 NULL 并填 *err */
Input *input_open(int screen_w, int screen_h, char **err);
void input_close(Input *in);
/* 等待并处理输入事件（毫秒超时），返回派发出的动作数；读取失败返回 -1（errno 有效） */
int input_poll(Input *in, int timeout_ms, void *ctx, InputTapFn on_tap, InputSwipeFn on_swipe,
               InputKeyFn on_key);

#endif
