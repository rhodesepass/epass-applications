#include "ui.h"
#include "media_ui.h"
#include "player/media_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef enum { PLAYBACK, SEEK, MENU, ADJUST } view_t;
typedef enum { ROTATION, BRIGHTNESS, VOLUME, EXIT, ROW_COUNT } setting_t;

struct vp_ui {
    vp_platform_t *platform;
    mediaplayer_t *mp;
    media_ui_t media;
    lv_font_t *font;
    lv_obj_t *bar, *state, *time, *progress, *hint;
    lv_obj_t *menu, *rows[ROW_COUNT], *values[ROW_COUNT], *menu_hint;
    view_t view;
    setting_t selected;
    int angle, entry_value, brightness, original_brightness, max_brightness, volume;
    uint32_t activity, refreshed, origin, target;
    bool dirty, previewed, was_paused, audio, backlight_changed, should_exit;
};

static int px(vp_ui_t *ui, int base)
{
    return media_px(&ui->media, base);
}

static bool available(const vp_ui_t *ui, setting_t setting)
{
    if (setting == ROTATION && ui->mp->stream) return false;
    if (setting == VOLUME) return ui->audio;
    if (setting == BRIGHTNESS) return ui->original_brightness >= 0 && ui->max_brightness > 0;
    return true;
}

static void render_menu(vp_ui_t *ui)
{
    for (int i = 0; i < ROW_COUNT; ++i) {
        bool focus = (int)ui->selected == i;
        lv_obj_set_style_bg_color(ui->rows[i], focus ? ui->media.accent : ui->media.surface, 0);
        lv_obj_set_style_text_color(ui->rows[i], !available(ui, i) ? ui->media.muted :
                                    focus ? ui->media.on_accent : ui->media.text, 0);
    }
    lv_label_set_text_fmt(ui->values[ROTATION], "%d°", ui->angle);
    if (available(ui, BRIGHTNESS))
        lv_label_set_text_fmt(ui->values[BRIGHTNESS], "%d / %d", ui->brightness, ui->max_brightness);
    else lv_label_set_text_static(ui->values[BRIGHTNESS], "不可用");
    if (ui->audio) lv_label_set_text_fmt(ui->values[VOLUME], "%d%%", ui->volume);
    else lv_label_set_text_static(ui->values[VOLUME], "无可用音轨");
    lv_label_set_text_static(ui->menu_hint, ui->view == ADJUST ? "轻触确定　长按撤销" :
                                                                "轻触选择　长按收起");
}

static void show_controls(vp_ui_t *ui)
{
    ui->activity = lv_tick_get();
    media_visible(ui->bar, true);
}

static void refresh_bar(vp_ui_t *ui)
{
    uint32_t position_ms = ui->view == SEEK ? ui->target : mediaplayer_get_position_ms(ui->mp);
    uint32_t pos = position_ms / 1000;
    uint32_t duration_ms = mediaplayer_get_duration_ms(ui->mp);
    uint32_t duration = duration_ms / 1000;
    lv_label_set_text_static(ui->state, ui->view == SEEK ? "定位" :
                             ui->mp->stream && atomic_load(&ui->mp->stream->waiting) ? "缓冲" :
                             mediaplayer_get_paused(ui->mp) ? "暂停" : "播放");
    lv_label_set_text_fmt(ui->time, "%02u:%02u / %02u:%02u", pos/60, pos%60,
                          duration/60, duration%60);
    lv_bar_set_value(ui->progress, duration_ms ? (uint64_t)position_ms * 1000 / duration_ms : 0,
                     LV_ANIM_OFF);
}

static void seek_step(vp_ui_t *ui, bool forward)
{
    if (ui->view != SEEK) {
        ui->origin = ui->target = mediaplayer_get_position_ms(ui->mp);
        ui->was_paused = mediaplayer_get_paused(ui->mp);
        ui->previewed = false;
        mediaplayer_set_paused(ui->mp, true);
        ui->view = SEEK;
    }
    int64_t next = (int64_t)ui->target + (forward ? VP_SCRUB_STEP_MS : -VP_SCRUB_STEP_MS);
    int64_t end = mediaplayer_get_duration_ms(ui->mp);
    if (end > 0 && next >= end) next = end - 1;
    ui->target = next > 0 ? (uint32_t)next : 0;
    ui->dirty = true;
    show_controls(ui);
}

static void finish_seek(vp_ui_t *ui, bool cancel)
{
    if ((cancel && ui->previewed) || (!cancel && ui->dirty))
        mediaplayer_seek_ms(ui->mp, cancel ? ui->origin : ui->target);
    mediaplayer_set_paused(ui->mp, ui->was_paused);
    ui->view = PLAYBACK;
    show_controls(ui);
}

