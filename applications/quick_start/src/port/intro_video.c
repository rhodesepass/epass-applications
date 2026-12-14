#include "intro_video.h"

#include <srgnvdec/stream.h>
#include <srgnvdec/vdec.h>
#include <stdio.h>
#include <stdlib.h>

struct intro_video {
    tutorial_platform_t *platform;
    struct srgnvdec_stream *stream;
    const struct srgnvdec_stream_info *info;
    struct vdec_frame *visible;
    uint32_t fb[VDEC_PP_MAX_FRAMES], gem[VDEC_PP_MAX_FRAMES];
    unsigned int next_sample;
    bool vi_disabled;
};

static void release_video(intro_video_t *v)
{
    if(v->visible) srgnvdec_stream_frame_release(v->stream, v->visible);
    for(unsigned int i = 0; i < VDEC_PP_MAX_FRAMES; ++i)
        if(v->fb[i]) hal_display_rm_fb(&v->platform->drm, v->fb[i], v->gem[i]);
    srgnvdec_stream_close(v->stream);
    free(v);
}

static bool import_pool(intro_video_t *v)
{
    unsigned int count = srgnvdec_stream_output_count(v->stream);
    struct vdec_out_geom g;
    srgnvdec_stream_output_geom(v->stream, &g);
    if(!count || count > VDEC_PP_MAX_FRAMES || g.rect_x || g.rect_y) return false;
    for(unsigned int i = 0; i < count; ++i) {
        int fd = srgnvdec_stream_output_dmabuf(v->stream, i);
        if(hal_display_import_dmabuf_fb(&v->platform->drm, fd, g.width, g.height,
            g.bytesperline, g.uv_offset, &v->fb[i], &v->gem[i]) < 0) return false;
    }
    return true;
}

static struct vdec_frame *decode_frame(intro_video_t *v)
{
    int rc = srgnvdec_stream_decode_sample(v->stream, v->next_sample++, NULL, NULL);
    if(rc != SRGNVDEC_STREAM_OK) return NULL;
    int slot = srgnvdec_stream_next_output(v->stream, false);
    return srgnvdec_stream_frame_acquire(v->stream, slot);
}

static bool present(intro_video_t *v, struct vdec_frame *frame)
{
    tutorial_platform_t *p = v->platform;
    hal_buffer_t bo = {.fb_id = v->fb[frame->slot]};
    if(hal_display_mount_layer_rect(&p->drm, p->page_layer, 0, 0, &bo,
        frame->rect_w, frame->rect_h, p->width, p->height) < 0) {
        srgnvdec_stream_frame_release(v->stream, frame);
        return false;
    }
    // 阻塞提交返回后，上一张扫描缓冲才可交回解码器。
    if(v->visible) srgnvdec_stream_frame_release(v->stream, v->visible);
    v->visible = frame;
    v->vi_disabled = false;
    p->video_owns_page = true;
    p->page_presented = true;
    return true;
}

static bool disable_vi(intro_video_t *v)
{
    // DE2 的 NV12 色度缩放器和 RGB565 扫描格式须在 VI 已停止取数时切换。
    if(!v->vi_disabled)
        v->vi_disabled = hal_display_disable_layer_sync(&v->platform->drm,
                                                        v->platform->page_layer) == 0;
    return v->vi_disabled;
}

static bool mount_tutorial(tutorial_platform_t *p)
{
    return hal_display_mount_layer_alpha(&p->drm, p->page_layer, p->page_x, p->page_y,
                                         &p->buffers[p->front], 255) == 0;
}

intro_video_t *intro_video_start(tutorial_platform_t *p, const char *path)
{
    if(p->page_layer != HAL_DISPLAY_LAYER_VIDEO || !p->chrome_display ||
       p->video_owns_page || !srgnvdec_abi_ok()) return NULL;
    intro_video_t *v = calloc(1, sizeof(*v));
    if(!v) return NULL;
    v->platform = p;
    if(srgnvdec_stream_open(&v->stream, path, &v->info) < 0) goto fail;
    if(v->info->codec != SRGNVDEC_STREAM_CODEC_H264 || v->info->reorder_depth ||
       !v->info->sample_count || !v->info->max_au_size) goto fail;
    struct srgnvdec_stream_config cfg = {
        .capture_buffers = LV_MAX(v->info->capture_floor, v->info->capture_buffers),
        .output_buffers = 2,
        .output_buffer_size = LV_MAX(65536U, v->info->max_au_size),
    };
    if(cfg.capture_buffers > VDEC_PP_MAX_FRAMES ||
       srgnvdec_stream_start(v->stream, &cfg) < 0) goto fail;
    const struct vdec_transform identity = {0};
    if(srgnvdec_stream_attach_pp(v->stream, &identity, 0) < 0 || !import_pool(v)) goto fail;
    struct vdec_frame *first = decode_frame(v);
    if(!first) goto fail;
    if(!disable_vi(v)) {
        srgnvdec_stream_frame_release(v->stream, first);
        goto fail;
    }
    if(!present(v, first)) {
        if(!mount_tutorial(p)) p->display_failed = true;
        goto fail;
    }
    return v;

fail:
    fprintf(stderr, "quick_start: cannot start opening video %s\n", path);
    release_video(v);
    return NULL;
}

int intro_video_step(intro_video_t *v, uint32_t elapsed_ms)
{
    if((int64_t)elapsed_ms * 1000 >= v->info->duration_us) return 1;
    // 下一次 vblank 前交帧；落后时仍解参考帧，但每轮只提交最新一张。
    int64_t deadline_us = (int64_t)elapsed_ms * 1000 + v->info->frame_duration_us * 3 / 4;
    struct vdec_frame *latest = NULL;
    for(int count = 0; count < 3 && v->next_sample < v->info->sample_count; ++count) {
        if(srgnvdec_stream_sample_pts_us(v->stream, v->next_sample) > deadline_us) break;
        if(latest) srgnvdec_stream_frame_release(v->stream, latest);
        latest = decode_frame(v);
        if(!latest) return -1;
    }
    return latest && !present(v, latest) ? -1 : 0;
}

bool intro_video_restore_page(intro_video_t *v)
{
    tutorial_platform_t *p = v->platform;
    if(!disable_vi(v) || !mount_tutorial(p)) return false;
    p->video_owns_page = false;
    release_video(v);
    return true;
}

void intro_video_destroy(intro_video_t *v)
{
    if(!v || intro_video_restore_page(v)) return;
    // 程序正退出且教学帧提交失败时，先停止扫描再归还 CAPTURE。
    disable_vi(v);
    v->platform->video_owns_page = false;
    release_video(v);
}
