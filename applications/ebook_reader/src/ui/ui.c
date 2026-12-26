#include "ui.h"
#include "media_ui.h"
#include "hal_run.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define UI_MAX_LIST_ITEMS EBOOK_MAX_BOOKMARKS

typedef enum {
    VIEW_READER,
    VIEW_MENU,
    VIEW_JUMP,
    VIEW_BOOKMARK_GOTO,
    VIEW_BOOKMARK_DELETE,
    VIEW_BRIGHTNESS,
    VIEW_FONT,
    VIEW_EXIT_CONFIRM,
    VIEW_SAVE_FAILED
} view_t;

struct ebook_ui {
    media_ui_t media;
    media_platform_t *platform;
    ebook_document_t *document;
    ebook_state_t *state;

    lv_obj_t *body;
    lv_obj_t *status;
    lv_obj_t *page_label;

    lv_obj_t *list;
    lv_obj_t *list_buttons[UI_MAX_LIST_ITEMS];
    int list_count;

    lv_obj_t *msgbox;
    lv_obj_t *value_label;
    lv_obj_t *slider;
    lv_obj_t *roller;

    lv_style_t style_item;
    lv_style_t style_item_focused;

    lv_font_t *font;    /* 正文字体，跟随“字号”设置 */
    lv_font_t *ui_font; /* 界面字体，固定大小，不随正文字号变化 */
    lv_font_t *preview_font;
    int line_space;
    view_t view;
    int menu_index;
    int selection;
    size_t jump_page;
    bool should_exit;
    bool retry_exit;
};

static const char *menu_items[] = {
    "跳页", "添加书签", "浏览/跳转书签", "删除书签",
    "亮度", "字号", "返回阅读"
};
#define MENU_ITEM_COUNT ((int)(sizeof(menu_items) / sizeof(menu_items[0])))

static int scaled(const ebook_ui_t *ui, int base)
{
    int value = base * ui->platform->width / 360;
    return value > 0 ? value : 1;
}

static void apply_theme(ebook_ui_t *ui)
{
    lv_obj_set_style_text_color(ui->body, ui->media.text, 0);
    lv_obj_set_style_text_color(ui->status, ui->media.text, 0);
    lv_obj_set_style_bg_color(ui->status, ui->media.surface, 0);
    lv_obj_set_style_bg_opa(ui->status, LV_OPA_COVER, 0);
    lv_style_set_bg_color(&ui->style_item, ui->media.surface);
    lv_style_set_text_color(&ui->style_item, ui->media.text);
}

static void close_msgbox(ebook_ui_t *ui)
{
    if(ui->msgbox != NULL) {
        lv_msgbox_close(ui->msgbox);
        ui->msgbox = NULL;
    }
}

static void clear_body(ebook_ui_t *ui)
{
    close_msgbox(ui);
    lv_obj_clean(ui->body);
    if(ui->preview_font) {
        lv_freetype_font_delete(ui->preview_font);
        ui->preview_font = NULL;
    }
    lv_obj_set_layout(ui->body, LV_LAYOUT_NONE);
    ui->page_label = NULL;
    ui->list = NULL;
    ui->list_count = 0;
    ui->value_label = NULL;
    ui->slider = NULL;
    ui->roller = NULL;
    memset(ui->list_buttons, 0, sizeof(ui->list_buttons));
}

static lv_obj_t *make_list(ebook_ui_t *ui)
{
    lv_obj_t *list = lv_list_create(ui->body);
    lv_obj_set_size(list, scaled(ui, 190), scaled(ui, 240));
    lv_obj_align(list, LV_ALIGN_TOP_RIGHT, 0, scaled(ui, 112 - 18));
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_pad_all(list, 0, 0);
    ui->list = list;
    return list;
}

static lv_obj_t *add_list_item(ebook_ui_t *ui, const char *text)
{
    lv_obj_t *button;
    if(ui->list_count >= UI_MAX_LIST_ITEMS) return NULL;
    button = lv_list_add_button(ui->list, NULL, text);
    lv_obj_set_height(button, scaled(ui, 47));
    lv_obj_add_style(button, &ui->style_item, 0);
    lv_obj_add_style(button, &ui->style_item_focused, LV_STATE_FOCUS_KEY);
    ui->list_buttons[ui->list_count++] = button;
    return button;
}

