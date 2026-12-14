#include "mediaplayer.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <srgnvdec/stream.h>
#include <srgnvdec/playback.h>
#include <srgnvdec/vdec.h>

#include "hal_display.h"
#include "utils/log.h"
#include "utils/misc.h"
#include "utils/spsc_queue.h"
#include "player/media_compat.h"

#if EPASS_PLATFORM_F1C != SRGNVDEC_UAPI_PRESTABLE
#error "srgnvdec UAPI does not match EPASS_PLATFORM"
#endif

typedef struct {
    struct srgnvdec_stream *stream;
    struct srgnvdec_playback *playback;
    struct srgnvdec_stream_info info;
    struct vdec_transform transform;
    struct vdec_frame *inflight[VDEC_PP_MAX_FRAMES];
    uint32_t fb_ids[VDEC_PP_MAX_FRAMES];
    uint32_t gem_handles[VDEC_PP_MAX_FRAMES];
    int64_t pts[VDEC_PP_MAX_FRAMES];
    int64_t durations[VDEC_PP_MAX_FRAMES];

    spsc_bq_t smooth_q;
    bool smooth_q_ready;
    spsc_bq_t retired_q;
    bool retired_q_ready;
    pthread_t pacer_thread;
    bool pacer_started;
    atomic_int pacer_running;
    unsigned int smooth_bufs;
    unsigned int capture_bufs;
    unsigned int pp_output_bufs;

    unsigned int sample_idx;
    bool pending_flush;
    bool wrap_pending;
    uint64_t seek_base_ms;

    int current_angle;
    bool scanout_yflip;
    unsigned int rect_x, rect_y, rect_w, rect_h;
} mp_dev_priv_t;

static inline unsigned int mp_slow_threshold_us(const mediaplayer_t *mp)
{
    return mp->frame_duration_us + mp->frame_duration_us / 2;
}

static unsigned int mp_smooth_bufs(void)
{
    static int cached = -1;
    unsigned long total_kb = 0;
    char line[128];
    FILE *f;

    if (cached >= 0)
        return (unsigned int)cached;
    f = fopen(SYSINFO_MEMINFO_PATH, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            if (sscanf(line, "MemTotal: %lu kB", &total_kb) == 1)
                break;
        }
        fclose(f);
    }
    cached = total_kb >= MP_MEM_LARGE_THRESHOLD_KB ?
             MP_SMOOTH_BUFS_LARGE_MEM : MP_SMOOTH_BUFS_SMALL_MEM;
    if (cached > MP_SMOOTH_BUFS_MAX)
        cached = MP_SMOOTH_BUFS_MAX;
    log_info("MemTotal %lukB -> smooth bufs %d", total_kb, cached);
    return (unsigned int)cached;
}

static inline int mp_stop_requested(mediaplayer_t *mp)
{
    int stop;

    pthread_rwlock_rdlock(&mp->thread.rwlock);
    stop = mp->thread.requested_stop;
    pthread_rwlock_unlock(&mp->thread.rwlock);
    return stop;
}

static inline int mp_control_pending(mediaplayer_t *mp)
{
    mp_dev_priv_t *p = mp->priv;

    return mp_stop_requested(mp) || atomic_load(&mp->seek_pending) ||
           atomic_load(&mp->rot_request) != p->current_angle;
}

static inline void *mp_userdata(mediaplayer_t *mp, int slot)
{
    return (void *)(uintptr_t)(((uintptr_t)mp->session_gen << 8) |
                               (unsigned int)(slot + 1));
}

static void mp_release_item(mediaplayer_t *mp, hal_display_queue_item_t *item)
{
    mp_dev_priv_t *p = mp->priv;
    uintptr_t userdata = (uintptr_t)item->userdata;
    int slot = (int)(userdata & 0xff) - 1;

    if (slot >= 0 && (userdata >> 8) == mp->session_gen &&
        p->inflight[slot]) {
        srgnvdec_stream_frame_release(p->stream, p->inflight[slot]);
        p->inflight[slot] = NULL;
    }
    mp->items_in_flight--;
    free(item);
}

