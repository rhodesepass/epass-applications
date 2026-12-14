#pragma once

#include "hal_display.h"
#include "hal_input.h"
#include <lvgl.h>
#include <stdbool.h>

typedef enum {
    TUTORIAL_KEY_NONE = 0,
    TUTORIAL_KEY_PREV,
    TUTORIAL_KEY_NEXT,
    TUTORIAL_KEY_ENTER,
    TUTORIAL_KEY_BACK
} tutorial_key_t;

typedef struct {
    hal_display_t drm;
    hal_buffer_t buffers[2];
    lv_display_t *display;
    lv_display_t *chrome_display;
    hal_buffer_t chrome_buffers[2];
    uint8_t *chrome_cache;
    struct chrome_span *chrome_dirty;
    int chrome_back;
    uint8_t chrome_alpha;
    bool exit_snapshot;
    bool chrome_alpha_failed;
    bool video_owns_page;
    int front, page_x, page_y;
    hal_buffer_t shade_buffer;
    int palette_fd;
    uint32_t saved_entry;
    bool palette_shade;
    bool motion_failed;
    bool transitioning, display_failed;
    bool page_presented, chrome_presented;
    hal_input_t input;
    int width, height;
    /* 翻页过渡用的遮罩层。拿不到第二个 plane 或它不支持 alpha 时为 false,
     * 此时所有 overlay 调用退化成空操作 (host 预览工具也走这条路) */
    hal_buffer_t overlay_buf;
    int page_layer;
    int mask_layer;
    bool has_overlay;
    bool slider_guide;
    bool slider_down;  /* 当前这次接触还按着 */
    bool slider_turned; /* 这次接触已经翻过一页 */
} tutorial_platform_t;

enum { TUTORIAL_BODY_Y = 40, TUTORIAL_BODY_HEIGHT = 593, TUTORIAL_SHADE_WIDTH = 350 };

bool tutorial_platform_init(tutorial_platform_t *platform);
void tutorial_platform_destroy(tutorial_platform_t *platform);
tutorial_key_t tutorial_platform_read_key(tutorial_platform_t *platform);
bool tutorial_platform_position_page(tutorial_platform_t *platform, int x);
bool tutorial_platform_chrome_alpha(tutorial_platform_t *platform, uint8_t alpha);
bool tutorial_platform_exit_alpha(tutorial_platform_t *platform, uint8_t alpha);
void tutorial_platform_shade(tutorial_platform_t *platform, uint8_t opacity);
void tutorial_platform_enable_page_shade(tutorial_platform_t *platform);
void tutorial_platform_set_brightness(int level);

/* 遮罩层填成纯色 RGB565。透明度走 plane alpha。 */
void tutorial_platform_overlay_fill(tutorial_platform_t *platform, uint16_t rgb565);
/* alpha 从 from 渐变到 to (0..255), 同步阻塞约 ms 毫秒。to==0 时收尾自动卸载图层。
 * 调用者须保证此间不碰 lv_timer_handler —— DRM commit 全在主线程, 借此免掉锁 */
void tutorial_platform_overlay_fade(tutorial_platform_t *platform, int from, int to, int ms);
