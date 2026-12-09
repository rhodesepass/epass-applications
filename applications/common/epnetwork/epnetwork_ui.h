#pragma once

#include "media_ui.h"

typedef struct epnetwork_ui epnetwork_ui_t;

epnetwork_ui_t *epnetwork_ui_create(lv_obj_t *parent, int width);
/* Returns from update as soon as the connection requested in this view is ready. */
epnetwork_ui_t *epnetwork_ui_create_setup(lv_obj_t *parent, int width);
lv_obj_t *epnetwork_ui_qr_create(lv_obj_t *parent, int size, int margin);
void epnetwork_ui_destroy(epnetwork_ui_t *view);
/* Returns false when the user leaves. Call periodically with MEDIA_IDLE as needed. */
bool epnetwork_ui_update(epnetwork_ui_t *view, media_action_t action);
media_action_t epnetwork_ui_read_input(epnetwork_ui_t *view, hal_input_t *input);