static void mp_reclaim_free_items(mediaplayer_t *mp)
{
    mp_dev_priv_t *p = mp->priv;
    hal_display_queue_item_t *item;

    while (p->retired_q_ready &&
           spsc_bq_try_pop(&p->retired_q, (void **)&item) == 0)
        mp_release_item(mp, item);
    while (hal_display_try_dequeue_free_item(mp->hal_display,
                                             HAL_DISPLAY_LAYER_VIDEO,
                                             &item) == 0)
        mp_release_item(mp, item);
}

static void mp_release_current_item(mediaplayer_t *mp)
{
    hal_display_layer_t *layer =
        &mp->hal_display->layer[HAL_DISPLAY_LAYER_VIDEO];

    if (!layer->curr_item)
        return;
    mp_release_item(mp, layer->curr_item);
    layer->curr_item = NULL;
}

static hal_display_queue_item_t *mp_make_frame_item(mediaplayer_t *mp,
                                                     struct vdec_frame *frame)
{
    mp_dev_priv_t *p = mp->priv;
    hal_display_queue_item_t *item;

    if (frame->slot < 0 || frame->slot >= VDEC_PP_MAX_FRAMES ||
        p->inflight[frame->slot])
        return NULL;
    item = calloc(1, sizeof(*item));
    if (!item)
        return NULL;
    item->type = HAL_DISPLAY_ITEM_FLIP_FB;
    item->fb_id = p->fb_ids[frame->slot];
    item->userdata = mp_userdata(mp, frame->slot);
    p->inflight[frame->slot] = frame;
    mp->items_in_flight++;
    return item;
}

static int mp_playback_cancel(void *arg)
{
    mediaplayer_t *mp = arg;

    return !atomic_load(&mp->running) || mp_control_pending(mp) ||
           atomic_load(&mp->pacer_hold) || atomic_load(&mp->paused);
}

static void mp_apply_geometry(mediaplayer_t *mp)
{
    mp_dev_priv_t *p = mp->priv;
    int content_w = (int)p->rect_w;
    int content_h = (int)p->rect_h;
    int dst_w = mp->screen_width;
    int dst_h = content_h * mp->screen_width / content_w;

    if (dst_h > mp->screen_height) {
        dst_h = mp->screen_height;
        dst_w = content_w * mp->screen_height / content_h;
    }
    hal_display_set_layer_geometry_rect(mp->hal_display,
        HAL_DISPLAY_LAYER_VIDEO,
        (mp->screen_width - dst_w) / 2,
        (mp->screen_height - dst_h) / 2,
        (int)p->rect_x, (int)p->rect_y, content_w, content_h, dst_w, dst_h);
    log_info("video geometry: rect=%u,%u %ux%u -> %dx%d angle=%d",
             p->rect_x, p->rect_y, p->rect_w, p->rect_h,
             dst_w, dst_h, p->current_angle);
}

static void mp_close_stream(mediaplayer_t *mp)
{
    mp_dev_priv_t *p = mp->priv;
    unsigned int i, count;

    if (!p->stream)
        return;
    count = srgnvdec_stream_output_count(p->stream);
    for (i = 0; i < count; i++) {
        if (p->fb_ids[i]) {
            hal_display_rm_fb(mp->hal_display, p->fb_ids[i],
                              p->gem_handles[i]);
            p->fb_ids[i] = 0;
            p->gem_handles[i] = 0;
        }
    }
    memset(p->inflight, 0, sizeof(p->inflight));
    srgnvdec_stream_close(p->stream);
    p->stream = NULL;
}

static void mp_set_incompatible(mediaplayer_t *mp, const char *zh, const char *en)
{
    snprintf(mp->incompatible_zh, sizeof(mp->incompatible_zh), "%s", zh ? zh : "");
    snprintf(mp->incompatible_en, sizeof(mp->incompatible_en), "%s", en ? en : "");
    if (mp->incompatible_zh[0])
        log_warn("media incompatible: %s", mp->incompatible_zh);
}

