#define _POSIX_C_SOURCE 200809L

#include "hal_input.h"
#include "hal_input_gestures.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define BITS(n) (((n) + 8 * sizeof(unsigned long) - 1) / (8 * sizeof(unsigned long)))
#define EVENT_QUEUE_SIZE 32
#define TOUCH_QUEUE_SIZE 16
#define READ_BUDGET 256

typedef struct {
    char path[PATH_MAX];
    bool touch, contact, dropped, frame_pending, side_button;
    int x, minimum, maximum;
    unsigned flags;
    unsigned long keys[BITS(KEY_MAX + 1)], blocked[BITS(KEY_MAX + 1)];
    hal_touch_gesture_t gesture;
} input_source_t;

typedef struct {
    input_source_t sources[HAL_INPUT_MAX_FDS];
    unsigned held[HAL_KEY_COUNT];
    hal_input_event_t queue[EVENT_QUEUE_SIZE];
    unsigned head, count;
    hal_input_touch_event_t touch_queue[TOUCH_QUEUE_SIZE];
    unsigned touch_head, touch_count;
    uint32_t scan_at;
    bool invert;
    bool use_side_button;
} input_backend_t;

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static bool bit(const unsigned long *bits, unsigned n)
{
    return !!(bits[n / (8 * sizeof(*bits))] & (1UL << (n % (8 * sizeof(*bits)))));
}

static void set_bit(unsigned long *bits, unsigned n, bool value)
{
    unsigned long mask = 1UL << (n % (8 * sizeof(*bits)));
    if (value) bits[n / (8 * sizeof(*bits))] |= mask;
    else bits[n / (8 * sizeof(*bits))] &= ~mask;
}

static int map_key(unsigned code, bool side_button)
{
    switch (code) {
    case KEY_0: return side_button ? HAL_KEY_CANCEL : -1;
    case KEY_1: case KEY_UP: case KEY_LEFT: return HAL_KEY_UP;
    case KEY_2: case KEY_DOWN: case KEY_RIGHT: return HAL_KEY_DOWN;
    case KEY_3: case KEY_ENTER: return HAL_KEY_CONFIRM;
    case KEY_4: case KEY_ESC: case KEY_BACK: return HAL_KEY_CANCEL;
    default: return -1;
    }
}

static void enqueue(input_backend_t *b, hal_input_event_t event)
{
    // 每次处理一个 evdev 事件后先交付队列；单帧至多产生 14 个导航边沿。
    if (b->count >= EVENT_QUEUE_SIZE) abort();
    unsigned tail = (b->head + b->count++) % EVENT_QUEUE_SIZE;
    b->queue[tail] = event;
}

static bool dequeue(input_backend_t *b, hal_input_event_t *ev)
{
    if (!b->count) return false;
    *ev = b->queue[b->head];
    b->head = (b->head + 1) % EVENT_QUEUE_SIZE;
    --b->count;
    return true;
}

static void enqueue_touch(input_backend_t *b, bool down, int x)
{
    if (b->touch_count == TOUCH_QUEUE_SIZE) {
        b->touch_head = (b->touch_head + 1) % TOUCH_QUEUE_SIZE;
        --b->touch_count;
    }
    unsigned tail = (b->touch_head + b->touch_count++) % TOUCH_QUEUE_SIZE;
    b->touch_queue[tail] = (hal_input_touch_event_t){down, x};
}

static bool dequeue_touch(input_backend_t *b, hal_input_touch_event_t *ev)
{
    if (!b->touch_count) return false;
    *ev = b->touch_queue[b->touch_head];
    b->touch_head = (b->touch_head + 1) % TOUCH_QUEUE_SIZE;
    --b->touch_count;
    return true;
}

static int normalize_x(const input_backend_t *b, const input_source_t *s)
{
    int64_t x = ((int64_t)s->x - s->minimum) * 1023 /
                ((int64_t)s->maximum - s->minimum);
    if (x < 0) x = 0;
    if (x > 1023) x = 1023;
    if (b->invert) x = 1023 - x;
    return (int)x;
}

