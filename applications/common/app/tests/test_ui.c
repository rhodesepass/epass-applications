#include "epass/app.h"
#include "media_platform.h"
#include <assert.h>
#include <string.h>

static uint16_t pixels[2][160 * 120];
static int allocated, presented, frames, events, closed, destroyed;
static bool fail_commit;

int hal_display_init(hal_display_t *drm)
{
    (void)drm;
    allocated = presented = frames = 0;
    return 0;
}

int hal_display_display_size(const hal_display_t *drm, int *width, int *height)
{
    (void)drm;
    *width = 160;
    *height = 120;
    return 0;
}

int hal_display_init_layer(hal_display_t *drm, int layer, int w, int h, hal_display_layer_mode_t mode)
{
    (void)drm;
    assert(layer == 2 && w == 160 && h == 120 && mode == HAL_DISPLAY_LAYER_MODE_RGB565);
    return 0;
}

int hal_display_allocate_buffer(hal_display_t *drm, int layer, hal_buffer_t *buf)
{
    (void)drm;
    assert(layer == 2 && allocated < 2);
    buf->pitch = 320;
    buf->vaddr = (uint8_t *)pixels[allocated++];
    return 0;
}

int hal_display_mount_layer(hal_display_t *drm, int layer, int x, int y, hal_buffer_t *buf)
{
    (void)drm;
    assert(layer == 2 && !x && !y && buf->vaddr);
    return ++presented > 1 && fail_commit ? -1 : 0;
}

int hal_display_free_buffer(hal_display_t *drm, int layer, hal_buffer_t *buf)
{
    (void)drm;
    assert(layer == 2 && buf->vaddr);
    --allocated;
    return 0;
}

int hal_display_stop(hal_display_t *drm) { (void)drm; return 0; }
int hal_display_destroy(hal_display_t *drm) { (void)drm; ++closed; return 0; }
int hal_input_init(hal_input_t *in) { (void)in; return 1; }
int hal_input_init_slider(hal_input_t *in) { (void)in; return 0; }
void hal_input_destroy(hal_input_t *in) { (void)in; }
bool hal_input_slider_feedback(const hal_input_t *in, int *position, unsigned *progress)
{
    (void)in;
    (void)position;
    (void)progress;
    return false;
}

bool hal_input_next_event(hal_input_t *in, hal_input_event_t *event)
{
    (void)in;
    static int n;
    if(n >= 8) return false;
    event->key = (hal_key_t)(n / 2);
    event->pressed = !(n++ % 2);
    return true;
}

bool hal_input_next_touch(hal_input_t *in, hal_input_touch_event_t *event)
{
    (void)in;
    static bool sent;
    if(sent) return false;
    *event = (hal_input_touch_event_t){ .down = true, .x = 234 };
    sent = true;
    return true;
}

static void create(void)
{
    lv_label_set_text(lv_label_create(lv_screen_active()), "hello");
}

static void event(epass_event_t key)
{
    const epass_event_t expected[] = { EPASS_UP, EPASS_DOWN, EPASS_CONFIRM, EPASS_BACK };
    assert(events < 4 && key == expected[events]);
    ++events;
}

static void tick(void)
{
    epass_touch_t touch;
    epass_get_touch(&touch);
    assert(touch.pressed && touch.position == 234);
    if(++frames == 2) epass_exit();
}

static void frame(const epass_surface_t *s)
{
    assert(s->width == 160 && s->height == 120 && s->stride == 320);
    assert(s->pixels == pixels[(frames + 1) % 2]);
    if(++frames == 3) epass_exit();
}

static void destroy(void) { ++destroyed; }

int main(void)
{
    epass_app_t app = { .on_create = create, .on_event = event, .on_tick = tick, .on_destroy = destroy };
    assert(epass_run(0, NULL, &app) == 0);
    assert(events == 4 && presented > 1 && destroyed == 1 && closed == 1 && !allocated);
    app = (epass_app_t){ .on_frame = frame, .on_destroy = destroy };
    assert(epass_run(0, NULL, &app) == 0);
    assert(frames == 3 && presented == 4 && destroyed == 2 && closed == 2 && !allocated);
    fail_commit = true;
    assert(epass_run(0, NULL, &app) == 1);
    assert(frames == 1 && destroyed == 3 && closed == 3 && !allocated);
    app = (epass_app_t){ .on_create = epass_fail, .on_destroy = destroy };
    assert(epass_run(0, NULL, &app) == 1);
    assert(destroyed == 4 && closed == 4 && !allocated);
    app.slider_only = true;
    assert(epass_run(0, NULL, &app) == 1);
    assert(destroyed == 4 && closed == 5 && !allocated);
    return 0;
}
