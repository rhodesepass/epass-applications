#include "platform.h"
#include "config.h"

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
    vp_platform_t *platform = lv_display_get_user_data(display);
    uint32_t stride = lv_display_get_buf_active(display)->header.stride;
    size_t bytes = (size_t)(area->x2 - area->x1 + 1) * 4;
    for (int y = area->y1; y <= area->y2; ++y) {
        memcpy(platform->overlay.vaddr + (size_t)y * platform->overlay.pitch + area->x1 * 4,
               pixels, bytes);
        pixels += stride;
    }
    if (!platform->mounted && lv_display_flush_is_last(display))
        platform->mounted = hal_display_mount_layer(&platform->drm, HAL_DISPLAY_LAYER_UI,
                                                    0, 0, &platform->overlay) == 0;
    lv_display_flush_ready(display);
}

bool vp_platform_init(vp_platform_t *platform)
{
    memset(platform, 0, sizeof(*platform));
    if(hal_display_init(&platform->drm) < 0) return false;
    platform->width = platform->drm.conn->modes[0].hdisplay;
    platform->height = platform->drm.conn->modes[0].vdisplay;

    /* 视频层的 display/free 队列在 init_layer 里创建，mediaplayer 依赖。
     * free 队列深度须 ≥ 全部在飞帧：capture 上限 + 平滑 ring + 跨会话残留 curr。
     * 用 _ex 显式传，别吃 hal 默认值——capture 预算调大时这里跟着 config.h 走。 */
    if(hal_display_init_layer_ex(&platform->drm, HAL_DISPLAY_LAYER_VIDEO,
                                 platform->width, platform->height,
                                 HAL_DISPLAY_LAYER_MODE_MB32_NV12,
                                 VDEC_CAPTURE_BUF_MAX_SMALL + MP_SMOOTH_BUFS_MAX + 4) < 0)
        goto fail;
    if(hal_display_init_layer(&platform->drm, HAL_DISPLAY_LAYER_UI,
                              platform->width, platform->height,
                              HAL_DISPLAY_LAYER_MODE_ARGB8888) < 0 ||
       hal_display_allocate_buffer(&platform->drm, HAL_DISPLAY_LAYER_UI, &platform->overlay) < 0)
        goto fail;
    memset(platform->overlay.vaddr, 0, platform->overlay.size);
    lv_init();
    lv_tick_set_cb(tick_ms);
    platform->display = lv_display_create(platform->width, platform->height);
    if (!platform->display) goto fail;
    lv_display_set_color_format(platform->display, LV_COLOR_FORMAT_ARGB8888);
    size_t bytes = (size_t)platform->width * 32 * 4;
    platform->draw_buffer = malloc(bytes);
    if (!platform->draw_buffer) goto fail;
    lv_display_set_user_data(platform->display, platform);
    lv_display_set_flush_cb(platform->display, flush_cb);
    lv_display_set_buffers(platform->display, platform->draw_buffer, NULL, bytes,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    if(hal_input_init_slider(&platform->input) <= 0) goto fail;
    return true;
fail:
    vp_platform_destroy(platform);
    return false;
}

#define VOLUME_FILE "/root/.epass/.video_player_volume"

int vp_volume_load(void)
{
    FILE *file = fopen(VOLUME_FILE, "r");
    int value = 100;
    if (file) {
        if (fscanf(file, "%d", &value) != 1 || value < 0 || value > 100) value = 100;
        fclose(file);
    }
    return value;
}

void vp_volume_save(int value)
{
    char temp[] = VOLUME_FILE ".XXXXXX";
    int fd = mkstemp(temp);
    if (fd < 0) { perror("volume"); return; }
    bool written = dprintf(fd, "%d\n", value) > 0;
    if (close(fd) || !written || rename(temp, VOLUME_FILE)) {
        perror("volume");
        unlink(temp);
    }
}

#define BACKLIGHT "/sys/class/backlight/backlight/"

static int read_level(const char *path)
{
    FILE *file = fopen(path, "r");
    int value;
    if (!file) return -1;
    bool ok = fscanf(file, "%d", &value) == 1;
    fclose(file);
    return ok ? value : -1;
}

int vp_backlight_get(void) { return read_level(BACKLIGHT "brightness"); }
int vp_backlight_max(void) { return read_level(BACKLIGHT "max_brightness"); }

bool vp_backlight_set(int level)
{
    FILE *file = fopen(BACKLIGHT "brightness", "w");
    if (!file) return false;
    bool ok = fprintf(file, "%d\n", level) > 0;
    return fclose(file) == 0 && ok;
}

void vp_platform_destroy(vp_platform_t *platform)
{
    hal_input_destroy(&platform->input);
    if(platform->display) lv_display_delete(platform->display);
    free(platform->draw_buffer);
    if (platform->mounted) hal_display_disable_layer_sync(&platform->drm, HAL_DISPLAY_LAYER_UI);
    if (platform->overlay.vaddr)
        hal_display_free_buffer(&platform->drm, HAL_DISPLAY_LAYER_UI, &platform->overlay);
    hal_display_destroy(&platform->drm);
    memset(platform, 0, sizeof(*platform));
}