static void set_level(vp_ui_t *ui, int value)
{
    if (ui->selected == BRIGHTNESS) {
        if (vp_backlight_set(value)) {
            ui->brightness = value;
            ui->backlight_changed = true;
        }
    } else {
        ui->volume = value;
        mediaplayer_set_volume(ui->mp, value);
    }
}

static void adjust(vp_ui_t *ui, media_action_t action)
{
    if (action == MEDIA_UP || action == MEDIA_DOWN) {
        int step = action == MEDIA_UP ? 1 : -1;
        if (ui->selected == ROTATION) ui->angle = (ui->angle + 360 + step * 90) % 360;
        else if (ui->selected == VOLUME)
            set_level(ui, LV_CLAMP(0, ui->volume + step * 5, 100));
        else
            set_level(ui, LV_CLAMP(1, ui->brightness + step, ui->max_brightness));
    } else {
        if (ui->selected == ROTATION) {
            if (action == MEDIA_TAP) mediaplayer_set_rotation(ui->mp, ui->angle);
            else ui->angle = ui->entry_value;
        } else if (action == MEDIA_HOLD) set_level(ui, ui->entry_value);
        else if (ui->selected == VOLUME) vp_volume_save(ui->volume);
        ui->view = MENU;
    }
    render_menu(ui);
}

static void handle_action(vp_ui_t *ui, media_action_t action)
{
    if (ui->view == ADJUST) {
        adjust(ui, action);
    } else if (ui->view == MENU) {
        if (action == MEDIA_HOLD) {
            media_visible(ui->menu, false);
            ui->view = PLAYBACK;
            show_controls(ui);
        } else if (action == MEDIA_TAP) {
            if (ui->selected == EXIT) ui->should_exit = true;
            else {
                ui->entry_value = ui->selected == VOLUME ? ui->volume :
                                  ui->selected == BRIGHTNESS ? ui->brightness : ui->angle;
                ui->view = ADJUST;
            }
        } else {
            int dir = action == MEDIA_UP ? -1 : 1;
            do {
                ui->selected = ((int)ui->selected + dir + ROW_COUNT) % ROW_COUNT;
            } while (!available(ui, ui->selected));
        }
        render_menu(ui);
    } else if (action == MEDIA_UP || action == MEDIA_DOWN) {
        if (ui->mp->stream) show_controls(ui);
        else seek_step(ui, action == MEDIA_DOWN);
    } else if (ui->view == SEEK) {
        finish_seek(ui, action == MEDIA_HOLD);
    } else if (action == MEDIA_TAP) {
        mediaplayer_set_paused(ui->mp, !mediaplayer_get_paused(ui->mp));
        show_controls(ui);
    } else {
        ui->view = MENU;
        ui->selected = ui->mp->stream ? EXIT : ROTATION;
        ui->angle = mediaplayer_get_rotation(ui->mp);
        ui->audio = mediaplayer_has_audio(ui->mp);
        media_visible(ui->menu, true);
        media_visible(ui->bar, false);
        render_menu(ui);
    }
}

void vp_ui_tick(vp_ui_t *ui)
{
    media_action_t action = media_input(&ui->media, &ui->platform->input);
    if (!ui->mp) {
        if (action == MEDIA_TAP || action == MEDIA_HOLD) ui->should_exit = true;
        return;
    }
    if (action != MEDIA_IDLE) handle_action(ui, action);
    if (ui->mp->stream && atomic_load(&ui->mp->stream->waiting) && ui->view == PLAYBACK)
        show_controls(ui);
    uint32_t idle = lv_tick_elaps(ui->activity);
    if (ui->view == SEEK && !ui->media.down) {
        if (ui->dirty && idle >= VP_SCRUB_COMMIT_MS) {
            mediaplayer_seek_ms(ui->mp, ui->target);
            ui->previewed = true;
            ui->dirty = false;
        }
        if (idle >= VP_SCRUB_EXIT_MS) finish_seek(ui, false);
    }
    if (ui->view == PLAYBACK && !mediaplayer_get_paused(ui->mp) &&
        lv_tick_elaps(ui->activity) >= VP_BAR_AUTOHIDE_MS)
        media_visible(ui->bar, false);
    if (action != MEDIA_IDLE || lv_tick_elaps(ui->refreshed) >= 200) {
        ui->refreshed = lv_tick_get();
        mp_status_t status = mediaplayer_get_status(ui->mp);
        if (status == MP_STATUS_ERROR || status == MP_STATUS_STOPPED) ui->should_exit = true;
        if (!lv_obj_has_flag(ui->bar, LV_OBJ_FLAG_HIDDEN)) refresh_bar(ui);
        if (ui->view == MENU && ui->angle != mediaplayer_get_rotation(ui->mp)) {
            ui->angle = mediaplayer_get_rotation(ui->mp);
            render_menu(ui);
        }
    }
}

