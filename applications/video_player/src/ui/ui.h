#pragma once

#include "port/platform.h"
#include "player/mediaplayer.h"
#include <stdbool.h>

typedef struct vp_ui vp_ui_t;

vp_ui_t *vp_ui_create(vp_platform_t *platform, mediaplayer_t *mp, int volume);
vp_ui_t *vp_ui_create_incompatible(vp_platform_t *platform,
                                   const char *reason_zh,
                                   const char *reason_en);
void vp_ui_destroy(vp_ui_t *ui);

void vp_ui_tick(vp_ui_t *ui);
bool vp_ui_should_exit(vp_ui_t *ui);
