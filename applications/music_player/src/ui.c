#include "ui.h"
#include "ui_cover.h"

#include "media_ui.h"
#include <src/misc/cache/instance/lv_image_cache.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { NOW_PLAYING, MENU, QUEUE, SEEK, VOLUME, LYRICS } view_t;
enum { MENU_TOGGLE, MENU_PREV, MENU_NEXT, MENU_VOLUME, MENU_QUEUE, MENU_SEEK,
       MENU_LYRICS, MENU_EXIT, MENU_COUNT };
enum { LYRICS_PER_PAGE = 8, SEEK_STEP_MS = 10000, VOLUME_STEP = 5 };
/* 与主程序 screen_mainmenu 的五行窗口和触控条对齐。 */
enum { MENU_X = 152, MENU_TOP = 112, MENU_WIDTH = 196, ROW_HEIGHT = 48,
       ROW_STEP = 50, VISIBLE_ROWS = 5 };
static const char *const menu_names[MENU_COUNT] = {
    [MENU_PREV] = "上一首", [MENU_NEXT] = "下一首", [MENU_QUEUE] = "播放列表",
    [MENU_SEEK] = "跳转进度", [MENU_LYRICS] = "查看歌词", [MENU_EXIT] = "退出播放器"
};
typedef struct {
    lv_obj_t *row, *number, *name, *arrow;
    bool styled, active;
} popup_row_t;

struct music_ui {
    media_ui_t media;
    hal_input_t *input;
    music_track_name_t name;
    void *context;
    const music_metadata_t *metadata;
    size_t count, current, page_start;
    view_t view;
    int selected, progress, volume, volume_on_entry;
    music_audio_state_t state;
    uint32_t position, duration, seek_target;
    lv_image_dsc_t cover;
    lv_font_t *body_font, *title_font, *menu_font, *number_font;
    lv_obj_t *root, *count_label, *image, *disc, *title, *artist;
    lv_obj_t *lyric, *next_lyric, *status, *time, *bar;
    lv_obj_t *popup, *editor, *editor_title, *editor_value, *editor_bar;
    popup_row_t rows[VISIBLE_ROWS];
    view_t rendered_view;
    int first_row;
    lv_obj_t *sheet, *sheet_title, *page, *page_rows[LYRICS_PER_PAGE];
};

static int px(const music_ui_t *ui, int value)
{
    return media_px(&ui->media, value);
}

static void put(music_ui_t *ui, lv_obj_t *obj, int x, int y, int width, int height)
{
    lv_obj_set_pos(obj, px(ui, x), px(ui, y));
    lv_obj_set_size(obj, px(ui, width), px(ui, height));
}

static lv_obj_t *label(music_ui_t *ui, lv_obj_t *parent, int x, int y, int width,
                       lv_color_t color, lv_text_align_t align)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_pos(obj, px(ui, x), px(ui, y));
    lv_obj_set_width(obj, px(ui, width));
    lv_obj_set_style_text_color(obj, color, 0);
    lv_obj_set_style_text_align(obj, align, 0);
    lv_label_set_text_static(obj, "");
    return obj;
}

static void set_text(lv_obj_t *obj, const char *text)
{
    if (strcmp(lv_label_get_text(obj), text)) lv_label_set_text(obj, text);
}

