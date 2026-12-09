#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usb/ch9.h>
#include <linux/usb/functionfs.h>
#include <pthread.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "hal_display.h"
#include "waiting.h"
#include "hal_input.h"
#include <srgnvdec/stream.h>

#define MAX_AU (1024 * 1024)
#define VIDEO HAL_DISPLAY_LAYER_VIDEO
static hal_display_t drm;
static hal_buffer_t waiting, exit_popup;
static struct srgnvdec_stream *stream;
static struct vdec_frame *current, *retiring;
static uint32_t fbs[VDEC_PP_MAX_FRAMES], handles[VDEC_PP_MAX_FRAMES];
static unsigned int presented;
static unsigned char payload[MAX_AU];
static pthread_mutex_t flip_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t flip_changed = PTHREAD_COND_INITIALIZER;
static uint32_t next_fb;
static bool flip_failed, finish_flips;
static uint64_t decode_ns, commit_ns;
static atomic_bool video_ready, rx_done;
static atomic_uint activity_ms;
static int ep_out, ep_in;

static uint64_t monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void *flip_loop(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&flip_lock);
    for (;;) {
        while (!next_fb && !finish_flips)
            pthread_cond_wait(&flip_changed, &flip_lock);
        if (!next_fb) break;
        hal_buffer_t buffer = {.fb_id = next_fb};
        pthread_mutex_unlock(&flip_lock);
        uint64_t start = monotonic_ns();
        int rc = hal_display_mount_layer_rect(&drm, VIDEO, 0, 0, &buffer, 720, 1280, 720, 1280);
        if (rc == 0) atomic_store(&video_ready, true);
        pthread_mutex_lock(&flip_lock);
        commit_ns += monotonic_ns() - start;
        if (rc < 0) flip_failed = true;
        else presented++;
        next_fb = 0;
        pthread_cond_broadcast(&flip_changed);
    }
    pthread_mutex_unlock(&flip_lock);
    return NULL;
}

static bool wait_flip(void)
{
    pthread_mutex_lock(&flip_lock);
    while (next_fb) pthread_cond_wait(&flip_changed, &flip_lock);
    bool ok = !flip_failed;
    pthread_mutex_unlock(&flip_lock);
    return ok;
}

struct __attribute__((packed)) interface_set {
    struct usb_interface_descriptor interface;
    struct usb_endpoint_descriptor_no_audio out, in;
};

static struct interface_set descriptors(unsigned int packet)
{
    struct interface_set d = {
        .interface = { .bLength = USB_DT_INTERFACE_SIZE, .bDescriptorType = USB_DT_INTERFACE,
            .bNumEndpoints = 2, .bInterfaceClass = USB_CLASS_VENDOR_SPEC,
            .bInterfaceSubClass = 0x45, .bInterfaceProtocol = 1 },
        .out = { .bLength = USB_DT_ENDPOINT_SIZE, .bDescriptorType = USB_DT_ENDPOINT,
            .bEndpointAddress = 1, .bmAttributes = USB_ENDPOINT_XFER_BULK,
            .wMaxPacketSize = htole16(packet) },
    };
    d.in = d.out;
    d.in.bEndpointAddress = USB_DIR_IN | 2;
    return d;
}

static int setup(int ep0)
{
    struct __attribute__((packed)) {
        struct usb_functionfs_descs_head_v2 head;
        uint32_t fs_count, hs_count;
        struct interface_set fs, hs;
    } d = {
        .head = { htole32(FUNCTIONFS_DESCRIPTORS_MAGIC_V2), htole32(sizeof(d)),
            htole32(FUNCTIONFS_HAS_FS_DESC | FUNCTIONFS_HAS_HS_DESC) },
        .fs_count = htole32(3), .hs_count = htole32(3),
        .fs = descriptors(64), .hs = descriptors(512),
    };
    struct usb_functionfs_strings_head strings = {
        .magic = htole32(FUNCTIONFS_STRINGS_MAGIC), .length = htole32(sizeof(strings)),
    };
    return write(ep0, &d, sizeof(d)) == sizeof(d) &&
           write(ep0, &strings, sizeof(strings)) == sizeof(strings) ? 0 : -1;
}

static int configure(unsigned int size)
{
    struct srgnvdec_stream_config config = {.output_buffers = 2, .output_buffer_size = MAX_AU};
    struct vdec_transform identity = {0};
    if (stream || srgnvdec_stream_open_hevc_live(&stream, payload, size) < 0)
        return -1;
    const struct srgnvdec_stream_info *info = srgnvdec_stream_get_info(stream);
    if (info->display_width != 720 || info->display_height != 1280 ||
        info->coded_width > 768 || info->coded_height > 1280 ||
        info->capture_buffers > 12 || info->reorder_depth)
        return -1;
    config.capture_buffers = info->capture_buffers;
    if (srgnvdec_stream_start(stream, &config) < 0 ||
        srgnvdec_stream_attach_pp(stream, &identity, 0) < 0)
        return -1;
    struct vdec_out_geom geom;
    srgnvdec_stream_output_geom(stream, &geom);
    for (unsigned int i = 0; i < srgnvdec_stream_output_count(stream); i++)
        if (hal_display_import_dmabuf_fb(&drm, srgnvdec_stream_output_dmabuf(stream, i),
            geom.width, geom.height, geom.bytesperline, geom.uv_offset, &fbs[i], &handles[i]) < 0)
            return -1;
    return 0;
}

