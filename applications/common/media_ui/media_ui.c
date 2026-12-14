#include "media_ui.h"
#include <stdio.h>
#include <string.h>

#ifndef FONT_REGISTRY_DIR
#define FONT_REGISTRY_DIR "/usr/share/fonts/epass"
#endif
#ifndef FONT_BODY_PATH
#define FONT_BODY_PATH FONT_REGISTRY_DIR "/SourceHanSansSC-Regular.otf"
#endif

static bool light_theme(void)
{
    /* D1s 上 epass_cfg.bin v4 的磁盘前缀，止于 theme_id，不读取进程锁或尾部填充。 */
    uint64_t magic;
    uint32_t version;
    uint8_t theme;
    FILE *file = fopen("/root/.epass/epass_cfg.bin", "rb");
    if (!file) return false;
    bool light = fread(&magic, sizeof(magic), 1, file) == 1 &&
                 magic == UINT64_C(0x45504153434f4e46) &&
                 fread(&version, sizeof(version), 1, file) == 1 && version == 4 &&
                 fseek(file, 32, SEEK_SET) == 0 && fread(&theme, 1, 1, file) == 1 && theme == 1;
    fclose(file);
    return light;
}

int media_px(const media_ui_t *ui, int base)
{
    return base * ui->width / 360;
}

lv_font_t *media_font(int px)
{
    return lv_freetype_font_create(FONT_BODY_PATH, LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                   (uint32_t)px, LV_FREETYPE_FONT_STYLE_NORMAL);
}

