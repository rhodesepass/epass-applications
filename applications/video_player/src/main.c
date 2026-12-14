#include "port/platform.h"
#include "player/mediaplayer.h"
#include "ui/ui.h"

#include <lvgl.h>
#include "epass/app.h"
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <signal.h>
#include <srgnvdec/mp4_demux.h>

static epass_stream_t *stream;
static atomic_bool closing;

static int wait_sample(const struct mp4_demux *m, unsigned index)
{
    const struct mp4_sample *s = &m->samples[index];
    uint64_t end = s->offset + s->size;
    if(end > stream->length) return -1;
    bool audio = m->codec == MP4_CODEC_AAC;
    atomic_store(audio ? &stream->audio : &stream->video, s->offset);
    if(end <= atomic_load(&stream->available)) return 0;
    atomic_fetch_add(&stream->waiting, 1);
    unsigned target = end + 65536 < stream->length ? end + 65536 : stream->length;
    unsigned attempts = 0;
    while(atomic_load(&stream->available) < target && !atomic_load(&stream->failed) &&
          !atomic_load(&closing) && epass_running() && ++attempts <= 2500)
        usleep(10000);
    atomic_fetch_sub(&stream->waiting, 1);
    if(attempts > 2500 && end > atomic_load(&stream->available))
        atomic_store(&stream->failed, 1);
    return end > atomic_load(&stream->available) ? -1 : 0;
}

int main(int argc, char **argv)
{
    vp_platform_t platform;
    mediaplayer_t mp;
    vp_ui_t *ui = NULL;
    int result = 1;

    char source[64];
    if(argc == 4 && !strcmp(argv[1], "--stream-v1")) {
        int data = atoi(argv[2]), ctrl = atoi(argv[3]);
        struct stat st;
        if(data < 3 || ctrl < 3 || fstat(ctrl, &st) || st.st_size != sizeof(*stream)) return 2;
        stream = mmap(NULL, sizeof(*stream), PROT_READ|PROT_WRITE, MAP_SHARED, ctrl, 0);
        if(stream == MAP_FAILED || fstat(data, &st) || st.st_size != stream->length) return 2;
        if(prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() == 1) return 2;
        snprintf(source, sizeof(source), "/proc/self/fd/%d", data);
        mp4_set_sample_guard(wait_sample);
    } else if(argc != 2) {
        fprintf(stderr, "usage: %s /path/to/video\n", argv[0]);
        return 2;
    }
    if(!epass_init(argc, argv)) return 1;

    if(!vp_platform_init(&platform)) {
        fprintf(stderr, "failed to initialize DRM/LVGL/input\n");
        return 1;
    }
    if(mediaplayer_init(&mp, &platform.drm, platform.width, platform.height) < 0)
        goto cleanup_platform;
    int volume = vp_volume_load();
    mp.stream = stream;
    if(mediaplayer_play_video(&mp, stream ? source : epass_open_file(), volume) < 0) {
        const char *reason_zh = NULL, *reason_en = NULL;
        fprintf(stderr, "failed to start playback: %s\n", argv[1]);
        if(stream || !mediaplayer_incompatible(&mp, &reason_zh, &reason_en))
            goto cleanup_player;
        ui = vp_ui_create_incompatible(&platform, reason_zh, reason_en);
        if(!ui) goto cleanup_player;
    } else {
        ui = vp_ui_create(&platform, &mp, volume);
        if(!ui) goto cleanup_player;
    }

    uint32_t last = 0, changed = lv_tick_get();
    while(epass_running() && !vp_ui_should_exit(ui)) {
        vp_ui_tick(ui);
        if(stream) {
            uint32_t pos = mediaplayer_get_position_ms(&mp);
            if(pos != last || mediaplayer_get_paused(&mp)) changed = lv_tick_get();
            last = pos;
            if(atomic_load(&stream->failed) ||
               (atomic_load(&mp.exhausted) && lv_tick_elaps(changed) > 600)) break;
        }
        epass_lvgl_wait();
    }
    result = stream && (atomic_load(&stream->failed) || mediaplayer_get_status(&mp) == MP_STATUS_ERROR);
    if(stream) fprintf(stderr, "stream stopped at %u ms, result %d\n", last, result);
    vp_ui_destroy(ui);
cleanup_player:
    atomic_store(&closing, true);
    mediaplayer_stop(&mp);
    mediaplayer_destroy(&mp);
cleanup_platform:
    vp_platform_destroy(&platform);
    return result;
}