static void mp_explain_incompatible(mediaplayer_t *mp)
{
    char zh[sizeof(mp->incompatible_zh)];
    char en[sizeof(mp->incompatible_en)];

    media_incompatible_reason(mp->input_path, zh, sizeof(zh), en, sizeof(en));
    mp_set_incompatible(mp, zh, en);
}

static int mp_open_stream(mediaplayer_t *mp, int angle, bool first)
{
    mp_dev_priv_t *p = mp->priv;
    const struct srgnvdec_stream_info *info;
    struct srgnvdec_stream_config config = { 0 };
    struct vdec_out_geom geom;
    unsigned int cap_count, cap_floor, cap_max, out_size, i;

    if (srgnvdec_stream_open(&p->stream, mp->input_path, &info) < 0) {
        if (first)
            mp_explain_incompatible(mp);
        return -1;
    }
    p->info = *info;
    mp->frame_width = (int)info->coded_width;
    mp->frame_height = (int)info->coded_height;
    mp->display_width = (int)info->display_width;
    mp->display_height = (int)info->display_height;
    mp->frame_duration_us = info->frame_duration_us ?
                            info->frame_duration_us : 33333;

    if (first) {
        p->smooth_bufs = mp_smooth_bufs();
        if (p->smooth_bufs < 1)
            p->smooth_bufs = 1;
        cap_count = info->capture_buffers;
        cap_floor = info->capture_floor;
        cap_max = (unsigned int)mp->frame_width * mp->frame_height >=
                  VDEC_CAPTURE_LARGE_AREA ? VDEC_CAPTURE_BUF_MAX_LARGE :
                                            VDEC_CAPTURE_BUF_MAX_SMALL;
        if (cap_count > cap_max)
            cap_count = cap_max;
        if (cap_count < cap_floor)
            cap_count = cap_floor;
        if (cap_count + p->smooth_bufs > VDEC_PP_MAX_FRAMES)
            p->smooth_bufs = VDEC_PP_MAX_FRAMES - cap_count;
        p->capture_bufs = cap_count + p->smooth_bufs;
        p->pp_output_bufs = MP_PP_HOLD + p->smooth_bufs;
    }

    memset(&p->transform, 0, sizeof(p->transform));
    p->transform.rot = (unsigned int)angle;
    p->transform.vflip = p->scanout_yflip;
    vdec_transform_normalize(&p->transform);

    cap_count = p->capture_bufs;
    if (!vdec_transform_is_identity(&p->transform)) {
        unsigned int reclaim = p->pp_output_bufs;

        if (cap_count > reclaim + info->capture_floor)
            cap_count -= reclaim;
        else
            cap_count = info->capture_floor;
    }
    out_size = info->codec == SRGNVDEC_STREAM_CODEC_H265 ?
               VDEC_OUTPUT_BUF_SIZE_H265 : VDEC_OUTPUT_BUF_SIZE;
    config.capture_buffers = cap_count;
    config.output_buffers = VDEC_OUTPUT_BUF_COUNT;
    config.output_buffer_size = out_size;
    config.slow_threshold_us = mp_slow_threshold_us(mp);
    if (first && info->max_au_size > out_size) {
        mp_set_incompatible(mp, "单帧过大", "frame too large");
        goto error;
    }
    if (srgnvdec_stream_start(p->stream, &config) < 0)
        goto error;
    if (srgnvdec_stream_attach_pp(p->stream, &p->transform,
                                  p->pp_output_bufs) < 0)
        goto error;

    srgnvdec_stream_output_geom(p->stream, &geom);
    p->rect_x = geom.rect_x;
    p->rect_y = geom.rect_y;
    p->rect_w = geom.rect_w;
    p->rect_h = geom.rect_h;
    for (i = 0; i < srgnvdec_stream_output_count(p->stream); i++) {
        if (hal_display_import_dmabuf_fb(mp->hal_display,
                srgnvdec_stream_output_dmabuf(p->stream, i),
                (int)geom.width, (int)geom.height,
                (int)geom.bytesperline, (int)geom.uv_offset,
                &p->fb_ids[i], &p->gem_handles[i]) < 0)
            goto error;
    }
    mp->session_gen++;
    p->current_angle = angle;
    atomic_store(&mp->rot_angle, angle);
    mp_apply_geometry(mp);
    log_info("vdec: codec=%s coded=%ux%u display=%ux%u cap=%u pp=%d out=%u",
             info->codec == SRGNVDEC_STREAM_CODEC_H264 ? "h264" : "h265",
             info->coded_width, info->coded_height,
             info->display_width, info->display_height, cap_count,
             (int)srgnvdec_stream_pp_enabled(p->stream),
             srgnvdec_stream_output_count(p->stream));
    return 0;

error:
    mp_close_stream(mp);
    return -1;
}