static void make_artwork(music_ui_t *ui)
{
    lv_obj_t *art = media_panel(ui->root, ui->media.surface);
    put(ui, art, 64, 60, 232, 232);
    ui->disc = media_panel(art, ui->media.neutral);
    put(ui, ui->disc, 24, 24, 184, 184);
    lv_obj_set_style_radius(ui->disc, LV_RADIUS_CIRCLE, 0);
    for (int size = 158; size >= 102; size -= 28) {
        lv_obj_t *groove = media_panel(ui->disc, ui->media.bg);
        lv_obj_set_size(groove, px(ui, size), px(ui, size));
        lv_obj_set_style_radius(groove, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(groove, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(groove, px(ui, 1), 0);
        lv_obj_set_style_border_color(groove, ui->media.bg, 0);
        lv_obj_center(groove);
    }
    lv_obj_t *center = media_panel(ui->disc, ui->media.accent);
    lv_obj_set_size(center, px(ui, 66), px(ui, 66));
    lv_obj_set_style_radius(center, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(center);
    lv_obj_t *hole = media_panel(center, ui->media.bg);
    lv_obj_set_size(hole, px(ui, 10), px(ui, 10));
    lv_obj_set_style_radius(hole, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(hole);
    ui->image = lv_image_create(art);
    lv_obj_set_size(ui->image, lv_pct(100), lv_pct(100));
    lv_image_set_inner_align(ui->image, LV_IMAGE_ALIGN_CONTAIN);
    media_visible(ui->image, false);
}

static void make_popups(music_ui_t *ui)
{
    ui->popup = media_panel(ui->root, ui->media.surface);
    put(ui, ui->popup, MENU_X, MENU_TOP, MENU_WIDTH, (VISIBLE_ROWS - 1) * ROW_STEP + ROW_HEIGHT);
    lv_obj_set_style_bg_opa(ui->popup, LV_OPA_TRANSP, 0);
    for (int i = 0; i < VISIBLE_ROWS; ++i) {
        popup_row_t *row = &ui->rows[i];
        row->row = media_panel(ui->popup, ui->media.surface);
        put(ui, row->row, 0, i * ROW_STEP, MENU_WIDTH, ROW_HEIGHT);
        row->number = label(ui, row->row, 0, 0, 30, ui->media.muted, LV_TEXT_ALIGN_LEFT);
        if (ui->number_font) lv_obj_set_style_text_font(row->number, ui->number_font, 0);
        lv_obj_align(row->number, LV_ALIGN_LEFT_MID, px(ui, 12), 0);
        row->name = label(ui, row->row, 0, 0, 122, ui->media.text, LV_TEXT_ALIGN_LEFT);
        if (ui->menu_font) lv_obj_set_style_text_font(row->name, ui->menu_font, 0);
        lv_label_set_long_mode(row->name, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row->name, lv_obj_get_style_text_font(row->name, 0)->line_height);
        lv_obj_align(row->name, LV_ALIGN_LEFT_MID, px(ui, 42), 0);
        row->arrow = label(ui, row->row, 0, 0, 20, ui->media.text, LV_TEXT_ALIGN_LEFT);
        lv_label_set_text_static(row->arrow, "›");
        if (ui->menu_font) lv_obj_set_style_text_font(row->arrow, ui->menu_font, 0);
        lv_obj_align(row->arrow, LV_ALIGN_LEFT_MID, px(ui, 172), 0);
    }
    media_visible(ui->popup, false);

    ui->editor = media_panel(ui->root, ui->media.surface);
    put(ui, ui->editor, MENU_X, MENU_TOP, MENU_WIDTH, 96);
    lv_obj_set_style_border_color(ui->editor, ui->media.neutral, 0);
    lv_obj_set_style_border_width(ui->editor, px(ui, 1), 0);
    ui->editor_title = label(ui, ui->editor, 12, 10, MENU_WIDTH - 24, ui->media.text, LV_TEXT_ALIGN_LEFT);
    ui->editor_value = label(ui, ui->editor, 12, 38, MENU_WIDTH - 24, ui->media.accent, LV_TEXT_ALIGN_RIGHT);
    ui->editor_bar = lv_bar_create(ui->editor);
    put(ui, ui->editor_bar, 12, 76, MENU_WIDTH - 24, 5);
    lv_bar_set_range(ui->editor_bar, 0, 1000);
    lv_obj_set_style_bg_color(ui->editor_bar, ui->media.neutral, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ui->editor_bar, ui->media.accent, LV_PART_INDICATOR);
    media_visible(ui->editor, false);
}

static void make_lyrics_page(music_ui_t *ui)
{
    ui->sheet = media_panel(ui->root, ui->media.bg);
    lv_obj_set_size(ui->sheet, lv_pct(100), lv_pct(100));
    ui->sheet_title = label(ui, ui->sheet, 18, 25, 324, ui->media.text, LV_TEXT_ALIGN_LEFT);
    if (ui->title_font) lv_obj_set_style_text_font(ui->sheet_title, ui->title_font, 0);
    ui->page = media_panel(ui->sheet, ui->media.bg);
    put(ui, ui->page, 20, 87, 320, 529);
    lv_obj_add_flag(ui->page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(ui->page, LV_DIR_VER);
    lv_obj_set_flex_flow(ui->page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(ui->page, px(ui, 12), 0);
    for (int i = 0; i < LYRICS_PER_PAGE; ++i) {
        ui->page_rows[i] = lv_label_create(ui->page);
        lv_obj_set_width(ui->page_rows[i], lv_pct(100));
        lv_label_set_long_mode(ui->page_rows[i], LV_LABEL_LONG_WRAP);
    }
    media_visible(ui->sheet, false);
}

music_ui_t *music_ui_create(int width, int height, hal_input_t *input, size_t count,
                            music_track_name_t name, void *context)
{
    if (!input || !name || !count || count > INT_MAX) return NULL;
    music_ui_t *ui = calloc(1, sizeof(*ui));
    if (!ui) return NULL;
    ui->input = input;
    ui->count = count;
    ui->name = name;
    ui->context = context;
    ui->progress = -1;
    media_ui_init(&ui->media, width);
    ui->body_font = media_font(px(ui, 16));
    ui->title_font = media_font(px(ui, 25));
    ui->menu_font = media_font(px(ui, 20));
    ui->number_font = media_font(px(ui, 13));
    ui->root = media_panel(lv_screen_active(), ui->media.bg);
    lv_obj_set_size(ui->root, width, height);
    lv_obj_set_style_text_color(ui->root, ui->media.text, 0);
    if (ui->body_font) lv_obj_set_style_text_font(ui->root, ui->body_font, 0);
    lv_obj_t *heading = label(ui, ui->root, 18, 15, 190, ui->media.text, LV_TEXT_ALIGN_LEFT);
    lv_label_set_text_static(heading, "音乐播放器");
    ui->count_label = label(ui, ui->root, 200, 15, 142, ui->media.muted, LV_TEXT_ALIGN_RIGHT);
    make_artwork(ui);
    ui->title = label(ui, ui->root, 18, 309, 324, ui->media.text, LV_TEXT_ALIGN_CENTER);
    if (ui->title_font) lv_obj_set_style_text_font(ui->title, ui->title_font, 0);
    lv_label_set_long_mode(ui->title, LV_LABEL_LONG_SCROLL_CIRCULAR);
    ui->artist = label(ui, ui->root, 20, 350, 320, ui->media.muted, LV_TEXT_ALIGN_CENTER);
    lv_label_set_long_mode(ui->artist, LV_LABEL_LONG_SCROLL_CIRCULAR);
    ui->lyric = label(ui, ui->root, 20, 406, 320, ui->media.text, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_height(ui->lyric, px(ui, 59));
    lv_label_set_long_mode(ui->lyric, LV_LABEL_LONG_WRAP);
    ui->next_lyric = label(ui, ui->root, 20, 474, 320, ui->media.muted, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_height(ui->next_lyric, px(ui, 40));
    lv_label_set_long_mode(ui->next_lyric, LV_LABEL_LONG_WRAP);

    lv_obj_t *footer = media_panel(ui->root, ui->media.surface);
    lv_obj_set_size(footer, width, px(ui, 65));
    lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, 0);
    ui->status = label(ui, footer, 18, 10, 135, ui->media.accent, LV_TEXT_ALIGN_LEFT);
    ui->time = label(ui, footer, 151, 10, 191, ui->media.text, LV_TEXT_ALIGN_RIGHT);
    ui->bar = lv_bar_create(footer);
    put(ui, ui->bar, 18, 46, 324, 5);
    lv_bar_set_range(ui->bar, 0, 1000);
    lv_obj_set_style_bg_color(ui->bar, ui->media.neutral, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ui->bar, ui->media.accent, LV_PART_INDICATOR);
    make_popups(ui);
    make_lyrics_page(ui);
    return ui;
}

static void set_cover(music_ui_t *ui, const char *path)
{
    if (ui->cover.data) {
        lv_image_set_src(ui->image, NULL);
        lv_image_cache_drop(&ui->cover);
        music_cover_clear(&ui->cover);
    }
    bool loaded = music_cover_load(&ui->cover, path, px(ui, 232), ui->media.surface);
    if (loaded) lv_image_set_src(ui->image, &ui->cover);
    media_visible(ui->disc, !loaded);
    media_visible(ui->image, loaded);
}

static void set_scrolling(music_ui_t *ui, bool enabled)
{
    /* LVGL creates scrolling animations when it finishes laying out changed labels. */
    if (!enabled) lv_obj_update_layout(ui->root);
    lv_obj_t *labels[] = {ui->title, ui->artist};
    for (size_t i = 0; i < 2; ++i) {
        lv_anim_t *anim = lv_anim_get(labels[i], NULL);
        if (!anim) continue;
        if (enabled) lv_anim_resume(anim);
        else lv_anim_pause(anim);
    }
}

static void set_view(music_ui_t *ui, view_t view)
{
    if ((ui->view == NOW_PLAYING) != (view == NOW_PLAYING))
        set_scrolling(ui, view == NOW_PLAYING);
    ui->view = view;
    media_visible(ui->popup, view == MENU || view == QUEUE);
    media_visible(ui->editor, view == VOLUME || view == SEEK);
    media_visible(ui->sheet, view == LYRICS);
}

static const char *item_name(music_ui_t *ui, int index, char *buffer, size_t size)
{
    if (ui->view == QUEUE) return ui->name(ui->context, (size_t)index);
    if (index == MENU_TOGGLE) {
        if (ui->state == MUSIC_PLAYING) return "暂停播放";
        if (ui->state == MUSIC_ENDED) return "重新播放";
        if (ui->state == MUSIC_ERROR) return "重试播放";
        return "继续播放";
    }
    if (index == MENU_VOLUME) {
        snprintf(buffer, size, "音量  %d%%", ui->volume);
        return buffer;
    }
    return menu_names[index];
}

static void render_menu(music_ui_t *ui)
{
    int count = ui->view == MENU ? MENU_COUNT : (int)ui->count;
    int first = LV_CLAMP(0, ui->selected - VISIBLE_ROWS / 2, LV_MAX(0, count - VISIBLE_ROWS));
    bool changed = ui->rendered_view != ui->view || ui->first_row != first;
    bool dark = lv_color_luminance(ui->media.bg) < 128;
    for (int i = 0; i < VISIBLE_ROWS; ++i) {
        int index = first + i;
        popup_row_t *row = &ui->rows[i];
        if (changed) media_visible(row->row, index < count);
        if (index >= count) continue;
        char value[32];
        if (changed) {
            lv_label_set_text_fmt(row->number, "%02d", index + 1);
            lv_label_set_text(row->name, item_name(ui, index, value, sizeof(value)));
        } else if (ui->view == MENU && (index == MENU_TOGGLE || index == MENU_VOLUME)) {
            set_text(row->name, item_name(ui, index, value, sizeof(value)));
        }
        bool active = index == ui->selected;
        if (row->styled && row->active == active) continue;
        row->styled = true;
        row->active = active;
        lv_color_t bg = dark ? (active ? ui->media.surface : ui->media.bg)
                             : (active ? ui->media.accent : ui->media.surface);
        lv_obj_set_style_bg_color(row->row, bg, 0);
        lv_obj_set_style_bg_opa(row->row, dark ? (active ? 225 : 209) : (active ? 255 : 245), 0);
        lv_obj_set_style_outline_color(row->row, dark ? ui->media.accent : ui->media.text, 0);
        lv_obj_set_style_outline_width(row->row, active ? px(ui, 2) : 0, 0);
        lv_obj_set_style_outline_pad(row->row, -px(ui, 2), 0);
        media_visible(row->arrow, active);
    }
    ui->rendered_view = ui->view;
    ui->first_row = first;
}

static void open_menu(music_ui_t *ui, view_t view, int selected)
{
    ui->selected = selected;
    set_view(ui, view);
    render_menu(ui);
}

static void render_editor(music_ui_t *ui)
{
    char value[48];
    int progress;
    if (ui->view == VOLUME) {
        set_text(ui->editor_title, "音量");
        snprintf(value, sizeof(value), "%d%%", ui->volume);
        progress = ui->volume * 10;
    } else {
        uint32_t pos = ui->seek_target / 1000, end = ui->duration / 1000;
        set_text(ui->editor_title, "跳转进度");
        snprintf(value, sizeof(value), "%u:%02u / %u:%02u", pos / 60, pos % 60, end / 60, end % 60);
        progress = ui->duration ? (int)((uint64_t)ui->seek_target * 1000 / ui->duration) : 0;
    }
    set_text(ui->editor_value, value);
    lv_bar_set_value(ui->editor_bar, progress, LV_ANIM_OFF);
}

void music_ui_set_track(music_ui_t *ui, size_t index, const music_metadata_t *metadata)
{
    ui->current = index;
    ui->metadata = metadata;
    if (ui->view == SEEK || ui->view == LYRICS) set_view(ui, NOW_PLAYING);
    lv_label_set_text_fmt(ui->count_label, "%zu / %zu", index + 1, ui->count);
    const char *name = ui->name(ui->context, index);
    lv_label_set_text(ui->title, metadata && metadata->title && *metadata->title ?
                      metadata->title : name);
    lv_label_set_text(ui->artist, metadata && metadata->artist ? metadata->artist : "");
    /* A track change can recreate label animations while the menu stays open. */
    if (ui->view != NOW_PLAYING) set_scrolling(ui, false);
    set_cover(ui, metadata ? metadata->cover_path : NULL);
}

void music_ui_update(music_ui_t *ui, uint32_t position_ms, uint32_t duration_ms,
                     music_audio_state_t state, int volume, const char *error)
{
    bool menu_changed = ui->state != state || ui->volume != volume;
    ui->state = state;
    ui->volume = volume;
    if (ui->view == MENU && menu_changed) render_menu(ui);
    ui->position = position_ms;
    ui->duration = duration_ms;
    uint32_t shown = ui->view == SEEK ? ui->seek_target : position_ms;
    uint32_t t = shown / 1000, total = duration_ms / 1000;
    char clock[56];
    if (duration_ms)
        snprintf(clock, sizeof(clock), "%u:%02u / %u:%02u", t / 60, t % 60, total / 60, total % 60);
    else
        snprintf(clock, sizeof(clock), "%u:%02u / --:--", t / 60, t % 60);
    set_text(ui->time, clock);
    int progress = duration_ms ? (int)((uint64_t)LV_MIN(shown, duration_ms) * 1000 / duration_ms) : 0;
    if (progress != ui->progress) {
        lv_bar_set_value(ui->bar, progress, LV_ANIM_OFF);
        ui->progress = progress;
    }
    static const char *const states[] = {
        [MUSIC_PLAYING] = "播放中", [MUSIC_PAUSED] = "已暂停", [MUSIC_ENDED] = "已播完", [MUSIC_ERROR] = "播放失败"
    };
    set_text(ui->status, ui->view == SEEK ? "跳转进度" : states[state]);
    const music_metadata_t *m = ui->metadata;
    const char *line = "暂无歌词", *next = "";
    if (error) line = error;
    else if (m && m->lyric_count) {
        int active = m->lyrics_timed ? music_metadata_lyric_index(m, shown) : 0;
        line = active >= 0 ? m->lyrics[active].text : "";
        if ((size_t)(active + 1) < m->lyric_count) next = m->lyrics[active + 1].text;
    }
    set_text(ui->lyric, line);
    set_text(ui->next_lyric, next);
}

static void render_lyrics_page(music_ui_t *ui)
{
    const music_metadata_t *m = ui->metadata;
    size_t count = m ? m->lyric_count : 0;
    if (count) {
        lv_label_set_text_fmt(ui->sheet_title, "歌词　%zu / %zu", ui->page_start / LYRICS_PER_PAGE + 1,
                              (count + LYRICS_PER_PAGE - 1) / LYRICS_PER_PAGE);
    } else {
        lv_label_set_text_static(ui->sheet_title, "歌词");
    }
    for (int i = 0; i < LYRICS_PER_PAGE; ++i) {
        size_t index = ui->page_start + (size_t)i;
        media_visible(ui->page_rows[i], index < count || (!count && !i));
        lv_label_set_text(ui->page_rows[i], index < count ? m->lyrics[index].text : !i ? "暂无歌词" : "");
    }
    lv_obj_update_layout(ui->page);
    lv_obj_scroll_to_y(ui->page, 0, LV_ANIM_OFF);
}

static void turn_lyrics_page(music_ui_t *ui, bool forward)
{
    int remaining = forward ? lv_obj_get_scroll_bottom(ui->page) : lv_obj_get_scroll_top(ui->page);
    if (remaining > 0) {
        int step = LV_MIN(remaining, lv_obj_get_height(ui->page) - px(ui, 30));
        lv_obj_scroll_by_bounded(ui->page, 0, forward ? -step : step, LV_ANIM_OFF);
        return;
    }
    size_t count = ui->metadata ? ui->metadata->lyric_count : 0;
    if (forward && ui->page_start + LYRICS_PER_PAGE < count) {
        ui->page_start += LYRICS_PER_PAGE;
        render_lyrics_page(ui);
    } else if (!forward && ui->page_start >= LYRICS_PER_PAGE) {
        ui->page_start -= LYRICS_PER_PAGE;
        render_lyrics_page(ui);
        lv_obj_scroll_to_y(ui->page, LV_MAX(0, lv_obj_get_scroll_bottom(ui->page)), LV_ANIM_OFF);
    }
}

static music_command_t choose(music_ui_t *ui)
{
    music_command_t command = {0};
    if (ui->view == QUEUE) {
        command.action = MUSIC_SELECT;
        command.index = (size_t)ui->selected;
        set_view(ui, NOW_PLAYING);
        return command;
    }
    switch (ui->selected) {
    case MENU_TOGGLE: command.action = MUSIC_TOGGLE; break;
    case MENU_PREV: command.action = MUSIC_PREV; break;
    case MENU_NEXT: command.action = MUSIC_NEXT; break;
    case MENU_QUEUE:
        open_menu(ui, QUEUE, (int)ui->current);
        break;
    case MENU_SEEK:
        if (ui->duration) {
            ui->seek_target = LV_MIN(ui->position, ui->duration);
            set_view(ui, SEEK);
            render_editor(ui);
        }
        break;
    case MENU_VOLUME:
        ui->volume_on_entry = ui->volume;
        set_view(ui, VOLUME);
        render_editor(ui);
        break;
    case MENU_LYRICS: {
        int active = ui->metadata && ui->metadata->lyrics_timed ?
                     music_metadata_lyric_index(ui->metadata, ui->position) : 0;
        ui->page_start = (size_t)LV_MAX(active, 0) / LYRICS_PER_PAGE * LYRICS_PER_PAGE;
        set_view(ui, LYRICS);
        render_lyrics_page(ui);
        break;
    }
    case MENU_EXIT: command.action = MUSIC_EXIT; break;
    }
    return command;
}

music_command_t music_ui_input(music_ui_t *ui)
{
    music_command_t command = {0};
    media_action_t action = media_input(&ui->media, ui->input);
    if (action == MEDIA_IDLE) return command;
    bool up = action == MEDIA_UP, down = action == MEDIA_DOWN;
    switch (ui->view) {
    case NOW_PLAYING:
        if (action == MEDIA_TAP || action == MEDIA_HOLD) open_menu(ui, MENU, MENU_TOGGLE);
        break;
    case SEEK:
        if (up || down) {
            int64_t next = (int64_t)ui->seek_target + (down ? SEEK_STEP_MS : -SEEK_STEP_MS);
            ui->seek_target = (uint32_t)LV_CLAMP(0, next, (int64_t)ui->duration);
            render_editor(ui);
        } else {
            if (action == MEDIA_TAP) {
                command.action = MUSIC_SEEK;
                command.position_ms = ui->seek_target;
            }
            open_menu(ui, MENU, MENU_SEEK);
        }
        break;
    case VOLUME:
        if (up || down) {
            int next = LV_CLAMP(0, ui->volume + (up ? VOLUME_STEP : -VOLUME_STEP), 100);
            if (next == ui->volume) break;
            ui->volume = next;
            render_editor(ui);
        } else {
            if (action == MEDIA_HOLD) ui->volume = ui->volume_on_entry;
            command.save_volume = action == MEDIA_TAP;
            open_menu(ui, MENU, MENU_VOLUME);
        }
        command.action = MUSIC_VOLUME;
        command.volume = ui->volume;
        break;
    case MENU:
    case QUEUE:
        if (up || down) {
            int count = ui->view == MENU ? MENU_COUNT : (int)ui->count;
            int next = LV_CLAMP(0, ui->selected + (up ? -1 : 1), count - 1);
            if (next != ui->selected) {
                ui->selected = next;
                render_menu(ui);
            }
        } else if (action == MEDIA_TAP) {
            command = choose(ui);
        } else if (ui->view == QUEUE) {
            open_menu(ui, MENU, MENU_QUEUE);
        } else {
            set_view(ui, NOW_PLAYING);
        }
        break;
    case LYRICS:
        if (up || down) turn_lyrics_page(ui, down);
        else open_menu(ui, MENU, MENU_LYRICS);
        break;
    }
    return command;
}

void music_ui_destroy(music_ui_t *ui)
{
    if (!ui) return;
    set_cover(ui, NULL);
    lv_obj_delete(ui->media.track);
    lv_obj_delete(ui->root);
    if (ui->number_font) lv_freetype_font_delete(ui->number_font);
    if (ui->menu_font) lv_freetype_font_delete(ui->menu_font);
    if (ui->title_font) lv_freetype_font_delete(ui->title_font);
    if (ui->body_font) lv_freetype_font_delete(ui->body_font);
    free(ui);
}
