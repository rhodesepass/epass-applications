#pragma once
#include "hal_input.h"
#include <lvgl.h>

typedef enum { MEDIA_IDLE, MEDIA_UP, MEDIA_DOWN, MEDIA_TAP, MEDIA_HOLD } media_action_t;
typedef struct {
    lv_color_t bg, surface, text, neutral, accent, on_accent, muted, touch;
    lv_obj_t *track, *fill, *point;
    int width, position, progress;
    bool down;
} media_ui_t;

void media_ui_init(media_ui_t *ui, int width);
void media_touch_init(media_ui_t *ui, lv_obj_t *parent, int width, lv_color_t color);
void media_touch_update(media_ui_t *ui, const hal_input_t *input);
lv_font_t *media_font(int px);
int media_px(const media_ui_t *ui, int base);
media_action_t media_input(media_ui_t *ui, hal_input_t *input);
lv_obj_t *media_panel(lv_obj_t *parent, lv_color_t color);
void media_visible(lv_obj_t *obj, bool visible);
