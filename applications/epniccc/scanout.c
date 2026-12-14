#define _GNU_SOURCE

#include "scanout.h"


#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <linux/videodev2.h>
#include <xf86drm.h>

/* 和原先软件 blit 同一方向：顺时针 270° = 逆时针 90°。
 * 竖屏的左边变成横屏画面的上沿。 */
#define SCANOUT_ROTATE 270

#define CAP_COUNT 2

static hal_display_t *g_display;
static int g_screen_w, g_screen_h;
static int g_v4l = -1;
static bool g_streaming;
static uint32_t *g_src;
static unsigned g_src_bpl;
static unsigned g_src_size;
static unsigned g_src_map;
static unsigned g_cap_w, g_cap_h, g_cap_bpl;
static struct {
    void *map;
    unsigned length;
    int dmabuf;
    uint32_t fb;
    uint32_t gem;
} g_cap[CAP_COUNT];
static int g_cap_i;
static bool g_video_on;

static int find_rotator(char *path, size_t path_len)
{
    for(unsigned i = 0; i < 16; i++) {
        char candidate[32];
        struct v4l2_capability cap;
        int fd;

        snprintf(candidate, sizeof(candidate), "/dev/video%u", i);
        fd = open(candidate, O_RDWR | O_CLOEXEC);
        if(fd < 0) continue;
        memset(&cap, 0, sizeof(cap));
        /* musl 的 ioctl 请求参数是 int，V4L2 请求码的最高位也属于编码。 */
        if(ioctl(fd, (int)VIDIOC_QUERYCAP, &cap) == 0 &&
           strcmp((const char *)cap.card, "sun8i-rotate") == 0) {
            snprintf(path, path_len, "%s", candidate);
            close(fd);
            return 0;
        }
        close(fd);
    }
    return -1;
}

static int set_fmt(int fd, unsigned type, unsigned w, unsigned h, unsigned pixfmt,
                   struct v4l2_format *out)
{
    struct v4l2_format fmt;

    memset(&fmt, 0, sizeof(fmt));
    fmt.type = type;
    fmt.fmt.pix.width = w;
    fmt.fmt.pix.height = h;
    fmt.fmt.pix.pixelformat = pixfmt;
    fmt.fmt.pix.field = V4L2_FIELD_NONE;
    if(ioctl(fd, (int)VIDIOC_S_FMT, &fmt) < 0) {
        fprintf(stderr, "epniccc: S_FMT %u: %s\n", type, strerror(errno));
        return -1;
    }
    if(fmt.fmt.pix.pixelformat != pixfmt) {
        fprintf(stderr, "epniccc: rotator rejected ARGB32\n");
        return -1;
    }
    if(out) *out = fmt;
    return 0;
}

static int reqbufs(int fd, unsigned type, unsigned memory, unsigned count)
{
    struct v4l2_requestbuffers req;

    memset(&req, 0, sizeof(req));
    req.count = count;
    req.type = type;
    req.memory = memory;
    if(ioctl(fd, (int)VIDIOC_REQBUFS, &req) < 0 || (count && req.count < count)) {
        fprintf(stderr, "epniccc: REQBUFS %u: %s\n", type, strerror(errno));
        return -1;
    }
    return 0;
}

static int import_fb(int dmabuf, unsigned w, unsigned h, unsigned bpl, uint32_t *fb,
                     uint32_t *gem)
{
    uint32_t handle = 0;
    uint32_t handles[4] = {0};
    uint32_t pitches[4] = {0};
    uint32_t offsets[4] = {0};

    if(drmPrimeFDToHandle(g_display->fd, dmabuf, &handle) != 0) return -1;
    handles[0] = handle;
    pitches[0] = bpl;
    if(drmModeAddFB2(g_display->fd, w, h, DRM_FORMAT_XRGB8888, handles, pitches,
                     offsets, fb, 0) != 0) {
        struct drm_gem_close close_arg = {.handle = handle};
        drmIoctl(g_display->fd, DRM_IOCTL_GEM_CLOSE, &close_arg);
        return -1;
    }
    *gem = handle;
    return 0;
}

