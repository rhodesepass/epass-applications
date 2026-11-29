#pragma once

#include "port/platform.h"

typedef struct d1s_guide d1s_guide_t;

lv_font_t *tutorial_body_font(int px);
d1s_guide_t *d1s_guide_create(tutorial_platform_t *platform, const char *base_dir);
bool d1s_guide_handle_key(d1s_guide_t *guide, tutorial_key_t key);
void d1s_guide_tick(d1s_guide_t *guide);
void d1s_guide_destroy(d1s_guide_t *guide);
