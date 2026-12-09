#pragma once

#include <stdbool.h>

/* 四按键、键盘和 CH32 slider 共用导航语义；电源键不参与导航。
 * slider: 上/下滑导航，轻触确认，静止长按取消。
 * slider 动作输出成对的按下/松开，repeat=false；物理键保留长按及重报。
 */

#define HAL_INPUT_MAX_FDS 16

typedef enum {
    HAL_KEY_UP = 0,
    HAL_KEY_DOWN,
    HAL_KEY_CONFIRM,
    HAL_KEY_CANCEL,
    HAL_KEY_COUNT,
    HAL_KEY_1 = HAL_KEY_UP,
    HAL_KEY_2 = HAL_KEY_DOWN,
    HAL_KEY_3 = HAL_KEY_CONFIRM,
    HAL_KEY_4 = HAL_KEY_CANCEL
} hal_key_t;

typedef struct {
    hal_key_t key;
    bool pressed;   // true = 按下(含 autorepeat), false = 松开
    bool repeat;    // 内核 autorepeat 重报 (evdev value==2); 松开事件恒为 false
    bool from_slider;
} hal_input_event_t;

/* 和按键事件分开。应用要不要根据位置再做别的事，自己决定。 */
typedef struct {
    bool down; /* 这一帧手指还按着 */
    int x;     /* 归一化 0..1023，增大为向下，已含 EPASS_TOUCH_INVERT */
} hal_input_touch_event_t;

typedef struct {
    int fds[HAL_INPUT_MAX_FDS];
    int fd_count;
    void *backend;
    bool has_slider;
    bool slider_only;
    bool suppress_scroll_after_hold; /* 长按已执行导航的应用，松手前只更新触点 */
    int slider_step; /* 0 使用 HAL 默认步长，单位为归一化位置 */
} hal_input_t;

static inline bool hal_input_has_slider(const hal_input_t *in)
{
    return in && in->has_slider;
}

/* 扫描导航键/slider 设备并在轮询中重扫。返回设备数，0 = 没找到或初始化失败。 */
int hal_input_init(hal_input_t *in);
int hal_input_init_slider(hal_input_t *in);
/* D1s USB 副屏使用独立机身键作为返回键；触摸条仍走手势事件。 */
int hal_input_init_with_side_button(hal_input_t *in);
bool hal_input_slider_feedback(const hal_input_t *in, int *position, unsigned *progress);
void hal_input_destroy(hal_input_t *in);

/* 非阻塞取下一个已翻译的键事件; 没有则返回 false。非导航键被吞掉。 */
bool hal_input_next_event(hal_input_t *in, hal_input_event_t *ev);

/* 非阻塞取下一帧 slider 位置。位置在 next_event 读到新帧时入队，不取也不影响导航。 */
bool hal_input_next_touch(hal_input_t *in, hal_input_touch_event_t *ev);
