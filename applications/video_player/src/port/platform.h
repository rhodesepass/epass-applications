#pragma once

#include "hal_display.h"
#include "hal_input.h"
#include <lvgl.h>
#include <stdbool.h>

typedef struct {
    hal_display_t drm;
    hal_buffer_t overlay;
    void *draw_buffer;
    bool mounted;
    lv_display_t *display;
    hal_input_t input;
    int width, height;          /* 整屏 */
} vp_platform_t;

bool vp_platform_init(vp_platform_t *platform);
void vp_platform_destroy(vp_platform_t *platform);

int vp_volume_load(void);
void vp_volume_save(int value);
int vp_backlight_get(void);
int vp_backlight_max(void);
bool vp_backlight_set(int level);