static int display(unsigned int size)
{
    uint64_t start = monotonic_ns();
    if (!stream || srgnvdec_stream_decode_hevc_au(stream, payload, size) != SRGNVDEC_STREAM_OK)
        return -1;
    decode_ns += monotonic_ns() - start;
    int slot = srgnvdec_stream_next_output(stream, false);
    if (slot < 0)
        return -1;
    struct vdec_frame *frame = srgnvdec_stream_frame_acquire(stream, slot);
    if (!frame)
        return -1;
    if (!wait_flip()) {
        srgnvdec_stream_frame_release(stream, frame);
        return -1;
    }
    /* commit 完成前旧缓冲仍可能被扫描。借还 DPB 帧只在解码线程进行。 */
    srgnvdec_stream_frame_release(stream, retiring);
    retiring = current;
    current = frame;
    pthread_mutex_lock(&flip_lock);
    next_fb = fbs[frame->slot];
    pthread_cond_signal(&flip_changed);
    pthread_mutex_unlock(&flip_lock);
    return 0;
}

/* 只允许在端点 I/O 期间取消线程；解码器和帧缓冲始终在完整的一帧边界交还。 */
static ssize_t endpoint_io(bool send, void *data, size_t size)
{
    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
    ssize_t n = send ? write(ep_in, data, size) : read(ep_out, data, size);
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
    return n;
}

static int receive(void)
{
    for (;;) {
        struct { char tag[4]; uint32_t length; } header;
        if (endpoint_io(false, &header, sizeof(header)) != sizeof(header))
            return -1;
        unsigned int size = le32toh(header.length);
        if (stream || size)
            atomic_store(&activity_ms, (unsigned)(monotonic_ns() / 1000000));
        if (!memcmp(header.tag, "PING", 4) && !size) {
            continue;
        }
        if (!memcmp(header.tag, "END1", 4) && !size) {
            if (!wait_flip()) return -1;
            uint32_t count = htole32(presented);
            return endpoint_io(true, &count, sizeof(count)) == sizeof(count) ? 0 : -1;
        }
        int config = !memcmp(header.tag, "CFG1", 4);
        if ((!config && memcmp(header.tag, "HEV1", 4)) || !size || size > MAX_AU)
            return -1;
        for (unsigned int pos = 0; pos < size;) {
            unsigned int chunk = size - pos;
            if (chunk > 16384) chunk = 16384;
            ssize_t n = endpoint_io(false, payload + pos, chunk);
            if (n <= 0) return -1;
            pos += n;
        }
        if ((config ? configure(size) : display(size)) < 0) {
            fprintf(stderr, "USB display: %.4s failed\n", header.tag);
            return -1;
        }
    }
}

static void *read_session(void *unused)
{
    (void)unused;
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
    receive();
    atomic_store(&rx_done, true);
    return NULL;
}

static void close_session(pthread_t rx)
{
    pthread_cancel(rx);
    pthread_join(rx, NULL);
    wait_flip();
    if (current) hal_display_disable_layer_sync(&drm, VIDEO);
    if (current) srgnvdec_stream_frame_release(stream, current);
    if (retiring) srgnvdec_stream_frame_release(stream, retiring);
    for (unsigned i = 0; i < VDEC_PP_MAX_FRAMES; i++)
        if (fbs[i]) hal_display_rm_fb(&drm, fbs[i], handles[i]);
    srgnvdec_stream_close(stream);
    if (presented) fprintf(stderr, "USB display: presented %u frames\n", presented);
    memset(fbs, 0, sizeof(fbs));
    stream = NULL;
    current = retiring = NULL;
    presented = 0;
    decode_ns = commit_ns = 0;
    flip_failed = false;
    atomic_store(&video_ready, false);
    atomic_store(&activity_ms, 0);
}