static unsigned int mp_seek_sample(mp_dev_priv_t *p, uint32_t target_ms)
{
    unsigned int sample = srgnvdec_stream_sample_at_ms(p->stream, target_ms);

    if (sample >= p->info.sample_count)
        sample = p->info.sample_count - 1;
    return srgnvdec_stream_sync_sample_at_or_before(p->stream, sample);
}

static void mp_pacer_hold_begin(mediaplayer_t *mp)
{
    mp_dev_priv_t *p = mp->priv;

    atomic_store(&mp->pacer_hold, 1);
    srgnvdec_playback_pause(p->playback, true);
    while (!atomic_load(&mp->pacer_parked) &&
           atomic_load(&p->pacer_running))
        usleep(1000);
}

static void mp_pacer_hold_end(mediaplayer_t *mp)
{
    mp_dev_priv_t *p = mp->priv;

    srgnvdec_playback_pause(p->playback, atomic_load(&mp->paused));
    atomic_store(&mp->pacer_hold, 0);
}

static void mp_drain_smooth_q(mediaplayer_t *mp)
{
    mp_dev_priv_t *p = mp->priv;
    hal_display_queue_item_t *item;

    while (spsc_bq_try_pop(&p->smooth_q, (void **)&item) == 0)
        mp_release_item(mp, item);
}

static void mp_wait_offscreen(mediaplayer_t *mp)
{
    int wait;

    for (wait = 0; wait < 100 && mp->items_in_flight > 1; wait++) {
        if (mp_stop_requested(mp))
            break;
        usleep(5000);
        mp_reclaim_free_items(mp);
    }
}

static void mp_do_seek(mediaplayer_t *mp)
{
    mp_dev_priv_t *p = mp->priv;
    uint32_t target = atomic_load(&mp->seek_target_ms);

    mp_pacer_hold_begin(mp);
    mp_drain_smooth_q(mp);
    mp_wait_offscreen(mp);
    if (srgnvdec_stream_reset(p->stream) < 0)
        goto out;
    p->sample_idx = mp_seek_sample(p, target);
    p->pending_flush = false;
    p->wrap_pending = false;
    p->seek_base_ms = srgnvdec_stream_sample_ms(p->stream, p->sample_idx);
    srgnvdec_playback_reset(p->playback,
        srgnvdec_stream_sample_pts_us(p->stream, p->sample_idx));
    atomic_store(&mp->pos_ms, (uint32_t)p->seek_base_ms);
    if (atomic_load(&mp->paused))
        atomic_store(&mp->step_one, 1);
    log_info("seek -> %llums (sync sample %u)",
             (unsigned long long)p->seek_base_ms, p->sample_idx);
out:
    atomic_store(&mp->seek_pending, 0);
    mp_pacer_hold_end(mp);
}

