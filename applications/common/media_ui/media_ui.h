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

enum { MEDIA_PICKER_ROWS = 7 };
typedef struct {
    lv_obj_t *panel, *focus, *rows[MEDIA_PICKER_ROWS];
    int first;
} media_picker_t;
typedef const char *(*media_picker_label_t)(void *context, int index, char *buffer, size_t size);

enum {
    MEDIA_KEYBOARD_ENTER, MEDIA_KEYBOARD_SPACE, MEDIA_KEYBOARD_BACKSPACE,
    MEDIA_KEYBOARD_TAB, MEDIA_KEYBOARD_CASE, MEDIA_KEYBOARD_FIRST_GROUP
};

void media_ui_palette(media_ui_t *ui, int width);
void media_ui_init(media_ui_t *ui, int width);
void media_touch_init(media_ui_t *ui, lv_obj_t *parent, int width, lv_color_t color);
void media_touch_update(media_ui_t *ui, const hal_input_t *input);
lv_font_t *media_font(int px);
int media_px(const media_ui_t *ui, int base);
media_action_t media_input(media_ui_t *ui, hal_input_t *input);
lv_obj_t *media_panel(lv_obj_t *parent, lv_color_t color);
void media_visible(lv_obj_t *obj, bool visible);
void media_picker_init(media_picker_t *picker, const media_ui_t *ui, lv_obj_t *parent,
                       const lv_font_t *font);
void media_picker_show(media_picker_t *picker, const media_ui_t *ui, int right, int top,
                       int width, int count, int selected, media_picker_label_t label, void *context);
int media_keyboard_group_count(void);
int media_keyboard_char_count(int group);
char media_keyboard_char(int group, int index, bool uppercase);
const char *media_keyboard_group_label(int group, bool uppercase, char *buffer, size_t size);