static void pulse(input_backend_t *b, int key)
{
    // 另一设备正按住同一语义键时，不能用触摸的松开边沿解除它。
    if (b->held[key]) return;
    enqueue(b, (hal_input_event_t){.key = key, .pressed = true, .from_slider = true});
    enqueue(b, (hal_input_event_t){.key = key, .from_slider = true});
}

static void action(input_backend_t *b, hal_touch_action_t a)
{
    if (a == HAL_TOUCH_CONFIRM) pulse(b, HAL_KEY_CONFIRM);
    else if (a == HAL_TOUCH_BACK) pulse(b, HAL_KEY_CANCEL);
}

static void release_keys(input_backend_t *b, input_source_t *s)
{
    for (unsigned code = 0; code <= KEY_MAX; ++code) {
        int key = map_key(code, s->side_button);
        if (key >= 0 && bit(s->keys, code) && --b->held[key] == 0)
            enqueue(b, (hal_input_event_t){.key = key});
    }
    memset(s->keys, 0, sizeof(s->keys));
}

static bool resync(input_source_t *s, int fd)
{
    unsigned long keys[BITS(KEY_MAX + 1)] = {0};
    if (ioctl(fd, (int)EVIOCGKEY(sizeof(keys)), keys) < 0) return false;
    memcpy(s->blocked, keys, sizeof(keys));
    if (s->touch) {
        struct input_absinfo pos, status;
        if (ioctl(fd, (int)EVIOCGABS(ABS_X), &pos) < 0 ||
            ioctl(fd, (int)EVIOCGABS(ABS_MISC), &status) < 0) return false;
        s->x = pos.value;
        s->flags = (unsigned)status.value;
        s->contact = bit(keys, BTN_TOUCH);
        memset(&s->gesture, 0, sizeof(s->gesture));
        s->gesture.down = s->contact;
        s->gesture.blocked = s->contact;
        s->frame_pending = false;
    }
    return true;
}

static void scan_sources(hal_input_t *in)
{
    input_backend_t *b = in->backend;
    DIR *dir = opendir("/dev/input");
    b->scan_at = now_ms();
    if (!dir) return;
    struct dirent *ent;
    while ((ent = readdir(dir))) {
        if (strncmp(ent->d_name, "event", 5)) continue;
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "/dev/input/%s", ent->d_name);
        int slot = -1;
        bool found = false;
        for (int i = 0; i < HAL_INPUT_MAX_FDS; ++i) {
            if (in->fds[i] >= 0 && !strcmp(b->sources[i].path, path)) found = true;
            if (in->fds[i] < 0 && slot < 0) slot = i;
        }
        if (found || slot < 0) continue;
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned long keys[BITS(KEY_MAX + 1)] = {0}, axes[BITS(ABS_MAX + 1)] = {0};
        char name[128] = {0};
        ioctl(fd, (int)EVIOCGNAME(sizeof(name)), name);
        ioctl(fd, (int)EVIOCGBIT(EV_KEY, sizeof(keys)), keys);
        ioctl(fd, (int)EVIOCGBIT(EV_ABS, sizeof(axes)), axes);
        bool slider = !strcmp(name, "CH32 touch slider");
        bool touch = slider && bit(keys, BTN_TOUCH) && bit(axes, ABS_X) && bit(axes, ABS_MISC);
        bool nav = false;
        bool side_button = b->use_side_button && !strcmp(name, "keys");
        for (unsigned code = 0; code <= KEY_MAX; ++code)
            if (map_key(code, side_button) >= 0 && bit(keys, code)) nav = true;
        if ((in->slider_only && !touch) || (slider && !touch) || (!touch && !nav)) {
            close(fd);
            continue;
        }
        input_source_t *s = &b->sources[slot];
        memset(s, 0, sizeof(*s));
        s->side_button = side_button;
        s->touch = touch;
        if (touch) {
            struct input_absinfo pos;
            if (ioctl(fd, (int)EVIOCGABS(ABS_X), &pos) < 0 || pos.maximum <= pos.minimum) {
                close(fd);
                continue;
            }
            s->minimum = pos.minimum;
            s->maximum = pos.maximum;
        }
        int clock_id = CLOCK_MONOTONIC;
        if (ioctl(fd, EVIOCSCLOCKID, &clock_id) < 0 || !resync(s, fd)) {
            close(fd);
            continue;
        }
        snprintf(s->path, sizeof(s->path), "%s", path);
        in->fds[slot] = fd;
        ++in->fd_count;
        in->has_slider |= touch;
        fprintf(stderr, "hal_input: %s: %s (%s)\n", path, name, touch ? "slider" : "keys");
    }
    closedir(dir);
}

