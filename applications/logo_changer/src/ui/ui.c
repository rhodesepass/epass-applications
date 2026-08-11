#include "ui.h"

#include "../logo_patch.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <unistd.h>

#ifndef FONT_REGISTRY_DIR
#define FONT_REGISTRY_DIR "/usr/share/fonts/epass"
#endif

#define UI_MAX_IMAGES 32
#define UI_MAX_PATH 256

typedef enum {
    VIEW_LIST = 0,
    VIEW_CONFIRM,
    VIEW_PROGRESS,
    VIEW_RESULT
} view_t;

struct logo_ui {
    logo_platform_t *platform;
    lv_font_t *font;

    lv_obj_t *title;
    lv_obj_t *status;
    lv_obj_t *body;
    lv_obj_t *list;
    lv_obj_t *list_buttons[UI_MAX_IMAGES];
    int list_count;
    int list_index;

    lv_obj_t *msgbox;
    lv_obj_t *progress_phase;

    lv_style_t style_btn;
    lv_style_t style_sel;

    char images[UI_MAX_IMAGES][UI_MAX_PATH];
    int image_count;
    int image_index;

    view_t view;
    bool should_exit;
    bool busy;
    bool success;
    char result_msg[256];
};

static const char *const SCAN_DIRS[] = {
    "/dispimg", "/sd", "/sd/assets", "/assets"
};
#define SCAN_DIR_COUNT ((int)(sizeof(SCAN_DIRS) / sizeof(SCAN_DIRS[0])))

static int scaled(const logo_ui_t *ui, int value)
{
    int result = value * ui->platform->width / 360;
    return result > 0 ? result : 1;
}

static bool has_image_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    char ext[8];
    size_t i;
    if (dot == NULL) return false;
    snprintf(ext, sizeof(ext), "%s", dot + 1);
    for (i = 0; ext[i]; ++i) ext[i] = (char)tolower((unsigned char)ext[i]);
    return strcmp(ext, "png") == 0 || strcmp(ext, "jpg") == 0 ||
           strcmp(ext, "jpeg") == 0;
}

static void scan_images(logo_ui_t *ui)
{
    int d;
    ui->image_count = 0;
    for (d = 0; d < SCAN_DIR_COUNT && ui->image_count < UI_MAX_IMAGES; ++d) {
        DIR *dir = opendir(SCAN_DIRS[d]);
        struct dirent *ent;
        if (dir == NULL) continue;
        while ((ent = readdir(dir)) != NULL &&
               ui->image_count < UI_MAX_IMAGES) {
            char path[UI_MAX_PATH];
            if (ent->d_name[0] == '.') continue;
            if (!has_image_ext(ent->d_name)) continue;
            snprintf(path, sizeof(path), "%s/%s", SCAN_DIRS[d],
                     ent->d_name);
            if (access(path, R_OK) != 0) continue;
            snprintf(ui->images[ui->image_count], UI_MAX_PATH, "%s", path);
            ++ui->image_count;
        }
        closedir(dir);
    }
}

static void close_msgbox(logo_ui_t *ui)
{
    if (ui->msgbox != NULL) {
        lv_msgbox_close(ui->msgbox);
        ui->msgbox = NULL;
    }
}

static void clear_body(logo_ui_t *ui)
{
    close_msgbox(ui);
    lv_obj_clean(ui->body);
    ui->list = NULL;
    ui->list_count = 0;
    memset(ui->list_buttons, 0, sizeof(ui->list_buttons));
    ui->progress_phase = NULL;
}

static void update_list_focus(logo_ui_t *ui);

