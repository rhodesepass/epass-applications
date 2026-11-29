#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <linux/input.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static ssize_t fake_read(int fd, void *buffer, size_t size);
static int fake_ioctl(int fd, unsigned long request, ...);
static int fake_close(int fd);
static DIR *fake_opendir(const char *path);
static int fake_clock_gettime(clockid_t id, struct timespec *ts);

#define read fake_read
#define ioctl fake_ioctl
#define close fake_close
#define opendir fake_opendir
#define clock_gettime fake_clock_gettime
#include "../src/hal_input.c"
#undef read
#undef ioctl
#undef close
#undef opendir
#undef clock_gettime

typedef struct {
    struct input_event events[128];
    unsigned head, tail;
    bool disconnected, closed;
    unsigned long keys[BITS(KEY_MAX + 1)];
    int x, flags;
} fake_device_t;

static fake_device_t devices[2];
static uint32_t clock_ms;

static ssize_t fake_read(int fd, void *buffer, size_t size)
{
    assert(fd >= 0 && fd < 2);
    assert(size == sizeof(struct input_event));
    fake_device_t *d = &devices[fd];
    if (d->head < d->tail) {
        memcpy(buffer, &d->events[d->head++], size);
        return (ssize_t)size;
    }
    if (d->disconnected) return 0;
    errno = EAGAIN;
    return -1;
}

static int fake_ioctl(int fd, unsigned long request, ...)
{
    request = (unsigned int)request;
    va_list args;
    va_start(args, request);
    void *out = va_arg(args, void *);
    va_end(args);
    fake_device_t *d = &devices[fd];
    if (request == EVIOCGKEY(sizeof(d->keys))) {
        memcpy(out, d->keys, sizeof(d->keys));
    } else if (request == EVIOCGABS(ABS_X) || request == EVIOCGABS(ABS_MISC)) {
        struct input_absinfo *abs = out;
        memset(abs, 0, sizeof(*abs));
        abs->value = request == EVIOCGABS(ABS_X) ? d->x : d->flags;
    } else {
        assert(!"unexpected ioctl");
    }
    return 0;
}

static int fake_close(int fd)
{
    devices[fd].closed = true;
    return 0;
}

static DIR *fake_opendir(const char *path)
{
    assert(!strcmp(path, "/dev/input"));
    errno = ENOENT;
    return NULL;
}

static int fake_clock_gettime(clockid_t id, struct timespec *ts)
{
    assert(id == CLOCK_MONOTONIC);
    ts->tv_sec = clock_ms / 1000;
    ts->tv_nsec = (clock_ms % 1000) * 1000000;
    return 0;
}

static void setup(hal_input_t *in, bool touch, int count)
{
    memset(devices, 0, sizeof(devices));
    clock_ms = 0;
    assert(hal_input_init(in) == 0);
    input_backend_t *b = in->backend;
    b->invert = false;
    for (int i = 0; i < count; ++i) {
        in->fds[i] = i;
        b->sources[i].touch = touch;
        b->sources[i].maximum = 1023;
    }
    in->fd_count = count;
    in->has_slider = touch && count > 0;
}

static void raw(int fd, unsigned short type, unsigned short code, int value)
{
    fake_device_t *d = &devices[fd];
    assert(d->tail < sizeof(d->events) / sizeof(d->events[0]));
    d->events[d->tail++] = (struct input_event){
        .time = {.tv_sec = clock_ms / 1000, .tv_usec = (clock_ms % 1000) * 1000},
        .type = type, .code = code, .value = value
    };
}

static void expect(hal_input_t *in, hal_key_t key, bool pressed, bool repeat)
{
    hal_input_event_t ev;
    assert(hal_input_next_event(in, &ev));
    assert(ev.key == key && ev.pressed == pressed && ev.repeat == repeat);
}

static void empty(hal_input_t *in)
{
    hal_input_event_t ev;
    assert(!hal_input_next_event(in, &ev));
}

static void expect_pulse(hal_input_t *in, hal_key_t key)
{
    expect(in, key, true, false);
    expect(in, key, false, false);
}

static void touch_start(int x)
{
    raw(0, EV_ABS, ABS_X, x);
    raw(0, EV_ABS, ABS_MISC, HAL_TOUCH_VALID);
    raw(0, EV_KEY, BTN_TOUCH, 1);
    raw(0, EV_SYN, SYN_REPORT, 0);
}

static void touch_end(void)
{
    raw(0, EV_KEY, BTN_TOUCH, 0);
    raw(0, EV_SYN, SYN_REPORT, 0);
}