static int mp_do_rotation(mediaplayer_t *mp, int angle)
{
    mp_dev_priv_t *p = mp->priv;
    uint32_t position = atomic_load(&mp->pos_ms);

    mp_pacer_hold_begin(mp);
    mp_drain_smooth_q(mp);
    mp_wait_offscreen(mp);
    hal_display_disable_layer_sync(mp->hal_display, HAL_DISPLAY_LAYER_VIDEO);
    mp_reclaim_free_items(mp);
    mp_release_current_item(mp);
    mp_close_stream(mp);

    if (mp_open_stream(mp, angle, false) < 0) {
        log_warn("rotation %d failed, falling back to 0", angle);
        if (mp_open_stream(mp, 0, false) < 0) {
            mp_pacer_hold_end(mp);
            return -1;
        }
        angle = 0;
        atomic_store(&mp->rot_request, 0);
    }
    srgnvdec_stream_reset(p->stream);
    p->sample_idx = mp_seek_sample(p, position);
    p->seek_base_ms = srgnvdec_stream_sample_ms(p->stream, p->sample_idx);
    srgnvdec_playback_reset(p->playback,
        srgnvdec_stream_sample_pts_us(p->stream, p->sample_idx));
    p->pending_flush = false;
    p->wrap_pending = false;
    if (atomic_load(&mp->paused))
        atomic_store(&mp->step_one, 1);
    mp_pacer_hold_end(mp);
    log_info("rotation -> %d", angle);
    return 0;
}

static void *mp_pacer_thread(void *arg)
{
    mediaplayer_t *mp = arg;
    mp_dev_priv_t *p = mp->priv;
    bool draining = false;

    atomic_store(&p->pacer_running, 1);
    while (1) {
        hal_display_queue_item_t *item = NULL;

        if (atomic_load(&mp->pacer_hold)) {
            atomic_store(&mp->pacer_parked, 1);
            usleep(2000);
            continue;
        }
        atomic_store(&mp->pacer_parked, 0);
        if (!draining && atomic_load(&mp->paused) &&
            !atomic_load(&mp->step_one)) {
            usleep(10000);
            continue;
        }
        for (;;) {
            int rc = spsc_bq_try_pop(&p->smooth_q, (void **)&item);

            if (rc == 0)
                break;
            if (rc != EAGAIN)
                goto out;
            if (atomic_load(&mp->pacer_hold))
                break;
            usleep(2000);
        }
        if (!item)
            continue;
        if (!draining)
            draining = mp_stop_requested(mp);
        {
            uintptr_t userdata = (uintptr_t)item->userdata;
            int slot = (int)(userdata & 0xff) - 1;

            if (slot >= 0 && (userdata >> 8) == mp->session_gen) {
                int rc = 0;

                if (!draining && !atomic_load(&mp->step_one))
                    rc = srgnvdec_playback_wait(p->playback,
                        p->pts[slot], p->durations[slot],
                        mp_playback_cancel, mp);
                if (draining || rc != 0) {
                    /* 解码线程独占帧回收，避免与它的 in-flight 账本竞争。 */
                    spsc_bq_push(&p->retired_q, item);
                    continue;
                }
                atomic_store(&mp->pos_ms,
                    p->pts[slot] < 0 ? 0 : (uint32_t)(p->pts[slot] / 1000));
            }
        }
        hal_display_enqueue_display_item(mp->hal_display,
                                         HAL_DISPLAY_LAYER_VIDEO, item);
        if (mp->stream && !atomic_exchange(&mp->stream->started, 1))
            fprintf(stderr, "stream first frame queued %u/%u\n", atomic_load(&mp->stream->available), mp->stream->length);
        atomic_store(&mp->step_one, 0);
    }
out:
    atomic_store(&p->pacer_running, 0);
    return NULL;
}

static int mp_wait_capture(void *arg)
{
    mediaplayer_t *mp = arg;

    usleep(5000);
    mp_reclaim_free_items(mp);
    return mp_control_pending(mp) ? -1 : 0;
}

