#include "media_platform.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint32_t tick_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    media_platform_t *platform = lv_display_get_user_data(display);
    if(lv_display_flush_is_last(display)) {
        int idx = (pixels == platform->buffers[1].vaddr) ? 1 : 0;
        if(hal_display_mount_layer(&platform->drm, 2, 0, 0, &platform->buffers[idx]) < 0)
            platform->display_failed = true;
    }
    lv_display_flush_ready(display);
}

bool media_platform_open(media_platform_t *platform, int (*init_input)(hal_input_t *))
{
    memset(platform, 0, sizeof(*platform));
    if(hal_display_init(&platform->drm) < 0) return false;
    if(hal_display_display_size(&platform->drm, &platform->width, &platform->height) < 0 ||
       platform->width <= 0 || platform->height <= 0) goto fail;
    if(hal_display_init_layer(&platform->drm, 2, platform->width, platform->height,
                              HAL_DISPLAY_LAYER_MODE_RGB565) < 0 ||
       hal_display_allocate_buffer(&platform->drm, 2, &platform->buffers[0]) < 0 ||
       hal_display_allocate_buffer(&platform->drm, 2, &platform->buffers[1]) < 0 ||
       hal_display_mount_layer(&platform->drm, 2, 0, 0, &platform->buffers[0]) < 0) {
        goto fail;
    }
    if(init_input(&platform->input) <= 0) goto fail;
    return true;
fail:
    media_platform_destroy(platform);
    return false;
}

bool media_platform_init(media_platform_t *platform, int (*init_input)(hal_input_t *))
{
    if(!media_platform_open(platform, init_input)) return false;
    // DIRECT 模式让 LVGL 直接画进两块显存,零拷贝翻页需要行距与画面宽度紧密对齐
    if(platform->buffers[0].pitch != (uint32_t)platform->width * 2) goto fail;
    if(!lv_is_initialized()) lv_init();
    lv_tick_set_cb(tick_ms);
    platform->display = lv_display_create(platform->width, platform->height);
    if(!platform->display) goto fail;
    lv_display_set_color_format(platform->display, LV_COLOR_FORMAT_RGB565);
    size_t bytes = (size_t)platform->width * platform->height * 2;
    lv_display_set_user_data(platform->display, platform);
    lv_display_set_flush_cb(platform->display, flush_cb);
    lv_display_set_buffers(platform->display, platform->buffers[0].vaddr,
                           platform->buffers[1].vaddr, bytes,
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    return true;
fail:
    media_platform_destroy(platform);
    return false;
}

void media_platform_destroy(media_platform_t *platform)
{
    hal_input_destroy(&platform->input);
    if(platform->display) lv_display_delete(platform->display);
    hal_display_stop(&platform->drm);
    for(int i = 0; i < 2; ++i)
        if(platform->buffers[i].vaddr) hal_display_free_buffer(&platform->drm, 2, &platform->buffers[i]);
    hal_display_destroy(&platform->drm);
    memset(platform, 0, sizeof(*platform));
}