static void test_slider_feedback(void)
{
    hal_input_t in;
    int position;
    unsigned progress;
    setup(&in, true, 1);
    touch_start(480);
    empty(&in);
    clock_ms = 300;
    assert(hal_input_slider_feedback(&in, &position, &progress));
    assert(position == 480 && progress == 50);
    raw(0, EV_ABS, ABS_X, 540);
    raw(0, EV_SYN, SYN_REPORT, 0);
    empty(&in);
    assert(hal_input_slider_feedback(&in, &position, &progress));
    assert(position == 540 && progress == 0);
    touch_end();
    empty(&in);
    assert(!hal_input_slider_feedback(&in, &position, &progress));
    hal_input_destroy(&in);
}

static void test_keys(void)
{
    const unsigned short codes[] = {KEY_1, KEY_UP, KEY_LEFT, KEY_2, KEY_DOWN,
        KEY_RIGHT, KEY_3, KEY_ENTER, KEY_4, KEY_ESC, KEY_BACK};
    const hal_key_t keys[] = {HAL_KEY_UP, HAL_KEY_UP, HAL_KEY_UP, HAL_KEY_DOWN,
        HAL_KEY_DOWN, HAL_KEY_DOWN, HAL_KEY_CONFIRM, HAL_KEY_CONFIRM,
        HAL_KEY_CANCEL, HAL_KEY_CANCEL, HAL_KEY_CANCEL};
    hal_input_t in;
    setup(&in, false, 1);
    for (unsigned i = 0; i < sizeof(codes) / sizeof(codes[0]); ++i) {
        raw(0, EV_KEY, codes[i], 1);
        raw(0, EV_KEY, codes[i], 2);
        raw(0, EV_KEY, codes[i], 0);
        expect(&in, keys[i], true, false);
        expect(&in, keys[i], true, true);
        expect(&in, keys[i], false, false);
    }
    raw(0, EV_KEY, KEY_POWER, 1);
    empty(&in);
    hal_input_destroy(&in);
}

static void test_frame_tap_and_hold(void)
{
    hal_input_t in;
    setup(&in, true, 1);
    in.suppress_scroll_after_hold = true;
    in.slider_step = 320;
    touch_start(512);
    raw(0, EV_KEY, KEY_3, 1);
    empty(&in);
    clock_ms = 30;
    raw(0, EV_KEY, KEY_3, 0);
    touch_end();
    expect_pulse(&in, HAL_KEY_CONFIRM);
    empty(&in);
    clock_ms = 100;
    raw(0, EV_KEY, BTN_TOUCH, 1);
    raw(0, EV_SYN, SYN_REPORT, 0);
    empty(&in);
    clock_ms = 699;
    empty(&in);
    clock_ms = 700;
    expect_pulse(&in, HAL_KEY_CANCEL);
    raw(0, EV_ABS, ABS_X, 150);
    raw(0, EV_SYN, SYN_REPORT, 0);
    empty(&in);
    int position;
    unsigned progress;
    assert(hal_input_slider_feedback(&in, &position, &progress));
    assert(position == 150 && progress == 0);
    touch_end();
    empty(&in);
    touch_start(1000);
    raw(0, EV_ABS, ABS_X, 681);
    raw(0, EV_SYN, SYN_REPORT, 0);
    empty(&in);
    raw(0, EV_ABS, ABS_X, 680);
    raw(0, EV_SYN, SYN_REPORT, 0);
    expect_pulse(&in, HAL_KEY_UP);
    empty(&in);
    raw(0, EV_ABS, ABS_X, 1000);
    raw(0, EV_SYN, SYN_REPORT, 0);
    expect_pulse(&in, HAL_KEY_DOWN);
    empty(&in);
    hal_input_destroy(&in);
}

static void test_normalized_frame(void)
{
    for (int invert = 0; invert < 2; ++invert) {
        hal_input_t in;
        setup(&in, true, 1);
        input_backend_t *b = in.backend;
        b->invert = invert != 0;
        b->sources[0].minimum = 100;
        b->sources[0].maximum = 2146;
        touch_start(100);
        empty(&in);
        raw(0, EV_ABS, ABS_X, 740);
        empty(&in);
        clock_ms = 20;
        raw(0, EV_SYN, SYN_REPORT, 0);
        expect_pulse(&in, invert ? HAL_KEY_UP : HAL_KEY_DOWN);
        expect_pulse(&in, invert ? HAL_KEY_UP : HAL_KEY_DOWN);
        empty(&in);
        hal_input_destroy(&in);
    }
}

