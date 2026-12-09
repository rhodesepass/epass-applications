#pragma once
#include "hal_display.h"

int show_panel(hal_display_t *drm, hal_buffer_t *buffer, int layer);
int hide_panel(hal_display_t *drm, hal_buffer_t *buffer, int layer);