static void show_list(logo_ui_t *ui)
{
    int i;
    clear_body(ui);
    lv_label_set_text(ui->title, "开机 Logo 更换");
    lv_label_set_text(ui->status, "上下选择  确定应用  返回退出");
    ui->view = VIEW_LIST;
    ui->list_index = 0;

    ui->list = lv_list_create(ui->body);
    lv_obj_set_size(ui->list, lv_pct(100), lv_pct(100));
    lv_obj_set_style_border_width(ui->list, 0, 0);
    lv_obj_set_style_pad_all(ui->list, scaled(ui, 4), 0);
    lv_obj_set_style_bg_opa(ui->list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_color(ui->list, lv_color_white(), 0);

    if (ui->image_count == 0) {
        lv_obj_t *empty = lv_label_create(ui->body);
        lv_obj_center(empty);
        lv_label_set_text(empty, "未找到图片\n请先上传 PNG/JPG 到\n/dispimg 或 /sd");
        lv_obj_set_style_text_font(empty, ui->font, 0);
        lv_obj_set_style_text_color(empty, lv_color_white(), 0);
        return;
    }
    for (i = 0; i < ui->image_count; ++i) {
        const char *base = strrchr(ui->images[i], '/');
        base = base ? base + 1 : ui->images[i];
        ui->list_buttons[i] = lv_list_add_button(ui->list, NULL, base);
        lv_obj_set_style_text_font(ui->list_buttons[i], ui->font, 0);
        lv_obj_add_style(ui->list_buttons[i], &ui->style_btn, 0);
    }
    ui->list_count = ui->image_count;
    update_list_focus(ui);
}

static void update_list_focus(logo_ui_t *ui)
{
    int i;
    for (i = 0; i < ui->list_count; ++i) {
        lv_obj_remove_style(ui->list_buttons[i], &ui->style_sel, 0);
        if (i == ui->list_index) {
            lv_obj_add_style(ui->list_buttons[i], &ui->style_sel, 0);
            lv_obj_add_state(ui->list_buttons[i], LV_STATE_FOCUSED);
        } else {
            lv_obj_remove_state(ui->list_buttons[i], LV_STATE_FOCUSED);
        }
    }
}

static void show_confirm(logo_ui_t *ui)
{
    const char *base = strrchr(ui->images[ui->image_index], '/');
    base = base ? base + 1 : ui->images[ui->image_index];
    char text[128];
    close_msgbox(ui);
    ui->view = VIEW_CONFIRM;
    snprintf(text, sizeof(text), "将 %s 写入开机 Logo？\n\n确定=确认  返回=取消", base);
    ui->msgbox = lv_msgbox_create(NULL);
    lv_msgbox_add_title(ui->msgbox, "确认");
    lv_msgbox_add_text(ui->msgbox, text);
    lv_obj_set_style_text_font(ui->msgbox, ui->font, 0);
}

static void show_progress(logo_ui_t *ui)
{
    clear_body(ui);
    lv_label_set_text(ui->title, "开机 Logo 更换");
    lv_label_set_text(ui->status, "正在写入，请勿断电...");
    ui->view = VIEW_PROGRESS;
    ui->progress_phase = lv_label_create(ui->body);
    lv_obj_center(ui->progress_phase);
    lv_label_set_text(ui->progress_phase, "转换并写入 boot 分区...");
    lv_obj_set_style_text_font(ui->progress_phase, ui->font, 0);
    lv_refr_now(NULL);
}

static void show_result(logo_ui_t *ui)
{
    clear_body(ui);
    lv_label_set_text(ui->title, "开机 Logo 更换");
    lv_label_set_text(ui->status, "确定=重启  返回=退出");
    ui->view = VIEW_RESULT;
    ui->msgbox = lv_msgbox_create(NULL);
    lv_msgbox_add_title(ui->msgbox, ui->success ? "成功" : "失败");
    lv_msgbox_add_text(ui->msgbox, ui->result_msg);
    lv_obj_set_style_text_font(ui->msgbox, ui->font, 0);
}

static void apply_logo(logo_ui_t *ui)
{
    char error[256];
    show_progress(ui);
    if (logo_patch_apply(ui->images[ui->image_index], error,
                         sizeof(error)) == 0) {
        ui->success = true;
        snprintf(ui->result_msg, sizeof(ui->result_msg),
                 "写入成功！重启后生效。");
    } else {
        ui->success = false;
        snprintf(ui->result_msg, sizeof(ui->result_msg), "%s", error);
    }
    ui->busy = false;
    show_result(ui);
}

logo_ui_t *logo_ui_create(logo_platform_t *platform)
{
    logo_ui_t *ui = calloc(1, sizeof(*ui));
    char font_path[512];
    lv_obj_t *screen;
    if (ui == NULL) return NULL;
    ui->platform = platform;

    snprintf(font_path, sizeof(font_path), "%s/SourceHanSansSC-Regular.otf",
             FONT_REGISTRY_DIR);
    ui->font = lv_freetype_font_create(font_path,
                                       LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                       (uint32_t)scaled(ui, 16),
                                       LV_FREETYPE_FONT_STYLE_NORMAL);
    if (ui->font == NULL) {
        ui->font = lv_freetype_font_create(
            "/usr/share/fonts/epass/SourceHanSansSC-Regular.otf",
            LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
            (uint32_t)scaled(ui, 16),
            LV_FREETYPE_FONT_STYLE_NORMAL);
    }

    screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_text_font(screen, ui->font, 0);

    ui->title = lv_label_create(screen);
    lv_obj_align(ui->title, LV_ALIGN_TOP_MID, 0, scaled(ui, 8));
    lv_obj_set_style_text_font(ui->title, ui->font, 0);
    lv_obj_set_style_text_color(ui->title, lv_color_white(), 0);

    ui->status = lv_label_create(screen);
    lv_obj_align(ui->status, LV_ALIGN_BOTTOM_MID, 0, -scaled(ui, 4));
    lv_obj_set_style_text_font(ui->status, ui->font, 0);
    lv_obj_set_style_text_color(ui->status, lv_color_white(), 0);

    ui->body = lv_obj_create(screen);
    lv_obj_set_size(ui->body, lv_pct(100), lv_pct(100));
    lv_obj_align(ui->body, LV_ALIGN_TOP_MID, 0, scaled(ui, 32));
    lv_obj_set_style_border_width(ui->body, 0, 0);
    lv_obj_set_style_pad_all(ui->body, scaled(ui, 6), 0);
    lv_obj_set_style_bg_opa(ui->body, LV_OPA_TRANSP, 0);

    lv_style_init(&ui->style_btn);
    lv_style_set_bg_opa(&ui->style_btn, LV_OPA_TRANSP);
    lv_style_set_text_color(&ui->style_btn, lv_color_white());
    lv_style_set_border_width(&ui->style_btn, 0);

    lv_style_init(&ui->style_sel);
    lv_style_set_bg_color(&ui->style_sel, lv_color_hex(0x1c3a5f));
    lv_style_set_bg_opa(&ui->style_sel, LV_OPA_COVER);
    lv_style_set_border_side(&ui->style_sel, LV_BORDER_SIDE_LEFT);
    lv_style_set_border_color(&ui->style_sel, lv_color_hex(0x40a0ff));
    lv_style_set_border_width(&ui->style_sel, scaled(ui, 4));

    scan_images(ui);
    show_list(ui);
    return ui;
}

void logo_ui_handle_key(logo_ui_t *ui, logo_key_t key)
{
    if (ui->busy) return;
    if (key == LOGO_KEY_NONE) return;

    if (ui->view == VIEW_LIST) {
        if (key == LOGO_KEY_PREV && ui->list_count > 0) {
            ui->list_index = (ui->list_index + ui->list_count - 1) %
                             ui->list_count;
            update_list_focus(ui);
        } else if (key == LOGO_KEY_NEXT && ui->list_count > 0) {
            ui->list_index = (ui->list_index + 1) % ui->list_count;
            update_list_focus(ui);
        } else if (key == LOGO_KEY_ENTER && ui->list_count > 0) {
            ui->image_index = ui->list_index;
            show_confirm(ui);
        } else if (key == LOGO_KEY_BACK) {
            ui->should_exit = true;
        }
    } else if (ui->view == VIEW_CONFIRM) {
        if (key == LOGO_KEY_ENTER) {
            ui->busy = true;
            apply_logo(ui);
        } else if (key == LOGO_KEY_BACK) {
            show_list(ui);
        }
    } else if (ui->view == VIEW_RESULT) {
        if (key == LOGO_KEY_ENTER) {
            sync();
            reboot(RB_AUTOBOOT);
        } else if (key == LOGO_KEY_BACK) {
            ui->should_exit = true;
        }
    }
}

void logo_ui_tick(logo_ui_t *ui)
{
    (void)ui;
}

bool logo_ui_should_exit(const logo_ui_t *ui)
{
    return ui->should_exit;
}

void logo_ui_destroy(logo_ui_t *ui)
{
    if (ui == NULL) return;
    if (ui->font) lv_freetype_font_delete(ui->font);
    free(ui);
}