static vp_ui_t *create_base(vp_platform_t *platform)
{
    vp_ui_t *ui = calloc(1, sizeof(*ui));
    if (!ui) return NULL;
    ui->platform = platform;
    media_ui_init(&ui->media, platform->width);
    ui->font = media_font(px(ui, 15));
    if (ui->font) lv_obj_set_style_text_font(lv_screen_active(), ui->font, 0);
    lv_obj_remove_flag(lv_screen_active(), LV_OBJ_FLAG_SCROLLABLE);
    return ui;
}

vp_ui_t *vp_ui_create_incompatible(vp_platform_t *platform, const char *zh, const char *en)
{
    vp_ui_t *ui = create_base(platform);
    lv_font_t *notice_font;
    lv_obj_t *label;
    char text[512];
    if (!ui) return NULL;
    notice_font = media_font(px(ui, 22));
    if (notice_font) {
        if (ui->font) lv_freetype_font_delete(ui->font);
        ui->font = notice_font;
        lv_obj_set_style_text_font(lv_screen_active(), ui->font, 0);
    }
    media_format_notice(zh, en, ui->font != NULL, text, sizeof(text));
    label = lv_label_create(lv_screen_active());
    lv_obj_set_width(label, platform->width - px(ui, 48));
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(label, ui->media.text, 0);
    lv_obj_set_style_text_line_space(label, px(ui, 8), 0);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    return ui;
}

vp_ui_t *vp_ui_create(vp_platform_t *platform, mediaplayer_t *mp, int volume)
{
    vp_ui_t *ui = create_base(platform);
    if (!ui) return NULL;
    ui->mp = mp;
    ui->brightness = ui->original_brightness = vp_backlight_get();
    ui->max_brightness = vp_backlight_max();
    ui->volume = volume;
    lv_obj_t *root = lv_screen_active();
    lv_obj_set_style_bg_opa(root, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(lv_layer_bottom(), LV_OPA_TRANSP, 0);
    ui->bar = media_panel(root, ui->media.surface);
    lv_obj_set_size(ui->bar, platform->width, px(ui, 70));
    lv_obj_align(ui->bar, LV_ALIGN_BOTTOM_MID, 0, 0);
    ui->state = lv_label_create(ui->bar);
    lv_obj_set_style_text_color(ui->state, ui->media.accent, 0);
    lv_obj_align(ui->state, LV_ALIGN_TOP_LEFT, px(ui, 12), px(ui, 5));
    ui->time = lv_label_create(ui->bar);
    lv_obj_align(ui->time, LV_ALIGN_TOP_RIGHT, -px(ui, 12), px(ui, 5));
    ui->progress = lv_bar_create(ui->bar);
    lv_obj_set_size(ui->progress, px(ui, 336), px(ui, 3));
    lv_obj_align(ui->progress, LV_ALIGN_TOP_MID, 0, px(ui, 32));
    lv_obj_set_style_bg_color(ui->progress, ui->media.neutral, 0);
    lv_bar_set_range(ui->progress, 0, 1000);
    ui->hint = lv_label_create(ui->bar);
    lv_label_set_text_static(ui->hint, mp->stream ?
        "滑动查看进度　轻触播放／暂停　长按菜单" :
        "上下滑定位　轻触播放／暂停　长按打开菜单");
    lv_obj_align(ui->hint, LV_ALIGN_BOTTOM_MID, 0, -px(ui, 5));

    ui->menu = media_panel(root, ui->media.surface);
    lv_obj_set_size(ui->menu, px(ui, 196), px(ui, 236));
    lv_obj_set_pos(ui->menu, px(ui, 152), px(ui, 112));
    const char *names[ROW_COUNT] = { "旋转", "亮度", "音量", "退出播放" };
    for (int i = 0; i < ROW_COUNT; ++i) {
        lv_obj_t *row = ui->rows[i] = media_panel(ui->menu, ui->media.surface);
        lv_obj_set_size(row, px(ui, 196), px(ui, 48));
        lv_obj_set_y(row, px(ui, 50 * i));
        lv_obj_t *name = lv_label_create(row);
        lv_label_set_text_static(name, names[i]);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, px(ui, 10), 0);
        ui->values[i] = lv_label_create(row);
        lv_label_set_text_static(ui->values[i], "");
        lv_obj_align(ui->values[i], LV_ALIGN_RIGHT_MID, -px(ui, 10), 0);
    }
    ui->menu_hint = lv_label_create(ui->menu);
    lv_obj_align(ui->menu_hint, LV_ALIGN_BOTTOM_MID, 0, -px(ui, 6));
    media_visible(ui->menu, false);
    refresh_bar(ui);
    show_controls(ui);
    return ui;
}

bool vp_ui_should_exit(vp_ui_t *ui) { return ui->should_exit; }

void vp_ui_destroy(vp_ui_t *ui)
{
    if (!ui) return;
    if (ui->backlight_changed) vp_backlight_set(ui->original_brightness);
    lv_obj_clean(lv_screen_active());
    if (ui->font) lv_freetype_font_delete(ui->font);
    free(ui);
}
