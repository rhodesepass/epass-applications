#include "display.h"

#include <stdlib.h>
#include <string.h>

enum { MAX_DIRTY_AREAS = 64 };

typedef struct {
    unsigned count;
    lv_area_t areas[MAX_DIRTY_AREAS];
} damage_t;

typedef struct {
    damage_t pending[2];
    int back;
    uint32_t stride;
    uint8_t pixels[];
} canvas_t;

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    media_platform_t *platform = lv_display_get_user_data(display);
    canvas_t *canvas = lv_display_get_driver_data(display);

    /* Each DRM buffer also needs the changes made while it was on screen. */
    for (int i = 0; i < 2; ++i) {
        damage_t *dirty = &canvas->pending[i];
        if (dirty->count == MAX_DIRTY_AREAS) {
            dirty->areas[0] = (lv_area_t){0, 0, platform->width - 1, platform->height - 1};
            dirty->count = 1;
        } else {
            dirty->areas[dirty->count++] = *area;
        }
    }
    if (lv_display_flush_is_last(display)) {
        hal_buffer_t *buf = &platform->buffers[canvas->back];
        damage_t *dirty = &canvas->pending[canvas->back];
        for (unsigned i = 0; i < dirty->count; ++i) {
            const lv_area_t *r = &dirty->areas[i];
            size_t x = (size_t)r->x1 * 2;
            size_t bytes = (size_t)lv_area_get_width(r) * 2;
            for (int y = r->y1; y <= r->y2; ++y)
                memcpy(buf->vaddr + (size_t)y * buf->pitch + x,
                       pixels + (size_t)y * canvas->stride + x, bytes);
        }
        dirty->count = 0;
        if (hal_display_mount_layer(&platform->drm, HAL_DISPLAY_LAYER_UI, 0, 0, buf) < 0)
            platform->display_failed = true;
        canvas->back ^= 1;
    }
    lv_display_flush_ready(display);
}

static void free_canvas(lv_event_t *event)
{
    free(lv_event_get_user_data(event));
}

void music_display_init(media_platform_t *platform)
{
    lv_display_t *display = platform->display;
    uint32_t stride = lv_draw_buf_width_to_stride(platform->width, LV_COLOR_FORMAT_RGB565);
    size_t bytes = (size_t)stride * platform->height;
    canvas_t *canvas = calloc(1, sizeof(*canvas) + bytes);
    if (!canvas) return;
    lv_display_add_event_cb(display, free_canvas, LV_EVENT_DELETE, canvas);

    /* Blend translucent rows in cached RAM. media_platform starts on buffer 0. */
    canvas->back = 1;
    canvas->stride = stride;
    lv_display_set_driver_data(display, canvas);
    lv_display_set_buffers(display, canvas->pixels, NULL, bytes, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush);
}