static void *mp_decode_thread(void *arg)
{
    mediaplayer_t *mp = arg;
    mp_dev_priv_t *p = mp->priv;
    int out;

    while (!mp_stop_requested(mp)) {
        if (atomic_load(&mp->exhausted)) {
            mp_reclaim_free_items(mp);
            usleep(5000);
            continue;
        }
        if (atomic_load(&mp->seek_pending)) {
            mp_do_seek(mp);
            continue;
        }
        if (atomic_load(&mp->rot_request) != p->current_angle) {
            if (mp_do_rotation(mp, atomic_load(&mp->rot_request)) < 0)
                goto decode_error;
            continue;
        }
        mp_reclaim_free_items(mp);

        if (p->pending_flush) {
            out = srgnvdec_stream_next_output(p->stream, true);
            if (out < 0) {
                p->pending_flush = false;
                if (p->wrap_pending) {
                    p->wrap_pending = false;
                    if (mp->stream) {
                        atomic_store(&mp->exhausted, true);
                        continue;
                    }
                    p->seek_base_ms = 0;
                }
            }
        } else {
            out = srgnvdec_stream_next_output(p->stream, false);
        }

        while (out < 0 && !p->pending_flush) {
            int rc;

            if (mp_control_pending(mp))
                break;
            if (p->sample_idx >= p->info.sample_count) {
                p->sample_idx = 0;
                p->pending_flush = true;
                p->wrap_pending = true;
                out = srgnvdec_stream_next_output(p->stream, true);
                break;
            }
            if (p->sample_idx > 0 &&
                srgnvdec_stream_sample_is_sync(p->stream, p->sample_idx)) {
                out = srgnvdec_stream_next_output(p->stream, true);
                if (out >= 0)
                    break;
            }
            rc = srgnvdec_stream_decode_sample(p->stream, p->sample_idx,
                                                mp_wait_capture, mp);
            if (rc == SRGNVDEC_STREAM_SOURCE_LOST)
                goto decode_error;
            if (rc == SRGNVDEC_STREAM_AGAIN)
                break;
            if (rc < 0)
                goto decode_error;
            p->sample_idx++;
            if (rc == SRGNVDEC_STREAM_SKIP)
                continue;
            out = srgnvdec_stream_next_output(p->stream, false);
        }
        if (out < 0)
            continue;

        {
            struct vdec_frame *frame = NULL;
            hal_display_queue_item_t *item;
            int retry;

            for (retry = 0; retry < 100; retry++) {
                frame = srgnvdec_stream_frame_acquire(p->stream, out);
                if (frame || errno != EAGAIN || mp_control_pending(mp))
                    break;
                usleep(5000);
                mp_reclaim_free_items(mp);
            }
            if (!frame) {
                if (mp_control_pending(mp))
                    continue;
                goto decode_error;
            }
            item = mp_make_frame_item(mp, frame);
            if (!item) {
                srgnvdec_stream_frame_release(p->stream, frame);
                goto decode_error;
            }
            p->pts[frame->slot] = frame->pts_us;
            p->durations[frame->slot] = frame->duration_us;
            for (;;) {
                int rc = spsc_bq_try_push(&p->smooth_q, item);

                if (rc == 0)
                    break;
                if (rc != EAGAIN) {
                    mp_release_item(mp, item);
                    goto exit_loop;
                }
                if (mp_control_pending(mp)) {
                    mp_release_item(mp, item);
                    break;
                }
                usleep(5000);
            }
        }
    }

exit_loop:
    pthread_rwlock_wrlock(&mp->thread.rwlock);
    mp->thread.state |= MEDIAPLAYER_DECODER_EXIT;
    pthread_rwlock_unlock(&mp->thread.rwlock);
    return NULL;

decode_error:
    pthread_rwlock_wrlock(&mp->thread.rwlock);
    mp->thread.state |= MEDIAPLAYER_DECODER_ERROR | MEDIAPLAYER_DECODER_EXIT;
    pthread_rwlock_unlock(&mp->thread.rwlock);
    return NULL;
}

static void mp_close_session(mediaplayer_t *mp)
{
    mp_dev_priv_t *p = mp->priv;

    mp_reclaim_free_items(mp);
    srgnvdec_playback_close(p->playback);
    p->playback = NULL;
    mp_close_stream(mp);
    if (p->retired_q_ready) {
        spsc_bq_destroy(&p->retired_q);
        p->retired_q_ready = false;
    }
    if (p->smooth_q_ready) {
        spsc_bq_destroy(&p->smooth_q);
        p->smooth_q_ready = false;
    }
    mp->session_open = false;
}

