#include "audio_out.h"

#include "modplay.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define AUDIO_RATE 44100
#define AUDIO_PERIOD 1024

static mod_player_t *g_player;
static pthread_t g_thread;
static bool g_thread_alive;
static atomic_int g_run;
static atomic_int g_playing;
static atomic_int g_order;
static atomic_int g_pattern;
static atomic_int g_row;
static atomic_int g_song_len;
static char g_title[24];

#ifdef EPNICCC_HAVE_TINYALSA
#include <errno.h>
#include <tinyalsa/asoundlib.h>

static void *audio_thread(void *unused)
{
    struct pcm_config config = {
        .channels = 2,
        .rate = AUDIO_RATE,
        .period_size = AUDIO_PERIOD,
        .period_count = 4,
        .format = PCM_FORMAT_S16_LE,
        .start_threshold = AUDIO_PERIOD,
        .stop_threshold = AUDIO_PERIOD * 4,
    };
    struct pcm *pcm;
    int16_t buffer[AUDIO_PERIOD * 2];

    (void)unused;
    pcm = pcm_open(0, 0, PCM_OUT | PCM_NORESTART, &config);
    if(!pcm || !pcm_is_ready(pcm)) {
        fprintf(stderr, "epniccc: pcm open: %s\n",
                pcm ? pcm_get_error(pcm) : "null");
        if(pcm) pcm_close(pcm);
        atomic_store(&g_playing, 0);
        return NULL;
    }
    atomic_store(&g_playing, 1);
    while(atomic_load(&g_run)) {
        mod_render(g_player, buffer, AUDIO_PERIOD, AUDIO_RATE);
        atomic_store(&g_order, mod_order(g_player));
        atomic_store(&g_pattern, mod_pattern(g_player));
        atomic_store(&g_row, mod_row(g_player));
        if(pcm_writei(pcm, buffer, AUDIO_PERIOD) < 0) {
            if(errno == EPIPE || errno == ESTRPIPE) {
                if(pcm_prepare(pcm) != 0) break;
                continue;
            }
            fprintf(stderr, "epniccc: pcm write: %s\n", pcm_get_error(pcm));
            break;
        }
    }
    atomic_store(&g_playing, 0);
    pcm_close(pcm);
    return NULL;
}
#endif

bool audio_out_start(const char *mod_path)
{
    if(g_player) return false;
    g_player = mod_load(mod_path);
    if(!g_player) {
        fprintf(stderr, "epniccc: cannot load %s\n", mod_path ? mod_path : "(null)");
        return false;
    }
    snprintf(g_title, sizeof(g_title), "%s", mod_title(g_player));
    atomic_store(&g_song_len, mod_song_length(g_player));
    atomic_store(&g_order, 0);
    atomic_store(&g_pattern, mod_pattern(g_player));
    atomic_store(&g_row, 0);
    atomic_store(&g_playing, 0);
    atomic_store(&g_run, 1);
#ifndef EPNICCC_HAVE_TINYALSA
    fprintf(stderr, "epniccc: tinyalsa not linked, music stays silent\n");
    atomic_store(&g_run, 0);
    return true;
#else
    if(pthread_create(&g_thread, NULL, audio_thread, NULL) != 0) {
        atomic_store(&g_run, 0);
        mod_free(g_player);
        g_player = NULL;
        return false;
    }
    g_thread_alive = true;
    return true;
#endif
}

void audio_out_stop(void)
{
    if(!g_player) return;
    atomic_store(&g_run, 0);
    if(g_thread_alive) {
        pthread_join(g_thread, NULL);
        g_thread_alive = false;
    }
    mod_free(g_player);
    g_player = NULL;
    atomic_store(&g_playing, 0);
}

void audio_out_status(audio_status_t *status)
{
    if(!status) return;
    memset(status, 0, sizeof(*status));
    status->playing = atomic_load(&g_playing) != 0;
    status->order = atomic_load(&g_order);
    status->pattern = atomic_load(&g_pattern);
    status->row = atomic_load(&g_row);
    status->song_length = atomic_load(&g_song_len);
    snprintf(status->title, sizeof(status->title), "%s", g_title);
}