static int init_sources(hal_input_t *in, bool slider_only, bool side_button)
{
    if (!in) return 0;
    memset(in, 0, sizeof(*in));
    for (int i = 0; i < HAL_INPUT_MAX_FDS; ++i) in->fds[i] = -1;
    input_backend_t *b = calloc(1, sizeof(*b));
    if (!b) return 0;
    in->backend = b;
    b->use_side_button = side_button;
    in->slider_only = slider_only;
    const char *invert = getenv("EPASS_TOUCH_INVERT");
    b->invert = invert && !strcmp(invert, "1");
    scan_sources(in);
    return in->fd_count;
}

int hal_input_init(hal_input_t *in)
{
    return init_sources(in, false, false);
}

int hal_input_init_slider(hal_input_t *in)
{
    return init_sources(in, true, false);
}

int hal_input_init_with_side_button(hal_input_t *in)
{
    return init_sources(in, false, true);
}

bool hal_input_slider_feedback(const hal_input_t *in, int *position, unsigned *progress)
{
    const input_backend_t *b = in->backend;
    if (!b) return false;
    for (int i = 0; i < HAL_INPUT_MAX_FDS; ++i) {
        const hal_touch_gesture_t *g = &b->sources[i].gesture;
        if (in->fds[i] < 0 || !g->down || g->blocked) continue;
        uint32_t elapsed = now_ms() - g->started;
        *position = g->last;
        *progress = g->moved ? 0 : elapsed >= HAL_TOUCH_HOLD_MS ? 100 :
                    elapsed * 100 / HAL_TOUCH_HOLD_MS;
        return true;
    }
    return false;
}

void hal_input_destroy(hal_input_t *in)
{
    if (!in) return;
    if (in->backend) {
        for (int i = 0; i < HAL_INPUT_MAX_FDS; ++i) {
            if (in->fds[i] >= 0) close(in->fds[i]);
            in->fds[i] = -1;
        }
        free(in->backend);
        in->backend = NULL;
    }
    in->fd_count = 0;
    in->has_slider = false;
}

static void key_event(input_backend_t *b, input_source_t *s, const struct input_event *ev)
{
    int key = map_key(ev->code, s->side_button);
    if (key < 0 || ev->value < 0 || ev->value > 2) return;
    if (bit(s->blocked, ev->code)) {
        if (!ev->value) set_bit(s->blocked, ev->code, false);
        return;
    }
    bool down = bit(s->keys, ev->code);
    if (ev->value == 2) {
        if (down) enqueue(b, (hal_input_event_t){.key = key, .pressed = true, .repeat = true});
    } else if (ev->value && !down) {
        set_bit(s->keys, ev->code, true);
        if (b->held[key]++ == 0) enqueue(b, (hal_input_event_t){.key = key, .pressed = true});
    } else if (!ev->value && down) {
        set_bit(s->keys, ev->code, false);
        if (--b->held[key] == 0) enqueue(b, (hal_input_event_t){.key = key});
    }
}

