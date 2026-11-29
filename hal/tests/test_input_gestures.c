#include "hal_input_gestures.h"

#include <assert.h>
#include <stdio.h>

static void frame(hal_touch_gesture_t *s, bool down, int x, unsigned flags,
                  uint32_t now, hal_touch_action_t action, int expected_steps)
{
    int steps = 123;
    assert(hal_touch_frame(s, down, x, flags, now, 0, &steps) == action);
    assert(steps == expected_steps);
}

static void press(hal_touch_gesture_t *s, int x, uint32_t now)
{
    frame(s, true, x, HAL_TOUCH_VALID, now, HAL_TOUCH_NONE, 0);
}

static void release(hal_touch_gesture_t *s, uint32_t now,
                    hal_touch_action_t action)
{
    frame(s, false, 0, 0, now, action, 0);
}

static void test_tap_boundaries(void)
{
    const uint32_t durations[] = {0, 1, 29, 30, 31, 349, 350, 351, 599, 600};
    hal_touch_gesture_t s = {0};
    for (unsigned i = 0; i < sizeof(durations) / sizeof(durations[0]); ++i) {
        uint32_t duration = durations[i];
        press(&s, 512, 1000);
        release(&s, 1000 + duration,
                duration >= 30 && duration <= 350
                    ? HAL_TOUCH_CONFIRM : duration >= 600 ? HAL_TOUCH_BACK : HAL_TOUCH_NONE);
        release(&s, 2000, HAL_TOUCH_NONE);
        assert(hal_touch_tick(&s, 3000) == HAL_TOUCH_NONE);
    }
}

static void test_hold_once(void)
{
    hal_touch_gesture_t s = {0};
    press(&s, 512, 100);
    assert(hal_touch_tick(&s, 699) == HAL_TOUCH_NONE);
    assert(hal_touch_tick(&s, 700) == HAL_TOUCH_BACK);
    assert(hal_touch_tick(&s, 701) == HAL_TOUCH_NONE);
    assert(hal_touch_tick(&s, 1300) == HAL_TOUCH_NONE);
    release(&s, 1400, HAL_TOUCH_NONE);
    press(&s, 512, 1500);
    release(&s, 1530, HAL_TOUCH_CONFIRM);
}

static void test_navigation(void)
{
    hal_touch_gesture_t s = {0};
    press(&s, 100, 0);
    frame(&s, true, 259, HAL_TOUCH_VALID, 10, HAL_TOUCH_NONE, 0);
    frame(&s, true, 260, HAL_TOUCH_VALID, 20, HAL_TOUCH_NONE, 1);
    frame(&s, true, 750, HAL_TOUCH_VALID, 30, HAL_TOUCH_NONE, 3);
    frame(&s, true, 899, HAL_TOUCH_VALID, 40, HAL_TOUCH_NONE, 0);
    frame(&s, true, 900, HAL_TOUCH_VALID, 50, HAL_TOUCH_NONE, 1);
    frame(&s, true, 579, HAL_TOUCH_VALID, 60, HAL_TOUCH_NONE, -2);
    frame(&s, true, 421, HAL_TOUCH_VALID, 70, HAL_TOUCH_NONE, 0);
    frame(&s, true, 420, HAL_TOUCH_VALID, 80, HAL_TOUCH_NONE, -1);
    assert(hal_touch_tick(&s, 600) == HAL_TOUCH_NONE);
    release(&s, 650, HAL_TOUCH_NONE);

    press(&s, 900, 1000);
    frame(&s, true, 410, HAL_TOUCH_VALID, 1010, HAL_TOUCH_NONE, -3);
    frame(&s, true, 260, HAL_TOUCH_VALID, 1020, HAL_TOUCH_NONE, -1);
    release(&s, 1100, HAL_TOUCH_NONE);
}

