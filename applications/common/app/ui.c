#include "epass/app.h"
#include "media_platform.h"
#include "media_ui.h"
#include "hal_run.h"
#include <stdlib.h>
#include <time.h>

static media_platform_t platform;
static epass_touch_t touch;
static uint32_t pressed_at;
static bool failed;

void epass_fail(void)
{
    failed = true;
    epass_exit();
}

typedef struct font_entry {
    int px;
    lv_font_t *font;
    struct font_entry *next;
} font_entry_t;

static font_entry_t *fonts;

const lv_font_t *epass_font(int px)
{
    if(!platform.display || px <= 0) return LV_FONT_DEFAULT;
    for(font_entry_t *p = fonts; p; p = p->next)
        if(p->px == px) return p->font;
    font_entry_t *p = malloc(sizeof(*p));
    if(!p) return LV_FONT_DEFAULT;
    p->font = media_font(px);
    if(!p->font) {
        free(p);
        return LV_FONT_DEFAULT;
    }
    p->px = px;
    p->next = fonts;
    fonts = p;
    return p->font;
}

void epass_get_touch(epass_touch_t *out)
{
    if(out) *out = touch;
}

void epass_lvgl_wait(void)
{
    uint32_t wait = lv_timer_handler();
    hal_idle(LV_CLAMP(2, wait, 20));
}

media_platform_t *epass_platform(void)
{
    return &platform;
}

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void poll_input(const epass_app_t *app)
{
    static const epass_event_t map[HAL_KEY_COUNT] = {
        [HAL_KEY_UP] = EPASS_UP, [HAL_KEY_DOWN] = EPASS_DOWN,
        [HAL_KEY_CONFIRM] = EPASS_CONFIRM, [HAL_KEY_CANCEL] = EPASS_BACK
    };
    hal_input_event_t ev;
    for(int i = 0; i < 32 && epass_running() && hal_input_next_event(&platform.input, &ev); ++i) {
        if(ev.pressed && app->on_event && (unsigned)ev.key < HAL_KEY_COUNT)
            app->on_event(map[ev.key]);
    }
    hal_input_touch_event_t raw;
    while(hal_input_next_touch(&platform.input, &raw)) {
        if(raw.down && !touch.pressed) pressed_at = now_ms();
        touch.pressed = raw.down;
        touch.position = raw.x;
    }
    touch.duration = touch.pressed ? now_ms() - pressed_at : 0;
}

int epass_run(int argc, char **argv, const epass_app_t *app)
{
    if(!app || platform.buffers[0].vaddr || !epass_init(argc, argv)) return 1;
    int (*input)(hal_input_t *) = app->slider_only ? hal_input_init_slider : hal_input_init;
    bool ready = app->on_frame ? media_platform_open(&platform, input) : media_platform_init(&platform, input);
    if(!ready) return 1;
    int back = 1;
    failed = false;
    touch = (epass_touch_t){0};
    if(app->on_create) app->on_create();
    while(epass_running() && !platform.display_failed) {
        if(!app->manual_input) poll_input(app);
        if(epass_running() && app->on_tick) app->on_tick();
        if(!epass_running()) break;
        if(app->on_frame) {
            hal_buffer_t *buf = &platform.buffers[back];
            epass_surface_t surface = { (uint16_t *)buf->vaddr, platform.width, platform.height, buf->pitch };
            app->on_frame(&surface);
            if(hal_display_mount_layer(&platform.drm, HAL_DISPLAY_LAYER_UI, 0, 0, buf) < 0)
                platform.display_failed = true;
            back ^= 1;
        } else {
            epass_lvgl_wait();
        }
    }
    if(app->on_destroy) app->on_destroy();
    int result = failed || platform.display_failed ? 1 : 0;
    media_platform_destroy(&platform);
    while(fonts) {
        font_entry_t *p = fonts;
        fonts = p->next;
        lv_freetype_font_delete(p->font);
        free(p);
    }
    return result;
}
