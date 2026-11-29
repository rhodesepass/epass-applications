#include "hal_input_gestures.h"
#include <stdlib.h>

void hal_touch_cancel(hal_touch_gesture_t *s)
{
    s->blocked = true;
    s->remainder = 0;
}

hal_touch_action_t hal_touch_frame(hal_touch_gesture_t *s, bool down, int x,
                                  unsigned flags, uint32_t now, int step_length, int *steps)
{
    *steps = 0;
    if ((flags & (HAL_TOUCH_MULTI | HAL_TOUCH_CANCEL)) ||
        (down && !(flags & HAL_TOUCH_VALID))) hal_touch_cancel(s);
    if (!down) {
        /* 输入积压时，抬手帧可能先于下一次定时轮询送达。 */
        hal_touch_action_t action = hal_touch_tick(s, now);
        uint32_t elapsed = now - s->started;
        if (s->down && !s->blocked && !s->moved && !s->held &&
            elapsed >= HAL_TOUCH_TAP_MIN_MS && elapsed <= HAL_TOUCH_TAP_MAX_MS)
            action = HAL_TOUCH_CONFIRM;
        s->down = s->blocked = false;
        return action;
    }
    if (!s->down) {
        s->down = true;
        s->started = now;
        s->start = s->last = x;
        s->remainder = 0;
        s->moved = s->held = false;
        return HAL_TOUCH_NONE;
    }
    if (s->blocked) return HAL_TOUCH_NONE;
    int delta = x - s->last;
    s->last = x;
    if (abs(x - s->start) >= HAL_TOUCH_MOVE_SLOP) s->moved = true;
    s->remainder += delta;
    if (step_length <= 0) step_length = HAL_TOUCH_NAV_STEP;
    *steps = s->remainder / step_length;
    s->remainder -= *steps * step_length;
    return HAL_TOUCH_NONE;
}

hal_touch_action_t hal_touch_tick(hal_touch_gesture_t *s, uint32_t now)
{
    if (!s->down || s->blocked || s->moved || s->held ||
        (uint32_t)(now - s->started) < HAL_TOUCH_HOLD_MS) return HAL_TOUCH_NONE;
    s->held = true;
    return HAL_TOUCH_BACK;
}
