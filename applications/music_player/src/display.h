#pragma once

#include "media_platform.h"

/* Call before the first LVGL refresh. Allocation failure keeps the default display. */
void music_display_init(media_platform_t *platform);
