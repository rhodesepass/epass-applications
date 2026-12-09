#include "ui.h"
#include "media_ui.h"

/* lv_image_cache_drop 未被 lvgl.h 公开导出，按 lvgl 根目录相对路径引入 */
#include <src/misc/cache/instance/lv_image_cache.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct iv_ui {
    media_ui_t media;
    media_platform_t *platform;
    iv_gallery_t *gallery;

    lv_obj_t *image;
    lv_obj_t *error_label;
    lv_obj_t *status;
    lv_obj_t *filename;
    lv_obj_t *details;
    lv_obj_t *counter;
    uint32_t changed_at;

    lv_font_t *ui_font;
    char lvgl_src[PATH_MAX + 4]; /* "A:" 前缀 + 当前图片路径，lv_image 直接引用它 */
    bool status_visible;
    bool should_exit;
};

static const char *basename_of(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static void update_status(iv_ui_t *ui, const lv_image_header_t *header)
{
    const char *path = iv_gallery_current(ui->gallery);
    lv_label_set_text(ui->filename, basename_of(path));
    lv_label_set_text_fmt(ui->counter, "%zu / %zu", ui->gallery->current + 1, ui->gallery->count);
    if (header)
        lv_label_set_text_fmt(ui->details, "%zu / %zu     %u × %u", ui->gallery->current + 1,
                              ui->gallery->count, (unsigned)header->w, (unsigned)header->h);
    else
        lv_label_set_text(ui->details, lv_label_get_text(ui->counter));
    ui->changed_at = lv_tick_get();
    media_visible(ui->counter, !ui->status_visible);
    lv_obj_move_foreground(ui->counter);
}

static void show_current(iv_ui_t *ui)
{
    const char *path = iv_gallery_current(ui->gallery);
    bool is_gif = iv_gallery_is_gif(path);
    lv_image_header_t header;
    bool has_header = false;

    if(ui->image) {
        /* 立即释放上一张的解码缓存，F1C 内存有限，不等 LRU 淘汰 */
        lv_image_cache_drop(ui->lvgl_src);
        lv_obj_delete(ui->image);
        ui->image = NULL;
    }
    if(ui->error_label) {
        lv_obj_delete(ui->error_label);
        ui->error_label = NULL;
    }
    snprintf(ui->lvgl_src, sizeof(ui->lvgl_src), "A:%s", path);

    /* GIF 走 lv_gif 自己的解码器，不在 decoder 管线里，跳过探测 */
    if(!is_gif && lv_image_decoder_get_info(ui->lvgl_src, &header) != LV_RESULT_OK) {
        ui->error_label = lv_label_create(lv_screen_active());
        lv_label_set_text_fmt(ui->error_label, "无法解码\n%s", basename_of(path));
        lv_obj_set_style_text_align(ui->error_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(ui->error_label);
        update_status(ui, NULL);
        lv_obj_move_foreground(ui->status);
        return;
    }
    has_header = !is_gif;

    ui->image = is_gif ? lv_gif_create(lv_screen_active())
                       : lv_image_create(lv_screen_active());
    lv_obj_set_size(ui->image, ui->platform->width, ui->platform->height);
    lv_obj_set_pos(ui->image, 0, 0);
    lv_image_set_inner_align(ui->image, LV_IMAGE_ALIGN_CONTAIN);
    if(is_gif) lv_gif_set_src(ui->image, ui->lvgl_src);
    else lv_image_set_src(ui->image, ui->lvgl_src);
    update_status(ui, has_header ? &header : NULL);
    lv_obj_move_foreground(ui->status);
}

iv_ui_t *iv_ui_create(media_platform_t *platform, iv_gallery_t *gallery)
{
    iv_ui_t *ui = calloc(1, sizeof(*ui));
    if(!ui) return NULL;
    ui->platform = platform;
    ui->gallery = gallery;
    media_ui_init(&ui->media, platform->width);

    ui->ui_font = media_font(media_px(&ui->media, 15));
    lv_obj_t *root = lv_screen_active();
    if (ui->ui_font) lv_obj_set_style_text_font(root, ui->ui_font, 0);

    ui->status = media_panel(root, ui->media.surface);
    lv_obj_set_size(ui->status, platform->width, media_px(&ui->media, 68));
    lv_obj_align(ui->status, LV_ALIGN_BOTTOM_MID, 0, 0);
    int inset = media_px(&ui->media, 14);
    ui->filename = lv_label_create(ui->status);
    lv_obj_set_width(ui->filename, platform->width - 2 * inset);
    lv_label_set_long_mode(ui->filename, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(ui->filename, inset, media_px(&ui->media, 8));
    ui->details = lv_label_create(ui->status);
    lv_obj_set_pos(ui->details, inset, media_px(&ui->media, 37));
    lv_obj_set_style_text_color(ui->details, ui->media.accent, 0);
    media_visible(ui->status, false);

    ui->counter = lv_label_create(root);
    lv_obj_set_style_bg_color(ui->counter, ui->media.surface, 0);
    lv_obj_set_style_bg_opa(ui->counter, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(ui->counter, media_px(&ui->media, 8), 0);
    lv_obj_align(ui->counter, LV_ALIGN_BOTTOM_LEFT, inset, -inset);
    show_current(ui);
    return ui;
}

void iv_ui_tick(iv_ui_t *ui)
{
    if (lv_tick_elaps(ui->changed_at) >= 1300)
        media_visible(ui->counter, false);
    switch(media_input(&ui->media, &ui->platform->input)) {
    case MEDIA_UP:
        if(iv_gallery_prev(ui->gallery)) show_current(ui);
        break;
    case MEDIA_DOWN:
        if(iv_gallery_next(ui->gallery)) show_current(ui);
        break;
    case MEDIA_TAP:
        ui->status_visible = !ui->status_visible;
        media_visible(ui->status, ui->status_visible);
        media_visible(ui->counter, false);
        break;
    case MEDIA_HOLD:
        ui->should_exit = true;
        break;
    default:
        break;
    }
}

bool iv_ui_should_exit(const iv_ui_t *ui) { return ui->should_exit; }

void iv_ui_destroy(iv_ui_t *ui)
{
    if(!ui) return;
    if(ui->image) {
        lv_image_cache_drop(ui->lvgl_src);
        lv_obj_delete(ui->image);
    }
    lv_obj_clean(lv_screen_active());
    if(ui->ui_font) lv_freetype_font_delete(ui->ui_font);
    free(ui);
}
