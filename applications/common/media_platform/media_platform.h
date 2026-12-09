#pragma once

#include "hal_display.h"
#include "hal_input.h"
#include <lvgl.h>
#include <stdbool.h>

typedef struct {
    hal_display_t drm;
    hal_buffer_t buffers[2];
    lv_display_t *display;
    hal_input_t input;
    int width, height;
} media_platform_t;

bool media_platform_init(media_platform_t *platform, int (*init_input)(hal_input_t *));
void media_platform_destroy(media_platform_t *platform);
