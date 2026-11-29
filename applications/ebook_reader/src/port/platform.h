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
} ebook_platform_t;

bool ebook_platform_init(ebook_platform_t *platform);
void ebook_platform_destroy(ebook_platform_t *platform);
void ebook_platform_set_brightness(int level);
