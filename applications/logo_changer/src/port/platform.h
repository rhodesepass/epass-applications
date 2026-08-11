#pragma once

#include "hal_display.h"
#include "hal_input.h"
#include <lvgl.h>
#include <stdbool.h>

typedef enum {
    LOGO_KEY_NONE = 0,
    LOGO_KEY_PREV,
    LOGO_KEY_NEXT,
    LOGO_KEY_ENTER,
    LOGO_KEY_BACK
} logo_key_t;

typedef struct {
    hal_display_t drm;
    hal_buffer_t buffers[2];
    lv_display_t *display;
    hal_input_t input;
    int width, height;
} logo_platform_t;

bool logo_platform_init(logo_platform_t *platform);
void logo_platform_destroy(logo_platform_t *platform);
logo_key_t logo_platform_read_key(logo_platform_t *platform);
