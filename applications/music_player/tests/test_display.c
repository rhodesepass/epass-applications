#include "display.h"

#include <assert.h>
#include <string.h>

enum { WIDTH = 160, HEIGHT = 120, PITCH = WIDTH * 2 + 8 };
static uint8_t pages[2][HEIGHT][PITCH];
static media_platform_t platform;
static unsigned flips;
static bool fail;

int hal_display_mount_layer(hal_display_t *drm, int layer, int x, int y, hal_buffer_t *buf)
{
    assert(drm == &platform.drm && layer == HAL_DISPLAY_LAYER_UI && !x && !y);
    assert(buf == &platform.buffers[++flips % 2]);
    lv_draw_buf_t *draw = lv_display_get_buf_active(platform.display);
    /* Every presented page must include the previous frame's unmodified areas. */
    for (int row = 0; row < HEIGHT; ++row) {
        const uint8_t *dst = buf->vaddr + row * PITCH;
        assert(!memcmp(dst, draw->data + row * draw->header.stride, WIDTH * 2));
        for (int i = WIDTH * 2; i < PITCH; ++i) assert(dst[i] == 0xa5);
    }
    return fail ? -1 : 0;
}

int main(void)
{
    lv_init();
    platform.width = WIDTH;
    platform.height = HEIGHT;
    memset(pages, 0xa5, sizeof(pages));
    for (int i = 0; i < 2; ++i) {
        platform.buffers[i].vaddr = &pages[i][0][0];
        platform.buffers[i].pitch = PITCH;
    }
    lv_display_t *display = platform.display = lv_display_create(WIDTH, HEIGHT);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_user_data(display, &platform);
    music_display_init(&platform);
    lv_obj_t *row = lv_obj_create(lv_screen_active());
    lv_obj_set_size(row, 48, 16);
    lv_obj_set_style_bg_opa(row, 209, 0);
    for (int i = 0; i < 6; ++i) {
        lv_obj_set_pos(row, 5 + i * 12, 4 + (i % 3) * 36);
        lv_refr_now(display);
        assert(flips == (unsigned)i + 1 && !platform.display_failed);
    }
    fail = true;
    lv_obj_delete(row);
    lv_refr_now(display);
    assert(flips == 7 && platform.display_failed);
    lv_display_delete(display);
    lv_deinit();
    return 0;
}