void media_visible(lv_obj_t *obj, bool visible)
{
    if (visible) lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

lv_obj_t *media_panel(lv_obj_t *parent, lv_color_t color)
{
    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_remove_style_all(panel);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(panel, color, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    return panel;
}

void media_picker_init(media_picker_t *picker, const media_ui_t *ui, lv_obj_t *parent,
                       const lv_font_t *font)
{
    picker->first = 0;
    picker->panel = media_panel(parent, ui->surface);
    lv_obj_set_style_text_font(picker->panel, font, 0);
    lv_obj_set_style_border_width(picker->panel, media_px(ui, 1), 0);
    lv_obj_set_style_border_color(picker->panel, ui->neutral, 0);
    picker->focus = media_panel(picker->panel, ui->accent);
    for (int i = 0; i < MEDIA_PICKER_ROWS; ++i) {
        picker->rows[i] = lv_label_create(picker->panel);
        lv_obj_set_y(picker->rows[i], media_px(ui, i * 34 + 6));
        lv_obj_set_style_text_font(picker->rows[i], font, 0);
        lv_obj_set_style_text_align(picker->rows[i], LV_TEXT_ALIGN_CENTER, 0);
    }
}

void media_picker_show(media_picker_t *picker, const media_ui_t *ui, int right, int top,
                       int width, int count, int selected, media_picker_label_t label, void *context)
{
    media_visible(picker->panel, count > 0);
    if (!count) return;
    picker->first = LV_CLAMP(0, picker->first, LV_MAX(0, count - MEDIA_PICKER_ROWS));
    if (selected < picker->first) picker->first = selected;
    if (selected >= picker->first + MEDIA_PICKER_ROWS) picker->first = selected - MEDIA_PICKER_ROWS + 1;
    lv_obj_set_pos(picker->panel, media_px(ui, right - width), media_px(ui, top));
    lv_obj_set_size(picker->panel, media_px(ui, width), media_px(ui, 34 * LV_MIN(count, MEDIA_PICKER_ROWS) + 4));
    lv_obj_set_pos(picker->focus, media_px(ui, 2), media_px(ui, 2 + 34 * (selected - picker->first)));
    lv_obj_set_size(picker->focus, media_px(ui, width - 6), media_px(ui, 33));
    for (int i = 0; i < MEDIA_PICKER_ROWS; ++i) {
        char buffer[48];
        int item = picker->first + i;
        lv_obj_set_width(picker->rows[i], media_px(ui, width - 4));
        lv_obj_set_style_text_color(picker->rows[i], item == selected ? ui->on_accent : ui->text, 0);
        lv_label_set_text(picker->rows[i], item < count ? label(context, item, buffer, sizeof(buffer)) : "");
    }
}

static const char *const key_groups[] = {
    "abcdef", "ghijkl", "mnopqr", "stuvwx", "yz", "012345", "6789",
    "/.-_~:", "|&;<>=", "*?$!@#", "()[]{}", "'\"\\%^\x60", ",+"
};

int media_keyboard_group_count(void)
{
    return MEDIA_KEYBOARD_FIRST_GROUP + sizeof(key_groups) / sizeof(key_groups[0]);
}

int media_keyboard_char_count(int group)
{
    return (int)strlen(key_groups[group - MEDIA_KEYBOARD_FIRST_GROUP]);
}

char media_keyboard_char(int group, int index, bool uppercase)
{
    char c = key_groups[group - MEDIA_KEYBOARD_FIRST_GROUP][index];
    return uppercase && c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}

const char *media_keyboard_group_label(int group, bool uppercase, char *buffer, size_t size)
{
    static const char *const actions[] = {"执行", "空格", "退格", "Tab"};
    if (group == MEDIA_KEYBOARD_CASE) return uppercase ? "切小写" : "切大写";
    if (group < MEDIA_KEYBOARD_CASE) return actions[group];
    if (!size) return "";
    size_t count = LV_MIN((size_t)media_keyboard_char_count(group), size - 1);
    for (size_t i = 0; i < count; ++i)
        buffer[i] = media_keyboard_char(group, (int)i, uppercase);
    buffer[count] = '\0';
    return buffer;
}

void media_ui_palette(media_ui_t *ui, int width)
{
    bool light = light_theme();
    ui->width = width;
    ui->bg = lv_color_hex(light ? 0xf3ede2 : 0x0a0d13);
    ui->surface = lv_color_hex(light ? 0xfbf8f2 : 0x0f131b);
    ui->text = lv_color_hex(light ? 0x14130f : 0xeef1f5);
    ui->neutral = lv_color_hex(light ? 0xbdb6a6 : 0x2f3a4e);
    ui->muted = lv_color_hex(light ? 0x6b665a : 0x68768a);
    ui->accent = lv_color_hex(light ? 0xe8722a : 0xffa11f);
    ui->on_accent = lv_color_hex(0x14130f);
    ui->touch = lv_color_hex(light ? 0xfbf8f2 : 0x3f9dff);
}

void media_ui_init(media_ui_t *ui, int width)
{
    media_ui_palette(ui, width);
    bool light = light_theme();
    lv_theme_t *theme = lv_theme_default_init(lv_display_get_default(), ui->accent, ui->accent,
                                              !light, LV_FONT_DEFAULT);
    lv_display_set_theme(lv_display_get_default(), theme);
    lv_obj_set_style_bg_color(lv_screen_active(), ui->bg, 0);
    lv_obj_set_style_text_color(lv_screen_active(), ui->text, 0);

    media_touch_init(ui, lv_layer_sys(), width, ui->touch);
}

void media_touch_init(media_ui_t *ui, lv_obj_t *parent, int width, lv_color_t color)
{
    ui->width = width;
    ui->touch = color;
    ui->track = media_panel(parent, ui->touch);
    lv_obj_set_style_bg_opa(ui->track, LV_OPA_TRANSP, 0);
    lv_obj_set_pos(ui->track, media_px(ui, 350), media_px(ui, 112));
    lv_obj_set_size(ui->track, media_px(ui, 9), media_px(ui, 240));
    lv_obj_t *rail = media_panel(ui->track, ui->touch);
    lv_obj_set_pos(rail, media_px(ui, 2), 0);
    lv_obj_set_size(rail, media_px(ui, 5), media_px(ui, 240));
    lv_obj_set_style_bg_opa(rail, 64, 0);
    ui->fill = media_panel(ui->track, ui->touch);
    lv_obj_set_width(ui->fill, media_px(ui, 5));
    lv_obj_set_style_bg_opa(ui->fill, 235, 0);
    ui->point = media_panel(ui->track, ui->touch);
    lv_obj_set_size(ui->point, media_px(ui, 9), media_px(ui, 16));
    media_visible(ui->track, false);
    ui->position = ui->progress = -1;
}

static void fade(void *obj, int32_t opacity)
{
    lv_obj_set_style_opa(obj, opacity, 0);
}

static void fade_done(lv_anim_t *anim)
{
    if (!anim->end_value) media_visible(anim->var, false);
}

void media_touch_update(media_ui_t *ui, const hal_input_t *input)
{
    int position = 0;
    unsigned progress = 0;
    bool down = hal_input_slider_feedback(input, &position, &progress);
    if (down != ui->down) {
        int start = ui->down || !lv_obj_has_flag(ui->track, LV_OBJ_FLAG_HIDDEN)
                    ? lv_obj_get_style_opa(ui->track, 0) : 0;
        ui->down = down;
        media_visible(ui->track, true);
        lv_anim_delete(ui->track, fade);
        lv_anim_t anim;
        lv_anim_init(&anim);
        lv_anim_set_var(&anim, ui->track);
        lv_anim_set_exec_cb(&anim, fade);
        lv_anim_set_values(&anim, start, down ? 255 : 0);
        lv_anim_set_duration(&anim, 90);
        lv_anim_set_completed_cb(&anim, fade_done);
        lv_anim_start(&anim);
    }
    if (down && ui->position != position) {
        lv_obj_set_y(ui->point, position * media_px(ui, 224) / 1023);
        ui->position = position;
    }
    if (down && ui->progress != (int)progress) {
        int height = media_px(ui, 240) * progress / 100;
        lv_obj_set_pos(ui->fill, media_px(ui, 2), media_px(ui, 240) - height);
        lv_obj_set_height(ui->fill, height);
        ui->progress = (int)progress;
    }
}

media_action_t media_input(media_ui_t *ui, hal_input_t *input)
{
    hal_input_event_t ev;
    while (hal_input_next_event(input, &ev)) {
        if (!ev.pressed) continue;
        media_touch_update(ui, input);
        switch (ev.key) {
        case HAL_KEY_UP: return MEDIA_UP;
        case HAL_KEY_DOWN: return MEDIA_DOWN;
        case HAL_KEY_CONFIRM: return MEDIA_TAP;
        default: return MEDIA_HOLD;
        }
    }
    media_touch_update(ui, input);
    return MEDIA_IDLE;
}
