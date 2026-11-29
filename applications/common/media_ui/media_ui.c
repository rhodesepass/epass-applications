#include "media_ui.h"
#include <stdio.h>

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

void media_ui_init(media_ui_t *ui, int width)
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