static bool process_event(hal_input_t *in, input_source_t *s, int fd,
                          const struct input_event *ev)
{
    input_backend_t *b = in->backend;
    if (ev->type == EV_SYN && ev->code == SYN_DROPPED) {
        release_keys(b, s);
        hal_touch_cancel(&s->gesture);
        s->dropped = true;
        return true;
    }
    if (s->dropped) {
        if (ev->type == EV_SYN && ev->code == SYN_REPORT) {
            s->dropped = false;
            return resync(s, fd);
        }
        return true;
    }
    if (!s->touch) {
        if (ev->type == EV_KEY) key_event(b, s, ev);
        return true;
    }
    // CH32 兼容键码与绝对坐标来自同一接触，只消费坐标，避免重复导航。
    if (ev->type == EV_ABS || ev->type == EV_KEY) s->frame_pending = true;
    if (ev->type == EV_ABS && ev->code == ABS_X) s->x = ev->value;
    if (ev->type == EV_ABS && ev->code == ABS_MISC) s->flags = (unsigned)ev->value;
    if (ev->type == EV_KEY && ev->code == BTN_TOUCH) s->contact = ev->value != 0;
    if (ev->type == EV_SYN && ev->code == SYN_REPORT) {
        int x = normalize_x(b, s);
        enqueue_touch(b, s->contact, x);
        uint32_t stamp = (uint32_t)((uint64_t)ev->time.tv_sec * 1000 + ev->time.tv_usec / 1000);
        int steps;
        action(b, hal_touch_frame(&s->gesture, s->contact, x, s->flags, stamp, in->slider_step, &steps));
        if (in->suppress_scroll_after_hold && s->gesture.held) steps = 0;
        while (steps) {
            pulse(b, steps > 0 ? HAL_KEY_DOWN : HAL_KEY_UP);
            steps += steps > 0 ? -1 : 1;
        }
        s->frame_pending = false;
    }
    return true;
}

static void disconnect_source(hal_input_t *in, int index)
{
    input_backend_t *b = in->backend;
    release_keys(b, &b->sources[index]);
    close(in->fds[index]);
    in->fds[index] = -1;
    --in->fd_count;
    memset(&b->sources[index], 0, sizeof(b->sources[index]));
    in->has_slider = false;
    for (int i = 0; i < HAL_INPUT_MAX_FDS; ++i)
        if (in->fds[i] >= 0 && b->sources[i].touch) in->has_slider = true;
}

bool hal_input_next_event(hal_input_t *in, hal_input_event_t *ev)
{
    if (!in || !ev || !in->backend) return false;
    input_backend_t *b = in->backend;
    if (dequeue(b, ev)) return true;
    if ((uint32_t)(now_ms() - b->scan_at) >= 1000) scan_sources(in);
    for (int i = 0; i < HAL_INPUT_MAX_FDS; ++i) {
        if (in->fds[i] < 0) continue;
        input_source_t *s = &b->sources[i];
        for (int n = 0; n < READ_BUDGET; ++n) {
            struct input_event raw;
            ssize_t size = read(in->fds[i], &raw, sizeof(raw));
            if (size == sizeof(raw)) {
                if (!process_event(in, s, in->fds[i], &raw)) disconnect_source(in, i);
                if (dequeue(b, ev)) return true;
                if (in->fds[i] < 0) break;
                continue;
            }
            if (size < 0 && errno == EINTR) continue;
            if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                if (s->touch && !s->dropped && !s->frame_pending)
                    action(b, hal_touch_tick(&s->gesture, now_ms()));
            } else {
                disconnect_source(in, i);
            }
            if (dequeue(b, ev)) return true;
            break;
        }
    }
    return false;
}

bool hal_input_next_touch(hal_input_t *in, hal_input_touch_event_t *ev)
{
    if (!in || !ev || !in->backend) return false;
    return dequeue_touch(in->backend, ev);
}