int mediaplayer_init(mediaplayer_t *mp, hal_display_t *hal_display,
                     int screen_width, int screen_height)
{
    mp_dev_priv_t *p;

    memset(mp, 0, sizeof(*mp));
    p = calloc(1, sizeof(*p));
    if (!p)
        return -1;
    mp->priv = p;
    p->scanout_yflip = access(VP_SCANOUT_YFLIP_DT_PATH, F_OK) == 0;
    pthread_rwlock_init(&mp->thread.rwlock, NULL);
    mp->hal_display = hal_display;
    mp->screen_width = screen_width;
    mp->screen_height = screen_height;
    return 0;
}

int mediaplayer_destroy(mediaplayer_t *mp)
{
    if (!mp)
        return -1;
    mediaplayer_stop(mp);
    pthread_rwlock_destroy(&mp->thread.rwlock);
    free(mp->priv);
    mp->priv = NULL;
    return 0;
}

static int mp_prepare_and_spawn(mediaplayer_t *mp, unsigned volume)
{
    mp_dev_priv_t *p = mp->priv;
    const struct srgnvdec_stream_info *info;
    int angle;

    if (!srgnvdec_abi_ok())
        return -1;
    if (srgnvdec_stream_open(&p->stream, mp->input_path, &info) < 0) {
        mp_explain_incompatible(mp);
        return -1;
    }
    p->info = *info;
    angle = info->display_width > info->display_height ? VP_ROT_CW_ANGLE : 0;
    srgnvdec_stream_close(p->stream);
    p->stream = NULL;

    if (mp_open_stream(mp, angle, true) < 0)
        return -1;
    if (srgnvdec_playback_open(&p->playback, mp->input_path, NULL) < 0)
        goto error;
    srgnvdec_playback_set_volume(p->playback, volume);
    log_info("audio: %s", srgnvdec_playback_has_audio(p->playback) ?
             "AAC, card 0 device 0" : "video only");
    if (spsc_bq_init(&p->retired_q, VDEC_PP_MAX_FRAMES) != 0)
        goto error;
    p->retired_q_ready = true;
    if (spsc_bq_init(&p->smooth_q, p->smooth_bufs) != 0)
        goto error;
    p->smooth_q_ready = true;
    mp->session_open = true;
    p->sample_idx = 0;
    p->pending_flush = false;
    p->wrap_pending = false;
    p->seek_base_ms = 0;
    atomic_store(&mp->duration_ms, srgnvdec_stream_duration_ms(p->stream));
    atomic_store(&mp->pos_ms, 0);
    atomic_store(&mp->rot_request, angle);
    atomic_store(&mp->paused, 0);
    atomic_store(&mp->step_one, 0);
    atomic_store(&mp->seek_pending, 0);
    atomic_store(&mp->pacer_hold, 0);
    atomic_store(&mp->pacer_parked, 0);

    pthread_rwlock_wrlock(&mp->thread.rwlock);
    mp->thread.state = 0;
    mp->thread.requested_stop = 0;
    pthread_rwlock_unlock(&mp->thread.rwlock);
    atomic_store(&mp->running, 1);
    if (pthread_create(&p->pacer_thread, NULL, mp_pacer_thread, mp) != 0)
        goto error_running;
    p->pacer_started = true;
    if (pthread_create(&mp->decode_thread, NULL, mp_decode_thread, mp) != 0)
        goto error_running;
    return 0;

error_running:
    atomic_store(&mp->running, 0);
    if (p->smooth_q_ready)
        spsc_bq_close(&p->smooth_q);
    if (p->pacer_started) {
        pthread_join(p->pacer_thread, NULL);
        p->pacer_started = false;
    }
error:
    mp_close_session(mp);
    return -1;
}

int mediaplayer_play_video(mediaplayer_t *mp, const char *file, unsigned volume)
{
    if (!mp || !file || atomic_load(&mp->running))
        return -1;
    mp->incompatible_zh[0] = '\0';
    mp->incompatible_en[0] = '\0';
    snprintf(mp->input_path, sizeof(mp->input_path), "%s", file);
    return mp_prepare_and_spawn(mp, volume);
}

bool mediaplayer_incompatible(const mediaplayer_t *mp,
                              const char **zh, const char **en)
{
    if (!mp || !mp->incompatible_zh[0])
        return false;
    if (zh)
        *zh = mp->incompatible_zh;
    if (en)
        *en = mp->incompatible_en;
    return true;
}