bool scanout_open(hal_display_t *display, int screen_w, int screen_h)
{
    char path[32];
    struct v4l2_format ofmt, cfmt;
    struct v4l2_control ctrl;

    if(!display || screen_w <= 0 || screen_h <= 0) return false;
    memset(g_cap, 0, sizeof(g_cap));
    for(int i = 0; i < CAP_COUNT; i++) g_cap[i].dmabuf = -1;
    g_display = display;
    g_screen_w = screen_w;
    g_screen_h = screen_h;
    g_v4l = -1;
    g_video_on = false;

    if(find_rotator(path, sizeof(path)) != 0) {
        fprintf(stderr, "epniccc: sun8i-rotate not found\n");
        goto fail;
    }
    g_v4l = open(path, O_RDWR | O_CLOEXEC);
    if(g_v4l < 0) return false;

    if(set_fmt(g_v4l, V4L2_BUF_TYPE_VIDEO_OUTPUT, SCANOUT_WIDTH, SCANOUT_HEIGHT,
               V4L2_PIX_FMT_ARGB32, &ofmt) != 0)
        goto fail;
    if(ofmt.fmt.pix.width != SCANOUT_WIDTH || ofmt.fmt.pix.height != SCANOUT_HEIGHT) {
        fprintf(stderr, "epniccc: rotator source %ux%u, want %dx%d\n",
                ofmt.fmt.pix.width, ofmt.fmt.pix.height, SCANOUT_WIDTH, SCANOUT_HEIGHT);
        goto fail;
    }
    if(set_fmt(g_v4l, V4L2_BUF_TYPE_VIDEO_CAPTURE, SCANOUT_HEIGHT, SCANOUT_WIDTH,
               V4L2_PIX_FMT_ARGB32, NULL) != 0)
        goto fail;

    /* 角度必须在 CAPTURE REQBUFS 之前设，之后 G_FMT 才是旋转后的尺寸。 */
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.id = V4L2_CID_HFLIP;
    ioctl(g_v4l, (int)VIDIOC_S_CTRL, &ctrl);
    ctrl.id = V4L2_CID_VFLIP;
    ioctl(g_v4l, (int)VIDIOC_S_CTRL, &ctrl);
    ctrl.id = V4L2_CID_ROTATE;
    ctrl.value = SCANOUT_ROTATE;
    if(ioctl(g_v4l, (int)VIDIOC_S_CTRL, &ctrl) < 0) {
        fprintf(stderr, "epniccc: rotate %d: %s\n", SCANOUT_ROTATE, strerror(errno));
        goto fail;
    }

    memset(&cfmt, 0, sizeof(cfmt));
    cfmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if(ioctl(g_v4l, (int)VIDIOC_G_FMT, &cfmt) < 0) goto fail;
    g_cap_w = cfmt.fmt.pix.width;
    g_cap_h = cfmt.fmt.pix.height;
    g_cap_bpl = cfmt.fmt.pix.bytesperline;
    g_src_bpl = ofmt.fmt.pix.bytesperline;
    g_src_size = ofmt.fmt.pix.sizeimage;

    if(reqbufs(g_v4l, V4L2_BUF_TYPE_VIDEO_OUTPUT, V4L2_MEMORY_MMAP, 1) != 0)
        goto fail;
    if(reqbufs(g_v4l, V4L2_BUF_TYPE_VIDEO_CAPTURE, V4L2_MEMORY_MMAP, CAP_COUNT) != 0)
        goto fail;

    {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = 0;
        if(ioctl(g_v4l, (int)VIDIOC_QUERYBUF, &buf) < 0) goto fail;
        g_src_map = buf.length;
        g_src = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, g_v4l,
                     buf.m.offset);
        if(g_src == MAP_FAILED) {
            g_src = NULL;
            goto fail;
        }
        memset(g_src, 0, buf.length);
    }

    for(int i = 0; i < CAP_COUNT; i++) {
        struct v4l2_buffer buf;
        struct v4l2_exportbuffer exp;

        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = (unsigned)i;
        if(ioctl(g_v4l, (int)VIDIOC_QUERYBUF, &buf) < 0) goto fail;
        g_cap[i].map = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED,
                            g_v4l, buf.m.offset);
        if(g_cap[i].map == MAP_FAILED) {
            g_cap[i].map = NULL;
            goto fail;
        }
        g_cap[i].length = buf.length;
        memset(&exp, 0, sizeof(exp));
        exp.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        exp.index = (unsigned)i;
        exp.flags = O_CLOEXEC;
        if(ioctl(g_v4l, (int)VIDIOC_EXPBUF, &exp) < 0) goto fail;
        g_cap[i].dmabuf = exp.fd;
        if(import_fb(exp.fd, g_cap_w, g_cap_h, g_cap_bpl, &g_cap[i].fb,
                     &g_cap[i].gem) != 0) {
            fprintf(stderr, "epniccc: import rotated fb failed\n");
            goto fail;
        }
    }

    {
        enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        if(ioctl(g_v4l, (int)VIDIOC_STREAMON, &type) < 0) goto fail;
        type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if(ioctl(g_v4l, (int)VIDIOC_STREAMON, &type) < 0) goto fail;
        g_streaming = true;
    }
    return true;