static void select_list_item(ebook_ui_t *ui, int index)
{
    int i;
    for(i = 0; i < ui->list_count; ++i) {
        if(i == index) {
            lv_obj_add_state(ui->list_buttons[i], LV_STATE_FOCUS_KEY);
            lv_obj_scroll_to_view(ui->list_buttons[i], LV_ANIM_OFF);
        } else {
            lv_obj_remove_state(ui->list_buttons[i], LV_STATE_FOCUS_KEY);
        }
    }
}

/* 设置类视图的公共骨架：标题 + 居中控件区 */
static lv_obj_t *make_setting_panel(ebook_ui_t *ui, const char *title)
{
    lv_obj_t *heading;
    clear_body(ui);
    lv_obj_set_flex_flow(ui->body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(ui->body, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(ui->body, scaled(ui, 22), 0);
    heading = lv_label_create(ui->body);
    lv_label_set_text(heading, title);
    return heading;
}

/* 只重建正文字体并重新分页；界面字体固定不动 */
static bool rebuild_font(ebook_ui_t *ui, int size)
{
    int font_px = scaled(ui, size);
    int margin = scaled(ui, 18);
    int status_h = scaled(ui, 34);
    int body_w = ui->platform->width - margin * 2;
    int body_h = ui->platform->height - status_h - margin * 2;
    int line_h = font_px + scaled(ui, 7);
    /* 提交时沿用预览字体；清理字号页后它只由分页流程持有。 */
    lv_font_t *font = ui->preview_font;
    ui->preview_font = NULL;
    make_setting_panel(ui, ui->font ? "正在重新分页…" : "正在分页…");
    lv_label_set_text(ui->status, ui->document->title);
    lv_refr_now(ui->platform->display);
    hal_idle(16);
    if(!font) font = media_font(font_px);
    if(!font) return false;
    ebook_document_t *doc = ui->document;
    /* 新索引完整后再替换，内存不足时仍能按原字号继续阅读。 */
    ebook_document_t layout = {.text = doc->text, .length = doc->length};
    if(!ebook_paginate(&layout, font, body_w, body_h, line_h)) {
        free(layout.pages);
        free(layout.line_breaks);
        lv_freetype_font_delete(font);
        return false;
    }
    free(doc->pages);
    free(doc->line_breaks);
    doc->pages = layout.pages;
    doc->page_count = layout.page_count;
    doc->page_capacity = layout.page_capacity;
    doc->line_breaks = layout.line_breaks;
    doc->line_break_count = layout.line_break_count;
    doc->line_break_capacity = layout.line_break_capacity;
    doc->current_page = ebook_page_for_offset(doc, ui->state->position);
    if(ui->font) lv_freetype_font_delete(ui->font);
    ui->font = font;
    ui->line_space = line_h > font->line_height ? line_h - font->line_height : 0;
    ui->state->font_px = size;
    return true;
}

static void render_reader(ebook_ui_t *ui)
{
    ebook_document_t *doc = ui->document;
    char *text = ebook_page_text(doc, doc->current_page);
    char status[512];
    unsigned percent = doc->length
        ? (unsigned)(doc->pages[doc->current_page] * 100 / doc->length) : 100;
    clear_body(ui);
    ui->page_label = lv_label_create(ui->body);
    lv_obj_set_size(ui->page_label, lv_pct(100), lv_pct(100));
    lv_label_set_long_mode(ui->page_label, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(ui->page_label, ui->font, 0);
    lv_obj_set_style_text_line_space(ui->page_label, ui->line_space, 0);
    lv_label_set_text(ui->page_label, text ? text : "");
    free(text);
    snprintf(status, sizeof(status), "%s  %zu/%zu  %u%%",
             doc->title, doc->current_page + 1, doc->page_count, percent);
    lv_label_set_text(ui->status, status);
    ui->state->position = doc->pages[doc->current_page];
    ui->view = VIEW_READER;
}

static void render_menu(ebook_ui_t *ui)
{
    int i;
    clear_body(ui);
    make_list(ui);
    for(i = 0; i < MENU_ITEM_COUNT; ++i) {
        char text[128];
        if(i == 4)
            snprintf(text, sizeof(text), "%s：%d", menu_items[i],
                     ui->state->brightness);
        else if(i == 5)
            snprintf(text, sizeof(text), "%s：%d", menu_items[i],
                     ui->state->font_px);
        else
            snprintf(text, sizeof(text), "%s", menu_items[i]);
        add_list_item(ui, text);
    }
    select_list_item(ui, ui->menu_index);
    lv_label_set_text(ui->status, "上下滑 选择  轻触 确认  长按 返回");
    ui->view = VIEW_MENU;
}

static void update_jump(ebook_ui_t *ui)
{
    unsigned percent = ui->document->page_count > 1
        ? (unsigned)(ui->jump_page * 100 / (ui->document->page_count - 1)) : 100;
    lv_slider_set_value(ui->slider, (int32_t)ui->jump_page, LV_ANIM_OFF);
    lv_label_set_text_fmt(ui->value_label, "%zu / %zu（%u%%）",
                          ui->jump_page + 1, ui->document->page_count, percent);
}

static void render_jump(ebook_ui_t *ui)
{
    make_setting_panel(ui, "跳页");
    ui->value_label = lv_label_create(ui->body);
    ui->slider = lv_slider_create(ui->body);
    lv_obj_set_size(ui->slider, lv_pct(85), scaled(ui, 14));
    lv_slider_set_range(ui->slider, 0,
                        (int32_t)(ui->document->page_count > 0
                                      ? ui->document->page_count - 1 : 0));
    update_jump(ui);
    lv_label_set_text(ui->status, "上下滑 调整  轻触 跳转  长按 返回菜单");
    ui->view = VIEW_JUMP;
}

static void render_bookmarks(ebook_ui_t *ui, bool deleting)
{
    clear_body(ui);
    lv_label_set_text(ui->status,
                      deleting ? "轻触 删除  长按 返回" : "轻触 跳转  长按 返回");
    ui->view = deleting ? VIEW_BOOKMARK_DELETE : VIEW_BOOKMARK_GOTO;
    if(ui->state->bookmark_count == 0) {
        lv_obj_t *label = lv_label_create(ui->body);
        lv_label_set_text_fmt(label, "%s\n\n尚无书签",
                              deleting ? "删除书签" : "浏览/跳转书签");
        return;
    }
    make_list(ui);
    for(int i = 0; i < ui->state->bookmark_count; i++) {
        char text[160];
        size_t page = ebook_page_for_offset(ui->document,
                                            ui->state->bookmarks[i].offset);
        snprintf(text, sizeof(text), "%d. 第%zu页  %.64s", i + 1, page + 1,
                 ui->state->bookmarks[i].summary);
        add_list_item(ui, text);
    }
    select_list_item(ui, ui->selection);
}

static void update_brightness(ebook_ui_t *ui)
{
    lv_slider_set_value(ui->slider, ui->state->brightness, LV_ANIM_OFF);
    lv_label_set_text_fmt(ui->value_label, "%d / 9", ui->state->brightness);
}

static void render_brightness(ebook_ui_t *ui)
{
    make_setting_panel(ui, "屏幕亮度");
    ui->value_label = lv_label_create(ui->body);
    ui->slider = lv_slider_create(ui->body);
    lv_obj_set_size(ui->slider, lv_pct(85), scaled(ui, 14));
    lv_slider_set_range(ui->slider, 1, 9);
    update_brightness(ui);
    lv_label_set_text(ui->status, "上下滑 调整  轻触或长按 返回菜单");
    ui->view = VIEW_BRIGHTNESS;
}

static void render_font(ebook_ui_t *ui)
{
    char options[(EBOOK_FONT_MAX - EBOOK_FONT_MIN + 1) * sizeof("32\n")];
    size_t used = 0;
    for(int size = EBOOK_FONT_MIN; size <= EBOOK_FONT_MAX; ++size)
        used += snprintf(options + used, sizeof(options) - used, "%s%d",
                         size == EBOOK_FONT_MIN ? "" : "\n", size);
    make_setting_panel(ui, "正文字号");
    ui->roller = lv_roller_create(ui->body);
    lv_roller_set_options(ui->roller, options, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(ui->roller, 3);
    lv_roller_set_selected(ui->roller, ui->state->font_px - EBOOK_FONT_MIN, LV_ANIM_OFF);
    char excerpt[EBOOK_SUMMARY_LEN];
    ebook_make_summary(ui->document, ui->document->pages[ui->document->current_page], excerpt);
    const char *sample = excerpt + strspn(excerpt, " ");
    lv_obj_t *slot = lv_obj_create(ui->body);
    lv_obj_remove_style_all(slot);
    lv_obj_remove_flag(slot, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(slot, lv_pct(100), scaled(ui, EBOOK_FONT_MAX * 2));
    ui->value_label = lv_label_create(slot);
    lv_obj_set_width(ui->value_label, lv_pct(100));
    lv_obj_set_height(ui->value_label, ui->font->line_height);
    lv_obj_set_style_text_font(ui->value_label, ui->font, 0);
    lv_label_set_long_mode(ui->value_label, LV_LABEL_LONG_DOT);
    lv_label_set_text(ui->value_label, *sample ? sample : "正文预览");
    lv_obj_center(ui->value_label);
    lv_label_set_text(ui->status, "上下滑选择　轻触或长按应用");
    ui->view = VIEW_FONT;
}

static void render_exit_confirm(ebook_ui_t *ui)
{
    lv_obj_t *box;
    lv_obj_t *header;
    lv_obj_t *footer;
    int row_h = scaled(ui, 52);
    close_msgbox(ui);
    box = lv_msgbox_create(NULL);
    ui->msgbox = box;
    lv_obj_set_style_text_font(box, ui->ui_font, 0);
    lv_obj_set_width(box, ui->platform->width - scaled(ui, 40));
    lv_msgbox_add_title(box, "确认退出");
    lv_msgbox_add_text(box, "确定退出阅读？当前进度会自动保存。");
    lv_msgbox_add_footer_button(box, "轻触退出");
    lv_msgbox_add_footer_button(box, "长按返回");
    /* LVGL 默认 header/footer 高度为 DPI/3（约 43px），自定义大字号会裁切文字 */
    header = lv_msgbox_get_header(box);
    footer = lv_msgbox_get_footer(box);
    if(header != NULL) lv_obj_set_height(header, row_h);
    if(footer != NULL) lv_obj_set_height(footer, row_h);
    lv_label_set_text(ui->status, "轻触 确认退出  长按 返回阅读");
    ui->view = VIEW_EXIT_CONFIRM;
}

static bool save_or_warn(ebook_ui_t *ui, bool exiting)
{
    if(ebook_ui_save_position(ui)) return true;
    ui->retry_exit = exiting;
    close_msgbox(ui);
    ui->msgbox = lv_msgbox_create(NULL);
    lv_obj_set_style_text_font(ui->msgbox, ui->ui_font, 0);
    lv_obj_set_width(ui->msgbox, ui->platform->width - scaled(ui, 40));
    lv_msgbox_add_title(ui->msgbox, "保存失败");
    lv_msgbox_add_text(ui->msgbox, "进度和书签仍在内存中，请检查存储空间。轻触重试，长按返回阅读。");
    lv_label_set_text(ui->status, "轻触重试 · 长按返回阅读");
    ui->view = VIEW_SAVE_FAILED;
    return false;
}

static void activate_menu(ebook_ui_t *ui)
{
    size_t old_offset = ui->document->pages[ui->document->current_page];
    switch(ui->menu_index) {
    case 0:
        ui->jump_page = ui->document->current_page;
        render_jump(ui);
        break;
    case 1:
        ebook_state_add_bookmark(ui->document, ui->state, old_offset);
        if(save_or_warn(ui, false)) render_menu(ui);
        break;
    case 2:
        ui->selection = 0;
        render_bookmarks(ui, false);
        break;
    case 3:
        ui->selection = 0;
        render_bookmarks(ui, true);
        break;
    case 4: render_brightness(ui); break;
    case 5: render_font(ui); break;
    default: render_reader(ui); break;
    }
}

ebook_ui_t *ebook_ui_create(media_platform_t *platform, ebook_document_t *document,
                            ebook_state_t *state)
{
    ebook_ui_t *ui = calloc(1, sizeof(*ui));
    int margin, status_h;
    if(!ui) return NULL;
    ui->platform = platform;
    ui->document = document;
    ui->state = state;
    media_ui_init(&ui->media, platform->width);
    margin = scaled(ui, 18);
    status_h = scaled(ui, 34);

    lv_style_init(&ui->style_item);
    lv_style_set_bg_opa(&ui->style_item, LV_OPA_COVER);
    lv_style_set_radius(&ui->style_item, scaled(ui, 6));
    lv_style_set_pad_ver(&ui->style_item, scaled(ui, 8));
    lv_style_init(&ui->style_item_focused);
    lv_style_set_bg_color(&ui->style_item_focused, ui->media.accent);
    lv_style_set_text_color(&ui->style_item_focused, ui->media.on_accent);

    ui->status = lv_label_create(lv_screen_active());
    lv_obj_set_size(ui->status, platform->width, status_h);
    lv_obj_align(ui->status, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_pad_all(ui->status, scaled(ui, 5), 0);
    lv_label_set_long_mode(ui->status, LV_LABEL_LONG_DOT);

    ui->body = lv_obj_create(lv_screen_active());
    lv_obj_set_size(ui->body, platform->width - margin * 2,
                    platform->height - status_h - margin * 2);
    lv_obj_align(ui->body, LV_ALIGN_TOP_MID, 0, margin);
    lv_obj_set_style_bg_opa(ui->body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ui->body, 0, 0);
    lv_obj_set_style_pad_all(ui->body, 0, 0);

    ui->ui_font = media_font(scaled(ui, 15));
    if(ui->ui_font) {
        lv_obj_set_style_text_font(lv_screen_active(), ui->ui_font, 0);
        lv_obj_set_style_text_font(lv_layer_top(), ui->ui_font, 0);
        apply_theme(ui);
    }
    if(ui->ui_font && rebuild_font(ui, state->font_px)) {
        ebook_platform_set_brightness(state->brightness);
        render_reader(ui);
    } else {
        clear_body(ui);
        lv_obj_t *label = lv_label_create(ui->body);
        lv_label_set_text(label, "无法加载字体或完成分页");
        ui->should_exit = true;
    }
    return ui;
}

void ebook_ui_tick(ebook_ui_t *ui)
{
    media_action_t action = media_input(&ui->media, &ui->platform->input);
    if(action == MEDIA_IDLE) return;
    if(ui->view == VIEW_READER) {
        if(action == MEDIA_UP && ui->document->current_page > 0)
            ui->document->current_page--;
        else if(action == MEDIA_DOWN &&
                ui->document->current_page + 1 < ui->document->page_count)
            ui->document->current_page++;
        else if(action == MEDIA_TAP) {
            ui->menu_index = 0;
            render_menu(ui);
            return;
        } else if(action == MEDIA_HOLD) {
            render_exit_confirm(ui);
            return;
        }
        render_reader(ui);
    } else if(ui->view == VIEW_MENU) {
        if(action == MEDIA_UP) {
            ui->menu_index = (ui->menu_index + MENU_ITEM_COUNT - 1) % MENU_ITEM_COUNT;
            select_list_item(ui, ui->menu_index);
        } else if(action == MEDIA_DOWN) {
            ui->menu_index = (ui->menu_index + 1) % MENU_ITEM_COUNT;
            select_list_item(ui, ui->menu_index);
        } else if(action == MEDIA_TAP) {
            activate_menu(ui);
        } else if(action == MEDIA_HOLD) {
            render_reader(ui);
        }
    } else if(ui->view == VIEW_JUMP) {
        if(action == MEDIA_UP) {
            ui->jump_page = ui->jump_page > 0 ? ui->jump_page - 1 : 0;
            update_jump(ui);
        } else if(action == MEDIA_DOWN) {
            ui->jump_page++;
            if(ui->jump_page >= ui->document->page_count)
                ui->jump_page = ui->document->page_count - 1;
            update_jump(ui);
        } else if(action == MEDIA_TAP) {
            ui->document->current_page = ui->jump_page;
            render_reader(ui);
        } else if(action == MEDIA_HOLD) {
            render_menu(ui);
        }
    } else if(ui->view == VIEW_BOOKMARK_GOTO || ui->view == VIEW_BOOKMARK_DELETE) {
        bool deleting = ui->view == VIEW_BOOKMARK_DELETE;
        int count = ui->state->bookmark_count;
        if(count > 0 && action == MEDIA_UP) {
            ui->selection = (ui->selection + count - 1) % count;
            select_list_item(ui, ui->selection);
        } else if(count > 0 && action == MEDIA_DOWN) {
            ui->selection = (ui->selection + 1) % count;
            select_list_item(ui, ui->selection);
        } else if(count > 0 && action == MEDIA_TAP) {
            if(!deleting) {
                ui->document->current_page = ebook_page_for_offset(
                    ui->document, ui->state->bookmarks[ui->selection].offset);
                render_reader(ui);
                return;
            }
            ebook_state_delete_bookmark(ui->state, ui->selection);
            if(ui->selection >= ui->state->bookmark_count)
                ui->selection = ui->state->bookmark_count - 1;
            if(ui->selection < 0) ui->selection = 0;
            if(save_or_warn(ui, false)) render_bookmarks(ui, true);
        } else if(action == MEDIA_HOLD) {
            render_menu(ui);
        }
    } else if(ui->view == VIEW_BRIGHTNESS) {
        if(action == MEDIA_DOWN && ui->state->brightness > 1)
            ui->state->brightness--;
        else if(action == MEDIA_UP && ui->state->brightness < 9)
            ui->state->brightness++;
        else if(action == MEDIA_TAP || action == MEDIA_HOLD) {
            if(save_or_warn(ui, false)) render_menu(ui);
            return;
        } else {
            return;
        }
        ebook_platform_set_brightness(ui->state->brightness);
        if(save_or_warn(ui, false)) update_brightness(ui);
    } else if(ui->view == VIEW_FONT) {
        int size = EBOOK_FONT_MIN + lv_roller_get_selected(ui->roller);
        if(action == MEDIA_TAP || action == MEDIA_HOLD) {
            if(size != ui->state->font_px) {
                if(!rebuild_font(ui, size)) {
                    render_menu(ui);
                    lv_label_set_text(ui->status, "无法应用字号，已保留原字号");
                    return;
                }
                if(!save_or_warn(ui, false)) return;
            }
            render_menu(ui);
        } else if(action == MEDIA_UP || action == MEDIA_DOWN) {
            int next = LV_CLAMP(EBOOK_FONT_MIN, size + (action == MEDIA_UP ? -1 : 1), EBOOK_FONT_MAX);
            if(next == size) return;
            lv_font_t *preview = next == ui->state->font_px ? NULL : media_font(scaled(ui, next));
            if(next != ui->state->font_px && !preview) {
                lv_label_set_text(ui->status, "无法加载此字号");
                return;
            }
            lv_font_t *font = preview ? preview : ui->font;
            lv_obj_set_style_text_font(ui->value_label, font, 0);
            lv_obj_set_height(ui->value_label, font->line_height);
            if(ui->preview_font) lv_freetype_font_delete(ui->preview_font);
            ui->preview_font = preview;
            lv_roller_set_selected(ui->roller, next - EBOOK_FONT_MIN, LV_ANIM_OFF);
            lv_label_set_text(ui->status, "上下滑选择　轻触或长按应用");
        }
    } else if(ui->view == VIEW_EXIT_CONFIRM || ui->view == VIEW_SAVE_FAILED) {
        if(action == MEDIA_TAP) {
            bool exiting = ui->view == VIEW_EXIT_CONFIRM || ui->retry_exit;
            if(!save_or_warn(ui, exiting)) return;
            if(exiting) ui->should_exit = true;
            else render_reader(ui);
        } else if(action == MEDIA_HOLD) {
            close_msgbox(ui);
            render_reader(ui);
        }
    }
}

bool ebook_ui_should_exit(const ebook_ui_t *ui) { return ui->should_exit; }

bool ebook_ui_save_position(ebook_ui_t *ui)
{
    if (!ui->document->page_count) return true;
    ui->state->position = ui->document->pages[ui->document->current_page];
    return ebook_state_save(ui->document, ui->state);
}

void ebook_ui_destroy(ebook_ui_t *ui)
{
    if(!ui) return;
    clear_body(ui);
    lv_obj_clean(lv_screen_active());
    lv_style_reset(&ui->style_item);
    lv_style_reset(&ui->style_item_focused);
    if(ui->font) lv_freetype_font_delete(ui->font);
    if(ui->ui_font) lv_freetype_font_delete(ui->ui_font);
    free(ui);
}
