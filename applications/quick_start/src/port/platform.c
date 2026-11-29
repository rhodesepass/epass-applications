#define _POSIX_C_SOURCE 200809L

#include "platform.h"

#include "hal_run.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef EPASS_PLATFORM_F1C
#define EPASS_PLATFORM_F1C 0
#endif

static uint32_t tick_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    tutorial_platform_t *platform = lv_display_get_user_data(display);
    if(lv_display_flush_is_last(display)) {
        int rc;
        if(display == platform->chrome_display) {
            int idx = pixels == platform->chrome_buffers[1].vaddr;
            rc = hal_display_mount_layer_alpha(&platform->drm, platform->mask_layer, 0, 0,
                                               &platform->chrome_buffers[idx], 255);
        } else {
            platform->front = pixels == platform->buffers[1].vaddr;
            rc = hal_display_mount_layer_alpha(&platform->drm, platform->page_layer, platform->page_x,
                                               platform->page_y, &platform->buffers[platform->front],
                                               255);
        }
        if(rc < 0 && !platform->display_failed) {
            fprintf(stderr, "quick_start: framebuffer commit failed (%d)\n", rc);
            platform->display_failed = true;
        }
    }
    lv_display_flush_ready(display);
}

static bool init_chrome(tutorial_platform_t *p)
{
    if(hal_display_init_layer(&p->drm, p->mask_layer, p->width, p->height,
                              HAL_DISPLAY_LAYER_MODE_ARGB8888) < 0) return false;
    for(int i = 0; i < 2; ++i) {
        if(hal_display_allocate_buffer(&p->drm, p->mask_layer, &p->chrome_buffers[i]) < 0)
            return false;
    }
    p->chrome_display = lv_display_create(p->width, p->height);
    if(!p->chrome_display) return false;
    lv_display_set_color_format(p->chrome_display, LV_COLOR_FORMAT_ARGB8888);
    lv_display_set_buffers_with_stride(p->chrome_display, p->chrome_buffers[0].vaddr,
        p->chrome_buffers[1].vaddr, p->chrome_buffers[0].size, p->chrome_buffers[0].pitch,
        LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_user_data(p->chrome_display, p);
    lv_display_set_flush_cb(p->chrome_display, flush_cb);
    lv_obj_remove_style_all(lv_display_get_screen_active(p->chrome_display));
    return true;
}

/* C8 在 UI 通道内按矩形优先级覆盖。遮罩只到触控条左边，顶底栏也在其范围外。 */
enum { SHADE_ENTRY = 255, SHADE_OFFSET = SHADE_ENTRY * 4 };

static void release_shade(tutorial_platform_t *p)
{
    if(p->palette_shade)
        hal_display_disable_layer_sync(&p->drm, HAL_DISPLAY_LAYER_UI);
    p->palette_shade = false;
    if(p->shade_buffer.vaddr) {
        hal_display_free_buffer(&p->drm, HAL_DISPLAY_LAYER_UI, &p->shade_buffer);
        p->shade_buffer = (hal_buffer_t){0};
    }
    if(p->palette_fd >= 0) {
        if(pwrite(p->palette_fd, &p->saved_entry, 4, SHADE_OFFSET) != 4)
            perror("quick_start: restore palette");
        close(p->palette_fd);
        p->palette_fd = -1;
    }
}

static void init_shade(tutorial_platform_t *p, int height)
{
    int fd = open("/sys/devices/platform/soc/5100000.mixer/palette", O_RDWR | O_CLOEXEC);
    if(fd < 0) return;
    if(pread(fd, &p->saved_entry, 4, SHADE_OFFSET) != 4) { close(fd); return; }
    p->palette_fd = fd;
    int width = TUTORIAL_SHADE_WIDTH * p->width / 360;
    uint32_t clear = 0x000f131b;
    if(hal_display_init_layer(&p->drm, HAL_DISPLAY_LAYER_UI, width, height, HAL_DISPLAY_LAYER_MODE_C8) == 0 &&
       hal_display_allocate_buffer(&p->drm, HAL_DISPLAY_LAYER_UI, &p->shade_buffer) == 0 &&
       pwrite(fd, &clear, 4, SHADE_OFFSET) == 4) {
        memset(p->shade_buffer.vaddr, SHADE_ENTRY, p->shade_buffer.size);
        if(hal_display_mount_layer_alpha(&p->drm, HAL_DISPLAY_LAYER_UI, 0, p->page_y, &p->shade_buffer, 255) == 0) {
            p->palette_shade = true;
            return;
        }
    }
    release_shade(p);
}

void tutorial_platform_shade(tutorial_platform_t *p, uint8_t opacity)
{
    if(!p->palette_shade) return;
    uint32_t entry = ((uint32_t)opacity << 24) | 0x0f131b;
    if(pwrite(p->palette_fd, &entry, 4, SHADE_OFFSET) != 4) release_shade(p);
}

bool tutorial_platform_position_page(tutorial_platform_t *p, int x)
{
    int rc = hal_display_mount_layer(&p->drm, p->page_layer, x, p->page_y, &p->buffers[p->front]);
    if(rc < 0) {
        fprintf(stderr, "quick_start: VI transition commit failed (%d)\n", rc);
        p->motion_failed = true;
        p->page_x = 0;
        hal_display_mount_layer_alpha(&p->drm, p->page_layer, 0, p->page_y, &p->buffers[p->front], 255);
        return false;
    }
    p->page_x = x;
    return true;
}

bool tutorial_platform_init(tutorial_platform_t *platform)
{
    memset(platform, 0, sizeof(*platform));
    platform->palette_fd = -1;
    if(hal_display_init(&platform->drm) < 0) return false;
    hal_display_display_size(&platform->drm, &platform->width, &platform->height);
    /* D1s 的 UI 通道里四个 overlay 只按优先级覆盖，层间没有 alpha。
     * blender 只混合 VI、UI 两条通道。页面放 VI，遮罩单独占 UI 通道，
     * plane alpha 由内核写成该通道的全局 alpha。 */
#if EPASS_PLATFORM_F1C
    platform->page_layer = HAL_DISPLAY_LAYER_UI;
    platform->mask_layer = HAL_DISPLAY_LAYER_TOP;
#else
    platform->page_layer = HAL_DISPLAY_LAYER_VIDEO;
    platform->mask_layer = HAL_DISPLAY_LAYER_OVERLAY;
#endif
    lv_init();
    lv_tick_set_cb(tick_ms);
    if(hal_input_init(&platform->input) <= 0) goto fail;
    bool slider = !EPASS_PLATFORM_F1C && hal_input_has_slider(&platform->input);
    int page_height = platform->height;
    if(slider) {
        if(init_chrome(platform)) {
            platform->page_y = TUTORIAL_BODY_Y * platform->width / 360;
            page_height = TUTORIAL_BODY_HEIGHT * platform->width / 360;
            init_shade(platform, page_height);
        } else {
            fprintf(stderr, "quick_start: fixed UI plane unavailable, using single display\n");
            for(int i = 0; i < 2; ++i) {
                if(platform->chrome_buffers[i].vaddr) {
                    hal_display_free_buffer(&platform->drm, platform->mask_layer, &platform->chrome_buffers[i]);
                    platform->chrome_buffers[i] = (hal_buffer_t){0};
                }
            }
        }
    }
    if(hal_display_init_layer(&platform->drm, platform->page_layer, platform->width, page_height,
                              HAL_DISPLAY_LAYER_MODE_RGB565) < 0 ||
       hal_display_allocate_buffer(&platform->drm, platform->page_layer, &platform->buffers[0]) < 0 ||
       hal_display_allocate_buffer(&platform->drm, platform->page_layer, &platform->buffers[1]) < 0) {
        goto fail;
    }
    // DIRECT 模式让 LVGL 直接画进两块显存,零拷贝翻页需要行距与画面宽度紧密对齐
    if(platform->buffers[0].pitch != (uint32_t)platform->width * 2) goto fail;
    platform->display = lv_display_create(platform->width, page_height);
    if(!platform->display) goto fail;
    lv_display_set_default(platform->display);
    lv_display_set_color_format(platform->display, LV_COLOR_FORMAT_RGB565);
    size_t bytes = (size_t)platform->width * page_height * 2;
    lv_display_set_user_data(platform->display, platform);
    lv_display_set_flush_cb(platform->display, flush_cb);
    lv_display_set_buffers(platform->display, platform->buffers[0].vaddr,
                           platform->buffers[1].vaddr, bytes,
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    if(slider) return true;
    /* 遮罩层拿不到就算了, 只是没有过渡动画, 不该让整个应用起不来。
     * allocate 取的是 init_layer 登记的宽高, 不 init 会拿 0×0 造 buffer。 */
    if(hal_display_layer_can_fade(&platform->drm, platform->mask_layer) &&
       hal_display_init_layer(&platform->drm, platform->mask_layer,
                              platform->width, platform->height,
                              HAL_DISPLAY_LAYER_MODE_RGB565) == 0 &&
       hal_display_allocate_buffer(&platform->drm, platform->mask_layer,
                                   &platform->overlay_buf) == 0)
        platform->has_overlay = true;
    return true;
fail:
    tutorial_platform_destroy(platform);
    return false;
}

static void take_slider(tutorial_platform_t *platform)
{
    hal_input_touch_event_t touch;
    while(hal_input_next_touch(&platform->input, &touch)) {
        platform->slider_down = touch.down;
        if(!touch.down) platform->slider_turned = false;
    }
}

tutorial_key_t tutorial_platform_read_key(tutorial_platform_t *platform)
{
    hal_input_event_t ev;
    while(hal_input_next_event(&platform->input, &ev)) {
        if(!platform->slider_guide) take_slider(platform);
        if(!ev.pressed) continue;
        /* 同一次按住里，位置事件还在，多出来的上下滑不再翻页。抬手后下一次滑动重新计数。 */
        if(platform->slider_down &&
           (ev.key == HAL_KEY_UP || ev.key == HAL_KEY_DOWN)) {
            if(platform->slider_turned) continue;
            platform->slider_turned = true;
        }
        switch(ev.key) {
        case HAL_KEY_UP: return TUTORIAL_KEY_PREV;
        case HAL_KEY_DOWN: return TUTORIAL_KEY_NEXT;
        case HAL_KEY_CONFIRM: return TUTORIAL_KEY_ENTER;
        case HAL_KEY_CANCEL: return TUTORIAL_KEY_BACK;
        default: break;
        }
    }
    if(!platform->slider_guide) take_slider(platform);
    return TUTORIAL_KEY_NONE;
}

void tutorial_platform_overlay_fill(tutorial_platform_t *platform, uint16_t rgb565)
{
    if(!platform->has_overlay) return;
    uint16_t *px = (uint16_t *)platform->overlay_buf.vaddr;
    size_t count = (size_t)platform->overlay_buf.pitch / 2 * platform->overlay_buf.height;
    for(size_t i = 0; i < count; i++) px[i] = rgb565;
}

void tutorial_platform_overlay_fade(tutorial_platform_t *platform, int from, int to, int ms)
{
    if(!platform->has_overlay) return;
    int rc = hal_display_mount_layer_alpha(&platform->drm, platform->mask_layer, 0, 0,
                                           &platform->overlay_buf, (uint8_t)from);
    if(rc < 0) {
        static bool logged;
        if(!logged) {
            fprintf(stderr, "overlay mount failed: %s\n", strerror(-rc));
            logged = true;
        }
        return;
    }
    const int step_ms = 16; /* 约 60Hz, 再密屏幕也跟不上 */
    int steps = ms / step_ms;
    if(steps < 1) steps = 1;
    for(int i = 1; i <= steps; i++) {
        /* hal_idle 而非裸 nanosleep: wasm 上前者才会让出主线程,
         * 浏览器才有机会把每一步 alpha 画出来 */
        hal_idle(step_ms);
        int alpha = from + (to - from) * i / steps;
        hal_display_set_layer_alpha(&platform->drm, platform->mask_layer, (uint8_t)alpha);
    }
    /* 全透明就别继续占着 DE 的合成带宽 */
    if(to == 0) hal_display_disable_layer_sync(&platform->drm, platform->mask_layer);
}

void tutorial_platform_set_brightness(int level)
{
    FILE *fp = fopen("/sys/class/backlight/backlight/brightness", "w");
    if(fp) { fprintf(fp, "%d\n", level); fclose(fp); }
}

void tutorial_platform_destroy(tutorial_platform_t *platform)
{
    hal_input_destroy(&platform->input);
    release_shade(platform);
    if(platform->chrome_display) {
        lv_display_delete(platform->chrome_display);
        hal_display_disable_layer_sync(&platform->drm, platform->mask_layer);
        for(int i = 0; i < 2; ++i)
            hal_display_free_buffer(&platform->drm, platform->mask_layer, &platform->chrome_buffers[i]);
    }
    if(platform->display) lv_display_delete(platform->display);
    if(platform->has_overlay)
        hal_display_free_buffer(&platform->drm, platform->mask_layer, &platform->overlay_buf);
    hal_display_free_buffer(&platform->drm, platform->page_layer, &platform->buffers[0]);
    hal_display_free_buffer(&platform->drm, platform->page_layer, &platform->buffers[1]);
    hal_display_destroy(&platform->drm);
    memset(platform, 0, sizeof(*platform));
}
