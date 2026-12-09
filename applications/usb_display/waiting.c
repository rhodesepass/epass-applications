#include "waiting.h"
#include "media_ui.h"
#include <unistd.h>

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}

static void line(const char *text, const lv_font_t *font, lv_color_t color, int x, int y)
{
    lv_obj_t *label = lv_label_create(lv_screen_active());
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_label_set_text(label, text);
    lv_obj_set_pos(label, x, y);
}

int show_panel(hal_display_t *drm, hal_buffer_t *buffer, int layer)
{
    int w, h;
    if (hal_display_display_size(drm, &w, &h) < 0) return -1;
    bool confirm = layer == HAL_DISPLAY_LAYER_TOP;
    int width = confirm ? w * 4 / 5 : w;
    int height = confirm ? w * 3 / 10 : h;
    if ((!drm->layer[layer].used &&
         hal_display_init_layer(drm, layer, width, height, HAL_DISPLAY_LAYER_MODE_ARGB8888) < 0) ||
        (!buffer->fb_id && hal_display_allocate_buffer(drm, layer, buffer) < 0))
        return -1;
    int rc = -1;
    lv_init();
    lv_display_t *display = lv_display_create(width, height);
    if (display) {
        lv_display_set_color_format(display, LV_COLOR_FORMAT_ARGB8888);
        lv_display_set_flush_cb(display, flush);
        lv_display_set_buffers_with_stride(display, buffer->vaddr, NULL, buffer->size,
                                           buffer->pitch, LV_DISPLAY_RENDER_MODE_DIRECT);
        media_ui_t ui = {0};
        media_ui_init(&ui, w);
        lv_font_t *title = media_font(media_px(&ui, 25));
        lv_font_t *body = media_font(media_px(&ui, 15));
        if (title && body) {
            int x = media_px(&ui, 22), y = h / 2 - media_px(&ui, 69);
            if (confirm) {
                lv_obj_set_style_bg_opa(lv_screen_active(), LV_OPA_TRANSP, 0);
                lv_obj_t *card = media_panel(lv_screen_active(), ui.surface);
                lv_obj_set_size(card, width, height);
                lv_obj_set_style_radius(card, media_px(&ui, 10), 0);
                lv_obj_set_style_border_color(card, ui.neutral, 0);
                lv_obj_set_style_border_width(card, media_px(&ui, 1), 0);
                line("退出 USB 副屏？", title, ui.text, x, media_px(&ui, 10));
                line("再短按一次实体键确认退出。", body, ui.text, x, media_px(&ui, 51));
                line("5 秒后自动收起", body, ui.muted, x, media_px(&ui, 77));
            } else {
                line("USB 副屏", body, ui.accent, x, y);
                line("等待电脑投屏", title, ui.text, x, y + media_px(&ui, 27));
            }
            if (!confirm && access("/app/usb_display/drivers.iso", R_OK) == 0) {
                line("在电脑上打开 EPASS_DISPLAY 光盘", body, ui.text, x, y + media_px(&ui, 82));
                line("双击 epass-cast，然后确认屏幕共享。", body, ui.text, x, y + media_px(&ui, 107));
            } else if (!confirm) {
                line("请在电脑上启动 epass-cast。", body, ui.text, x, y + media_px(&ui, 82));
            }
            if (!confirm) line("短按实体键退出", body, ui.muted, x, h - media_px(&ui, 44));
            lv_refr_now(display);
            rc = hal_display_mount_layer(drm, layer, (w-width)/2,
                                         confirm ? h-height-media_px(&ui, 22) : 0, buffer);
        }
        lv_display_delete(display);
        if (body) lv_freetype_font_delete(body);
        if (title) lv_freetype_font_delete(title);
    }
    lv_deinit();
    if (rc < 0) {
        hal_display_free_buffer(drm, layer, buffer);
        *buffer = (hal_buffer_t){0};
    }
    return rc;
}

int hide_panel(hal_display_t *drm, hal_buffer_t *buffer, int layer)
{
    if (!buffer->fb_id) return 0;
    if (hal_display_disable_layer_sync(drm, layer) < 0) return -1;
    hal_display_free_buffer(drm, layer, buffer);
    *buffer = (hal_buffer_t){0};
    return 0;
}