static void test_motion_slop(void)
{
    for (int direction = -1; direction <= 1; direction += 2) {
        hal_touch_gesture_t s = {0};
        press(&s, 512, 0);
        frame(&s, true, 512 + direction * 31, HAL_TOUCH_VALID, 10,
              HAL_TOUCH_NONE, 0);
        release(&s, 30, HAL_TOUCH_CONFIRM);

        press(&s, 512, 100);
        frame(&s, true, 512 + direction * 32, HAL_TOUCH_VALID, 110,
              HAL_TOUCH_NONE, 0);
        frame(&s, true, 512, HAL_TOUCH_VALID, 120, HAL_TOUCH_NONE, 0);
        release(&s, 130, HAL_TOUCH_NONE);

        press(&s, 512, 200);
        frame(&s, true, 512 + direction * 32, HAL_TOUCH_VALID, 210,
              HAL_TOUCH_NONE, 0);
        frame(&s, true, 512, HAL_TOUCH_VALID, 220, HAL_TOUCH_NONE, 0);
        assert(hal_touch_tick(&s, 800) == HAL_TOUCH_NONE);
        release(&s, 900, HAL_TOUCH_NONE);
    }
}

static void test_contaminated_gesture(void)
{
    const unsigned flags[] = {
        HAL_TOUCH_VALID | HAL_TOUCH_MULTI,
        0,
        HAL_TOUCH_VALID | HAL_TOUCH_CANCEL
    };
    for (unsigned i = 0; i < sizeof(flags) / sizeof(flags[0]); ++i) {
        hal_touch_gesture_t s = {0};
        press(&s, 200, 0);
        frame(&s, true, 201, flags[i], 10, HAL_TOUCH_NONE, 0);
        frame(&s, true, 900, HAL_TOUCH_VALID, 20, HAL_TOUCH_NONE, 0);
        release(&s, 30, HAL_TOUCH_NONE);

        press(&s, 200, 100);
        frame(&s, true, 201, flags[i], 110, HAL_TOUCH_NONE, 0);
        assert(hal_touch_tick(&s, 700) == HAL_TOUCH_NONE);
        release(&s, 800, HAL_TOUCH_NONE);
        press(&s, 200, 900);
        release(&s, 930, HAL_TOUCH_CONFIRM);
    }
}

static void test_cancel_until_release(void)
{
    hal_touch_gesture_t s = {0};
    press(&s, 200, 0);
    frame(&s, true, 350, HAL_TOUCH_VALID, 10, HAL_TOUCH_NONE, 0);
    hal_touch_cancel(&s);
    frame(&s, true, 900, HAL_TOUCH_VALID, 20, HAL_TOUCH_NONE, 0);
    assert(hal_touch_tick(&s, 600) == HAL_TOUCH_NONE);
    release(&s, 700, HAL_TOUCH_NONE);
    press(&s, 200, 800);
    frame(&s, true, 210, HAL_TOUCH_VALID, 810, HAL_TOUCH_NONE, 0);
    release(&s, 830, HAL_TOUCH_CONFIRM);

    hal_touch_cancel(&s);
    press(&s, 200, 900);
    release(&s, 930, HAL_TOUCH_NONE);
    press(&s, 200, 1000);
    release(&s, 1030, HAL_TOUCH_CONFIRM);
}

static void test_time_wrap(void)
{
    hal_touch_gesture_t s = {0};
    uint32_t start = UINT32_MAX - 15;
    press(&s, 512, start);
    release(&s, start + 30u, HAL_TOUCH_CONFIRM);
    press(&s, 512, start);
    release(&s, start + 350u, HAL_TOUCH_CONFIRM);
    press(&s, 512, start);
    assert(hal_touch_tick(&s, start + 599u) == HAL_TOUCH_NONE);
    assert(hal_touch_tick(&s, start + 600u) == HAL_TOUCH_BACK);
    assert(hal_touch_tick(&s, start + 601u) == HAL_TOUCH_NONE);
    release(&s, start + 700u, HAL_TOUCH_NONE);
}

int main(void)
{
    test_tap_boundaries();
    test_hold_once();
    test_navigation();
    test_motion_slop();
    test_contaminated_gesture();
    test_cancel_until_release();
    test_time_wrap();
    puts("input gesture tests passed");
    return 0;
}
