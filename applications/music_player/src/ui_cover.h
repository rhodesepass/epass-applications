#pragma once

#include <lvgl.h>

bool music_cover_load(lv_image_dsc_t *image, const char *path, unsigned extent, lv_color_t background);
void music_cover_clear(lv_image_dsc_t *image);
