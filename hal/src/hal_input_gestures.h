#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
    HAL_TOUCH_VALID = 1, HAL_TOUCH_MULTI = 2, HAL_TOUCH_CANCEL = 4,
    HAL_TOUCH_TAP_MIN_MS = 30, HAL_TOUCH_TAP_MAX_MS = 350,
    HAL_TOUCH_HOLD_MS = 600, HAL_TOUCH_MOVE_SLOP = 32,
    HAL_TOUCH_NAV_STEP = 160
};

typedef enum {
    HAL_TOUCH_NONE, HAL_TOUCH_CONFIRM, HAL_TOUCH_BACK
} hal_touch_action_t;

typedef struct {
    bool down, blocked, moved, held;
    int start, last, remainder;
    uint32_t started;
} hal_touch_gesture_t;

void hal_touch_cancel(hal_touch_gesture_t *s);
hal_touch_action_t hal_touch_frame(hal_touch_gesture_t *s, bool down, int x,
                                  unsigned flags, uint32_t now, int step_length, int *steps);
hal_touch_action_t hal_touch_tick(hal_touch_gesture_t *s, uint32_t now);