static void test_shared_key_disconnect(void)
{
    hal_input_t in;
    setup(&in, false, 2);
    raw(0, EV_KEY, KEY_1, 1);
    expect(&in, HAL_KEY_UP, true, false);
    raw(1, EV_KEY, KEY_UP, 1);
    empty(&in);
    devices[0].disconnected = true;
    empty(&in);
    assert(devices[0].closed && in.fd_count == 1);
    devices[1].disconnected = true;
    expect(&in, HAL_KEY_UP, false, false);
    assert(devices[1].closed && in.fd_count == 0);
    empty(&in);
    hal_input_destroy(&in);
}

static void test_dropped_keys(void)
{
    hal_input_t in;
    setup(&in, false, 1);
    raw(0, EV_KEY, KEY_ENTER, 1);
    expect(&in, HAL_KEY_CONFIRM, true, false);
    set_bit(devices[0].keys, KEY_ENTER, true);
    raw(0, EV_SYN, SYN_DROPPED, 0);
    raw(0, EV_KEY, KEY_1, 1);
    raw(0, EV_SYN, SYN_REPORT, 0);
    expect(&in, HAL_KEY_CONFIRM, false, false);
    raw(0, EV_KEY, KEY_ENTER, 2);
    raw(0, EV_KEY, KEY_ENTER, 0);
    empty(&in);
    raw(0, EV_KEY, KEY_ENTER, 1);
    raw(0, EV_KEY, KEY_ENTER, 0);
    expect_pulse(&in, HAL_KEY_CONFIRM);
    hal_input_destroy(&in);
}

static void test_dropped_touch(void)
{
    hal_input_t in;
    setup(&in, true, 1);
    touch_start(512);
    empty(&in);
    set_bit(devices[0].keys, BTN_TOUCH, true);
    devices[0].x = 512;
    devices[0].flags = HAL_TOUCH_VALID;
    raw(0, EV_SYN, SYN_DROPPED, 0);
    raw(0, EV_SYN, SYN_REPORT, 0);
    empty(&in);
    clock_ms = 600;
    empty(&in);
    touch_end();
    empty(&in);
    clock_ms = 700;
    touch_start(512);
    empty(&in);
    clock_ms = 730;
    touch_end();
    expect_pulse(&in, HAL_KEY_CONFIRM);
    hal_input_destroy(&in);
}

static void expect_touch(hal_input_t *in, bool down, int x)
{
    hal_input_touch_event_t ev;
    assert(hal_input_next_touch(in, &ev));
    assert(ev.down == down && ev.x == x);
}

static void test_touch_events(void)
{
    hal_input_t in;
    hal_input_touch_event_t ev;
    setup(&in, false, 1);
    empty(&in);
    assert(!hal_input_next_touch(&in, &ev));
    hal_input_destroy(&in);

    setup(&in, true, 1);
    touch_start(512);
    empty(&in);
    expect_touch(&in, true, 512);
    raw(0, EV_ABS, ABS_X, 200);
    raw(0, EV_SYN, SYN_REPORT, 0);
    expect_pulse(&in, HAL_KEY_UP);
    empty(&in);
    expect_touch(&in, true, 200);
    touch_end();
    empty(&in);
    expect_touch(&in, false, 200);
    assert(!hal_input_next_touch(&in, &ev));

    input_backend_t *b = in.backend;
    b->invert = true;
    touch_start(0);
    empty(&in);
    expect_touch(&in, true, 1023);
    touch_end();
    empty(&in);
    expect_touch(&in, false, 1023);

    /* 不取位置时导航照旧；积压只留最近 16 帧，最后一帧是最新位置 */
    b->invert = false;
    touch_start(100);
    for (int x = 101; x <= 130; ++x) {
        raw(0, EV_ABS, ABS_X, x);
        raw(0, EV_SYN, SYN_REPORT, 0);
    }
    empty(&in);
    int n = 0, last = -1;
    while (hal_input_next_touch(&in, &ev)) {
        ++n;
        last = ev.x;
        assert(ev.down);
    }
    assert(n == 16 && last == 130);
    hal_input_destroy(&in);
}

static void test_slider_presence(void)
{
    hal_input_t in;
    setup(&in, true, 2);
    assert(hal_input_has_slider(&in));
    devices[0].disconnected = true;
    empty(&in);
    assert(hal_input_has_slider(&in));
    devices[1].disconnected = true;
    empty(&in);
    assert(!hal_input_has_slider(&in));
    hal_input_destroy(&in);
    setup(&in, false, 1);
    assert(!hal_input_has_slider(&in));
    hal_input_destroy(&in);
}

int main(void)
{
    test_slider_feedback();
    test_keys();
    test_frame_tap_and_hold();
    test_normalized_frame();
    test_shared_key_disconnect();
    test_dropped_keys();
    test_dropped_touch();
    test_touch_events();
    test_slider_presence();
    puts("input evdev replay tests passed");
    return 0;
}