fail:
    scanout_close();
    return false;
}

void scanout_close(void)
{
    if(g_display && g_video_on)
        hal_display_disable_layer_sync(g_display, HAL_DISPLAY_LAYER_VIDEO);
    g_video_on = false;
    if(g_v4l >= 0 && g_streaming) {
        enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        ioctl(g_v4l, (int)VIDIOC_STREAMOFF, &type);
        type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(g_v4l, (int)VIDIOC_STREAMOFF, &type);
        g_streaming = false;
    }
    if(g_display) {
        for(int i = 0; i < CAP_COUNT; i++) {
            if(g_cap[i].fb) drmModeRmFB(g_display->fd, g_cap[i].fb);
            if(g_cap[i].gem) {
                struct drm_gem_close close_arg = {.handle = g_cap[i].gem};
                drmIoctl(g_display->fd, DRM_IOCTL_GEM_CLOSE, &close_arg);
            }
        }
    }
    for(int i = 0; i < CAP_COUNT; i++) {
        if(g_cap[i].map) munmap(g_cap[i].map, g_cap[i].length);
        if(g_cap[i].dmabuf >= 0) close(g_cap[i].dmabuf);
    }
    if(g_src && g_src_map) munmap(g_src, g_src_map);
    g_src = NULL;
    if(g_v4l >= 0) {
        reqbufs(g_v4l, V4L2_BUF_TYPE_VIDEO_OUTPUT, V4L2_MEMORY_MMAP, 0);
        reqbufs(g_v4l, V4L2_BUF_TYPE_VIDEO_CAPTURE, V4L2_MEMORY_MMAP, 0);
        close(g_v4l);
    }
    g_v4l = -1;
    g_display = NULL;
}

uint32_t *scanout_source(int *pitch)
{
    if(pitch) *pitch = (int)g_src_bpl;
    return g_src;
}

static int queue_rotate(int cap_index)
{
    struct v4l2_buffer buf;

    memset(&buf, 0, sizeof(buf));
    buf.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.index = 0;
    buf.bytesused = g_src_size;
    if(ioctl(g_v4l, (int)VIDIOC_QBUF, &buf) < 0) return -1;

    memset(&buf, 0, sizeof(buf));
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.index = (unsigned)cap_index;
    if(ioctl(g_v4l, (int)VIDIOC_QBUF, &buf) < 0) return -1;

    memset(&buf, 0, sizeof(buf));
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    if(ioctl(g_v4l, (int)VIDIOC_DQBUF, &buf) < 0) return -1;
    if(buf.flags & V4L2_BUF_FLAG_ERROR) return -1;

    memset(&buf, 0, sizeof(buf));
    buf.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    buf.memory = V4L2_MEMORY_MMAP;
    if(ioctl(g_v4l, (int)VIDIOC_DQBUF, &buf) < 0) return -1;
    return (buf.flags & V4L2_BUF_FLAG_ERROR) ? -1 : 0;
}

