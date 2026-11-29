#include "hal_input.h"
#include "hal_input_gestures.h"
#include <emscripten.h>
#include <string.h>

static hal_touch_gesture_t gesture;
static hal_input_t *input;
static hal_input_event_t actions[32];
static unsigned head, count;

static void enqueue(hal_key_t action, bool from_slider)
{
    if (count < 32) actions[(head + count++) % 32] =
        (hal_input_event_t){.key = action, .pressed = true, .from_slider = from_slider};
}

EMSCRIPTEN_KEEPALIVE void slider_frame(int down, int position, unsigned flags, int mouse)
{
    int steps;
    uint32_t now = (uint32_t)emscripten_get_now();
    bool click = mouse && !down && flags == HAL_TOUCH_VALID && gesture.down &&
                 !gesture.blocked && !gesture.moved && !gesture.held &&
                 now - gesture.started < HAL_TOUCH_TAP_MIN_MS;
    hal_touch_action_t action = hal_touch_frame(&gesture, down, position, flags, now, input->slider_step, &steps);
    if (click) action = HAL_TOUCH_CONFIRM;
    if (action == HAL_TOUCH_CONFIRM) enqueue(HAL_KEY_CONFIRM, true);
    if (action == HAL_TOUCH_BACK) enqueue(HAL_KEY_CANCEL, true);
    if (input->suppress_scroll_after_hold && gesture.held) steps = 0;
    while (steps) {
        enqueue(steps > 0 ? HAL_KEY_DOWN : HAL_KEY_UP, true);
        steps += steps > 0 ? -1 : 1;
    }
}

EM_JS(void, install_slider, (), {
    var canvas = document.getElementById('canvas');
    canvas.style.touchAction = 'none';
    var active = null;
    function frame(e, down, flags) {
        var rect = canvas.getBoundingClientRect();
        var y = (e.clientY - rect.top) / rect.height * 640;
        var position = Math.max(0, Math.min(1023, Math.round((y - 112) * 1023 / 240)));
        Module._slider_frame(down, position, flags, e.pointerType === 'mouse');
    }
    canvas.onpointerdown = function(e) {
        if (active !== null || !e.isPrimary) { if (active !== null) frame(e, 1, 2); return; }
        if (e.button !== 0) return;
        active = e.pointerId;
        canvas.setPointerCapture(active);
        frame(e, 1, 1);
    };
    canvas.onpointermove = function(e) { if (active === e.pointerId) frame(e, 1, 1); };
    canvas.onpointerup = canvas.onpointercancel = canvas.onlostpointercapture = function(e) {
        if (active !== e.pointerId) return;
        active = null;
        if (e.type === 'pointerup') frame(e, 1, 1);
        frame(e, 0, e.type === 'pointerup' ? 1 : 4);
    };
    Module.sliderBlur = function() {
        if (active !== null) {
            active = null;
            Module._slider_frame(0, 0, 4, 0);
        }
    };
    window.addEventListener('blur', Module.sliderBlur);
});

int hal_input_init_slider(hal_input_t *in)
{
    memset(&gesture, 0, sizeof(gesture));
    head = count = 0;
    *in = (hal_input_t){.fd_count = 1, .has_slider = true, .slider_only = true};
    input = in;
    install_slider();
    return 1;
}

bool hal_input_next_event(hal_input_t *in, hal_input_event_t *ev)
{
    (void)in;
    if (hal_touch_tick(&gesture, (uint32_t)emscripten_get_now()) == HAL_TOUCH_BACK)
        enqueue(HAL_KEY_CANCEL, true);
    if (!count) return false;
    *ev = actions[head];
    head = (head + 1) % 32;
    --count;
    return true;
}

EMSCRIPTEN_KEEPALIVE void slider_preview_key(int key)
{
    if (key >= 0 && key < HAL_KEY_COUNT) enqueue((hal_key_t)key, false);
}

EM_JS(void, install_keys, (), {
    Module.sliderKey = function(e) {
        var map = {ArrowUp:0, ArrowLeft:0, Digit1:0, ArrowDown:1, ArrowRight:1,
                   Digit2:1, Enter:2, Digit3:2, Escape:3, Digit4:3};
        if (!Object.prototype.hasOwnProperty.call(map, e.code) || e.altKey || e.ctrlKey || e.metaKey) return;
        e.preventDefault();
        Module._slider_preview_key(map[e.code]);
    };
    window.addEventListener('keydown', Module.sliderKey);
});

int hal_input_init(hal_input_t *in)
{
    hal_input_init_slider(in);
    install_keys();
    return 1;
}

bool hal_input_next_touch(hal_input_t *in, hal_input_touch_event_t *ev)
{
    (void)in;
    (void)ev;
    return false;
}

bool hal_input_slider_feedback(const hal_input_t *in, int *position, unsigned *progress)
{
    (void)in;
    if (!gesture.down || gesture.blocked) return false;
    uint32_t elapsed = (uint32_t)emscripten_get_now() - gesture.started;
    *progress = gesture.moved ? 0 : elapsed >= HAL_TOUCH_HOLD_MS ? 100 :
                elapsed * 100 / HAL_TOUCH_HOLD_MS;
    *position = gesture.last;
    return true;
}

void hal_input_destroy(hal_input_t *in)
{
    (void)in;
    EM_ASM({
        var c = document.getElementById('canvas');
        c.onpointerdown = c.onpointerup = c.onpointermove = c.onpointercancel = c.onlostpointercapture = null;
        window.removeEventListener('blur', Module.sliderBlur);
        if (Module.sliderKey) window.removeEventListener('keydown', Module.sliderKey);
    });
}