int mediaplayer_stop(mediaplayer_t *mp)
{
    mp_dev_priv_t *p;
    int wait;

    if (!mp || !atomic_load(&mp->running))
        return 0;
    p = mp->priv;
    pthread_rwlock_wrlock(&mp->thread.rwlock);
    mp->thread.requested_stop = 1;
    pthread_rwlock_unlock(&mp->thread.rwlock);
    atomic_store(&mp->paused, 0);
    atomic_store(&mp->pacer_hold, 0);
    srgnvdec_playback_pause(p->playback, true);
    spsc_bq_close(&p->smooth_q);
    pthread_join(mp->decode_thread, NULL);
    if (p->pacer_started) {
        pthread_join(p->pacer_thread, NULL);
        p->pacer_started = false;
    }
    atomic_store(&mp->running, 0);
    for (wait = 0; wait < 40 && mp->items_in_flight > 1; wait++) {
        usleep(10000);
        mp_reclaim_free_items(mp);
    }
    hal_display_disable_layer_sync(mp->hal_display, HAL_DISPLAY_LAYER_VIDEO);
    mp_reclaim_free_items(mp);
    mp_release_current_item(mp);
    mp_close_session(mp);
    return 0;
}

mp_status_t mediaplayer_get_status(mediaplayer_t *mp)
{
    int state;

    if (!mp)
        return MP_STATUS_ERROR;
    if (!atomic_load(&mp->running))
        return MP_STATUS_STOPPED;
    pthread_rwlock_rdlock(&mp->thread.rwlock);
    state = mp->thread.state;
    pthread_rwlock_unlock(&mp->thread.rwlock);
    if (state & MEDIAPLAYER_DECODER_ERROR)
        return MP_STATUS_ERROR;
    return atomic_load(&mp->paused) ? MP_STATUS_PAUSED : MP_STATUS_PLAYING;
}

void mediaplayer_set_paused(mediaplayer_t *mp, bool paused)
{
    if (mp && atomic_load(&mp->running)) {
        mp_dev_priv_t *p = mp->priv;

        atomic_store(&mp->paused, paused ? 1 : 0);
        srgnvdec_playback_pause(p->playback, paused);
    }
}

bool mediaplayer_get_paused(mediaplayer_t *mp)
{
    return mp && atomic_load(&mp->paused);
}

int mediaplayer_seek_ms(mediaplayer_t *mp, uint32_t target_ms)
{
    uint32_t duration;

    if (!mp || !atomic_load(&mp->running))
        return -1;
    duration = atomic_load(&mp->duration_ms);
    if (duration && target_ms >= duration)
        target_ms = duration - 1;
    atomic_store(&mp->seek_target_ms, target_ms);
    atomic_store(&mp->seek_pending, 1);
    return 0;
}

int mediaplayer_set_rotation(mediaplayer_t *mp, int angle)
{
    if (!mp || !atomic_load(&mp->running))
        return -1;
    if (angle != 0 && angle != 90 && angle != 180 && angle != 270)
        return -1;
    atomic_store(&mp->rot_request, angle);
    return 0;
}

bool mediaplayer_has_audio(mediaplayer_t *mp)
{
    mp_dev_priv_t *p = mp->priv;
    return srgnvdec_playback_has_audio(p->playback);
}

void mediaplayer_set_volume(mediaplayer_t *mp, unsigned percent)
{
    mp_dev_priv_t *p = mp->priv;
    srgnvdec_playback_set_volume(p->playback, percent);
}

int mediaplayer_get_rotation(mediaplayer_t *mp)
{
    return mp ? atomic_load(&mp->rot_angle) : 0;
}

uint32_t mediaplayer_get_position_ms(mediaplayer_t *mp)
{
    return mp ? atomic_load(&mp->pos_ms) : 0;
}

uint32_t mediaplayer_get_duration_ms(mediaplayer_t *mp)
{
    return mp ? atomic_load(&mp->duration_ms) : 0;
}