bool scanout_present(const scanout_rect_t *video, uint32_t ui_fb)
{
    drmModeAtomicReq *req;
    hal_display_plane_prop_ids_t *vp;
    hal_display_plane_prop_ids_t *up;
    uint32_t video_plane, ui_plane;
    int cap_index = g_cap_i;
    int ret;

    if(!g_display || !g_src) return false;
    if(queue_rotate(cap_index) != 0) {
        fprintf(stderr, "epniccc: rotate: %s\n", strerror(errno));
        return false;
    }

    video_plane = g_display->plane_ids[HAL_DISPLAY_LAYER_VIDEO];
    ui_plane = g_display->plane_ids[HAL_DISPLAY_LAYER_UI];
    vp = &g_display->plane_props[HAL_DISPLAY_LAYER_VIDEO];
    up = &g_display->plane_props[HAL_DISPLAY_LAYER_UI];
    req = drmModeAtomicAlloc();
    if(!req) return false;

    {
        /* D1 的 VI 层吃 XRGB8888 并带 scaler。UI 通道拆成多 overlay 之后不能缩放。 */
        drmModeAtomicAddProperty(req, video_plane, vp->crtc_id, g_display->crtc_id);
        drmModeAtomicAddProperty(req, video_plane, vp->fb_id, g_cap[cap_index].fb);
        drmModeAtomicAddProperty(req, video_plane, vp->src_x, 0);
        drmModeAtomicAddProperty(req, video_plane, vp->src_y, (uint64_t)(SCANOUT_WIDTH - CANVAS_WIDTH) << 16);
        drmModeAtomicAddProperty(req, video_plane, vp->src_w, (uint64_t)SCANOUT_HEIGHT << 16);
        drmModeAtomicAddProperty(req, video_plane, vp->src_h, (uint64_t)CANVAS_WIDTH << 16);
        drmModeAtomicAddProperty(req, video_plane, vp->crtc_x, (uint64_t)(int64_t)video->x);
        drmModeAtomicAddProperty(req, video_plane, vp->crtc_y, (uint64_t)(int64_t)video->y);
        drmModeAtomicAddProperty(req, video_plane, vp->crtc_w, (uint64_t)video->w);
        drmModeAtomicAddProperty(req, video_plane, vp->crtc_h, (uint64_t)video->h);
        if(vp->zpos)
            drmModeAtomicAddProperty(req, video_plane, vp->zpos, HAL_DISPLAY_LAYER_VIDEO);
        g_video_on = true;
        g_cap_i = (g_cap_i + 1) % CAP_COUNT;
    }

    drmModeAtomicAddProperty(req, ui_plane, up->crtc_id, g_display->crtc_id);
    drmModeAtomicAddProperty(req, ui_plane, up->fb_id, ui_fb);
    drmModeAtomicAddProperty(req, ui_plane, up->src_x, 0);
    drmModeAtomicAddProperty(req, ui_plane, up->src_y, 0);
    drmModeAtomicAddProperty(req, ui_plane, up->src_w, (uint64_t)g_screen_w << 16);
    drmModeAtomicAddProperty(req, ui_plane, up->src_h, (uint64_t)g_screen_h << 16);
    drmModeAtomicAddProperty(req, ui_plane, up->crtc_x, 0);
    drmModeAtomicAddProperty(req, ui_plane, up->crtc_y, 0);
    drmModeAtomicAddProperty(req, ui_plane, up->crtc_w, (uint64_t)g_screen_w);
    drmModeAtomicAddProperty(req, ui_plane, up->crtc_h, (uint64_t)g_screen_h);
    if(up->zpos)
        drmModeAtomicAddProperty(req, ui_plane, up->zpos, HAL_DISPLAY_LAYER_UI);

    pthread_mutex_lock(&g_display->commit_mutex);
    ret = drmModeAtomicCommit(g_display->fd, req, 0, NULL);
    pthread_mutex_unlock(&g_display->commit_mutex);
    drmModeAtomicFree(req);
    if(ret < 0) {
        fprintf(stderr, "epniccc: present: %s\n", strerror(errno));
        return false;
    }
    return true;
}