static int supervise(int ep0, int wheel)
{
    hal_input_t input = {0};
    hal_input_init_with_side_button(&input);
    input.suppress_scroll_after_hold = true;
    pthread_t rx;
    bool running = false, confirm = false;
    int rc = 0;
    int scroll = 0;
    uint64_t key_down = 0, confirm_until = 0;
    for (;;) {
        struct pollfd p = {.fd = ep0, .events = POLLIN};
        int ready = poll(&p, 1, 25);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0 || (p.revents & (POLLERR | POLLHUP | POLLNVAL))) { rc = 1; break; }
        struct usb_functionfs_event event;
        bool reset = false, start = false, handshake = false;
        if (ready && read(ep0, &event, sizeof(event)) == sizeof(event)) {
            reset = event.type == FUNCTIONFS_DISABLE || event.type == FUNCTIONFS_UNBIND;
            start = event.type == FUNCTIONFS_ENABLE;
            if (event.type == FUNCTIONFS_SETUP) {
                handshake = event.u.setup.bRequestType == (USB_TYPE_VENDOR | USB_RECIP_INTERFACE) &&
                            event.u.setup.bRequest == 0x45 && !event.u.setup.wLength;
                if (!handshake) {
                    ssize_t stall = event.u.setup.bRequestType & USB_DIR_IN ?
                                    read(ep0, NULL, 0) : write(ep0, NULL, 0);
                    if (stall < 0 && errno != EL2HLT && errno != EIDRM) perror("stall setup");
                }
                start = handshake;
            }
        }
        unsigned last = atomic_load(&activity_ms);
        unsigned now = (unsigned)(monotonic_ns() / 1000000);
        if (running && (reset || start || atomic_load(&rx_done) || (last && now - last > 15000))) {
            close_session(rx);
            running = false;
        }
        if (start) {
            atomic_store(&rx_done, false);
            running = pthread_create(&rx, NULL, read_session, NULL) == 0;
            if (!running) { rc = 1; break; }
            if (handshake && read(ep0, NULL, 0) < 0) perror("session setup");
        }
        hal_input_event_t key;
        bool exit_requested = false;
        uint64_t key_time = monotonic_ns() / 1000000;
        if (confirm && key_time >= confirm_until) confirm = false;
        while (hal_input_next_event(&input, &key)) {
            if (key.from_slider) {
                if (key.pressed && !confirm && atomic_load(&video_ready)) {
                    if (key.key == HAL_KEY_UP && scroll < 127) ++scroll;
                    if (key.key == HAL_KEY_DOWN && scroll > -127) --scroll;
                }
                continue;
            }
            if (key.repeat || key.key != HAL_KEY_CANCEL) continue;
            if (key.pressed) key_down = key_time;
            else if (key_down) {
                if (key_time - key_down < 600) {
                    if (confirm) { exit_requested = true; break; }
                    confirm = true;
                    confirm_until = key_time + 5000;
                }
                key_down = 0;
            }
        }
        if (exit_requested) break;
        if (reset || start || confirm || !atomic_load(&video_ready)) scroll = 0;
        if (scroll) {
            int8_t report[] = {0, 0, 0, (int8_t)scroll};
            if (write(wheel, report, sizeof(report)) >= 0 ||
                (errno != EAGAIN && errno != EINTR)) scroll = 0;
        }
        bool idle = !atomic_load(&video_ready);
        if (idle != (waiting.fb_id != 0)) {
            if (idle) show_panel(&drm, &waiting, HAL_DISPLAY_LAYER_UI);
            else hide_panel(&drm, &waiting, HAL_DISPLAY_LAYER_UI);
            fprintf(stderr, "USB display: %s\n", idle ? "waiting" : "streaming");
        }
        if (confirm != (exit_popup.fb_id != 0)) {
            if (confirm) {
                if (show_panel(&drm, &exit_popup, HAL_DISPLAY_LAYER_TOP) < 0) confirm = false;
                else fprintf(stderr, "USB display: confirm exit\n");
            } else hide_panel(&drm, &exit_popup, HAL_DISPLAY_LAYER_TOP);
        }
    }
    if (running) close_session(rx);
    hal_input_destroy(&input);
    return rc;
}

int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    if (hal_display_init(&drm) < 0 ||
        hal_display_init_layer(&drm, VIDEO, 720, 1280, HAL_DISPLAY_LAYER_MODE_MB32_NV12) < 0)
        return 1;
    if (show_panel(&drm, &waiting, HAL_DISPLAY_LAYER_UI) < 0)
        fprintf(stderr, "USB display: unable to show waiting screen\n");
    int ep0 = open("/dev/ffs-display/ep0", O_RDWR);
    if (ep0 < 0 || setup(ep0) < 0) { perror("FunctionFS"); return 1; }
    ep_out = open("/dev/ffs-display/ep1", O_RDONLY);
    ep_in = open("/dev/ffs-display/ep2", O_WRONLY);
    int udc = open(argv[1], O_WRONLY);
    if (ep_out < 0 || ep_in < 0 || udc < 0 || write(udc, argv[2], strlen(argv[2])) != (ssize_t)strlen(argv[2])) {
        perror("bind"); return 1;
    }
    close(udc);
    int wheel = open(argv[3], O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (wheel < 0) { perror("HID wheel"); return 1; }
    pthread_t worker;
    if (pthread_create(&worker, NULL, flip_loop, NULL)) return 1;
    int rc = supervise(ep0, wheel);
    close(wheel);
    pthread_mutex_lock(&flip_lock);
    finish_flips = true;
    pthread_cond_signal(&flip_changed);
    pthread_mutex_unlock(&flip_lock);
    pthread_join(worker, NULL);
    hide_panel(&drm, &exit_popup, HAL_DISPLAY_LAYER_TOP);
    hide_panel(&drm, &waiting, HAL_DISPLAY_LAYER_UI);
    hal_display_destroy(&drm);
    return rc != 0;
}
