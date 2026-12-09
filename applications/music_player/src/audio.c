#define _POSIX_C_SOURCE 200809L
#include "audio.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "../vendor/dr_libs/dr_mp3.h"
#define DR_WAV_IMPLEMENTATION
#include "../vendor/dr_libs/dr_wav.h"
#define DR_FLAC_IMPLEMENTATION
#include "../vendor/dr_libs/dr_flac.h"

#ifdef MUSIC_TINYALSA
#include <tinyalsa/asoundlib.h>
typedef struct pcm audio_sink_t;
#else
#include <alloca.h>
#include <alsa/asoundlib.h>
typedef snd_pcm_t audio_sink_t;
#endif

enum codec { CODEC_NONE, CODEC_MP3, CODEC_WAV, CODEC_FLAC };

struct music_audio {
    char *path;
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t changed;
    atomic_bool quit;
    atomic_int volume;
    unsigned generation;
    music_audio_info_t info;

    enum codec codec;
    unsigned rate, channels;
    uint64_t length;
    union {
        drmp3 mp3;
        drwav wav;
        drflac *flac;
    } decoder;
    FILE *mp3_file;
    drmp3_seek_point seek_points[128];
    bool indexed;
};

static size_t mp3_read(void *ctx, void *buffer, size_t size)
{
    music_audio_t *a = ctx;
    if (atomic_load(&a->quit)) return 0;
    return fread(buffer, 1, size, a->mp3_file);
}

static drmp3_bool32 mp3_file_seek(void *ctx, int offset, drmp3_seek_origin origin)
{
    music_audio_t *a = ctx;
    static const int origins[] = {SEEK_SET, SEEK_CUR, SEEK_END};
    return !atomic_load(&a->quit) && fseeko(a->mp3_file, offset, origins[origin]) == 0;
}

static drmp3_bool32 mp3_tell(void *ctx, drmp3_int64 *cursor)
{
    music_audio_t *a = ctx;
    *cursor = ftello(a->mp3_file);
    return *cursor >= 0;
}

static bool decoder_open(music_audio_t *a)
{
    const char *ext = strrchr(a->path, '.');
    if (!ext) return false;
    if (strcasecmp(ext, ".mp3") == 0) {
        drmp3 *mp3 = &a->decoder.mp3;
        a->mp3_file = fopen(a->path, "rb");
        if (!a->mp3_file ||
            !drmp3_init(mp3, mp3_read, mp3_file_seek, mp3_tell, NULL, a, NULL)) return false;
        a->codec = CODEC_MP3;
        a->rate = mp3->sampleRate;
        a->channels = mp3->channels;
        a->length = drmp3_get_pcm_frame_count(mp3);
    } else if (strcasecmp(ext, ".wav") == 0) {
        drwav *wav = &a->decoder.wav;
        if (!drwav_init_file(wav, a->path, NULL)) return false;
        a->codec = CODEC_WAV;
        a->rate = wav->sampleRate;
        a->channels = wav->channels;
        a->length = wav->totalPCMFrameCount;
    } else if (strcasecmp(ext, ".flac") == 0) {
        drflac *flac = drflac_open_file(a->path, NULL);
        if (!flac) return false;
        a->codec = CODEC_FLAC;
        a->decoder.flac = flac;
        a->rate = flac->sampleRate;
        a->channels = flac->channels;
        a->length = flac->totalPCMFrameCount;
    }
    return a->rate && a->rate <= 384000 && a->channels >= 1 && a->channels <= 2 &&
           a->length < INT64_MAX / 1000;
}

static unsigned decoder_read(music_audio_t *a, int16_t *samples, unsigned frames)
{
    switch (a->codec) {
    case CODEC_MP3: return drmp3_read_pcm_frames_s16(&a->decoder.mp3, frames, samples);
    case CODEC_WAV: return drwav_read_pcm_frames_s16(&a->decoder.wav, frames, samples);
    case CODEC_FLAC: return drflac_read_pcm_frames_s16(a->decoder.flac, frames, samples);
    default: return 0;
    }
}

static bool decoder_seek(music_audio_t *a, uint64_t frame)
{
    switch (a->codec) {
    case CODEC_MP3:
        if (frame > 4ULL * a->rate && !a->indexed) {
            // Avoid scanning the whole MP3 just to resume near the beginning.
            drmp3_uint32 count = sizeof(a->seek_points) / sizeof(a->seek_points[0]);
            if (drmp3_calculate_seek_points(&a->decoder.mp3, &count, a->seek_points))
                drmp3_bind_seek_table(&a->decoder.mp3, count, a->seek_points);
            a->indexed = true;
        }
        return drmp3_seek_to_pcm_frame(&a->decoder.mp3, frame);
    case CODEC_WAV: return drwav_seek_to_pcm_frame(&a->decoder.wav, frame);
    case CODEC_FLAC: return drflac_seek_to_pcm_frame(a->decoder.flac, frame);
    default: return false;
    }
}

static void decoder_close(music_audio_t *a)
{
    if (a->codec == CODEC_MP3) drmp3_uninit(&a->decoder.mp3);
    if (a->codec == CODEC_WAV) drwav_uninit(&a->decoder.wav);
    if (a->codec == CODEC_FLAC) drflac_close(a->decoder.flac);
    if (a->mp3_file) fclose(a->mp3_file);
}

#ifdef MUSIC_TINYALSA
static audio_sink_t *sink_open(unsigned rate, unsigned channels)
{
    struct pcm_config config = {
        .channels = channels, .rate = rate, .format = PCM_FORMAT_S16_LE,
        .period_size = 512, .period_count = 4, .start_threshold = 1, .avail_min = 1
    };
    audio_sink_t *sink = pcm_open(0, 0, PCM_OUT | PCM_NONBLOCK, &config);
    if (sink && !pcm_is_ready(sink)) {
        fprintf(stderr, "music_player: %s\n", pcm_get_error(sink));
        pcm_close(sink);
        return NULL;
    }
    return sink;
}

static int sink_write(audio_sink_t *sink, int16_t *data, unsigned frames)
{
    int n = pcm_writei(sink, data, frames);
    return n >= 0 ? n : -errno;
}

static long sink_delay(audio_sink_t *sink)
{
    errno = 0;
    long delay = pcm_get_delay(sink);
    return delay >= 0 ? delay : (!errno || errno == EPIPE ? 0 : -1);
}

static void sink_close(audio_sink_t *sink)
{
    pcm_stop(sink);
    pcm_close(sink);
}
#else
static audio_sink_t *sink_open(unsigned rate, unsigned channels)
{
    audio_sink_t *sink;
    if (snd_pcm_open(&sink, "default", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK) < 0)
        return NULL;
    if (snd_pcm_set_params(sink, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                           channels, rate, 1, 40000) < 0) {
        snd_pcm_close(sink);
        return NULL;
    }
    snd_pcm_sw_params_t *params;
    snd_pcm_sw_params_alloca(&params);
    if (snd_pcm_sw_params_current(sink, params) < 0 ||
        snd_pcm_sw_params_set_start_threshold(sink, params, 1) < 0 ||
        snd_pcm_sw_params(sink, params) < 0) {
        snd_pcm_close(sink);
        return NULL;
    }
    return sink;
}

static int sink_write(audio_sink_t *sink, int16_t *data, unsigned frames)
{
    int n = snd_pcm_writei(sink, data, frames);
    if (n == -EPIPE && snd_pcm_prepare(sink) == 0) return 0;
    return n;
}

static long sink_delay(audio_sink_t *sink)
{
    snd_pcm_sframes_t delay;
    int rc = snd_pcm_delay(sink, &delay);
    if (rc == -EPIPE) return 0;
    return rc < 0 ? -1 : (delay > 0 ? delay : 0);
}

static void sink_close(audio_sink_t *sink)
{
    snd_pcm_drop(sink);
    snd_pcm_close(sink);
}
#endif

static int64_t frame_ms(const music_audio_t *a, uint64_t frame)
{
    return (int64_t)(frame * 1000 / a->rate);
}

static int64_t monotonic_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static music_audio_state_t play_from(music_audio_t *a, unsigned generation, int64_t ms)
{
    if (a->length && ms > 0 && ms >= frame_ms(a, a->length)) return MUSIC_ENDED;
    uint64_t frame = (uint64_t)(ms / 1000) * a->rate + (ms % 1000) * a->rate / 1000;
    if (!decoder_seek(a, frame)) return MUSIC_ERROR;
    audio_sink_t *sink = sink_open(a->rate, a->channels);
    if (!sink) return MUSIC_ERROR;
    music_audio_state_t result = MUSIC_ERROR;
    int16_t samples[512 * 2];
    unsigned used = 0, count = 0;
    int64_t last_progress = monotonic_ms();
    uint64_t last_heard = frame;
    while (!atomic_load(&a->quit)) {
        if (used == count) {
            count = decoder_read(a, samples, 512);
            int volume = atomic_load_explicit(&a->volume, memory_order_relaxed);
            if (volume < 100) {
                for (unsigned i = 0; i < count * a->channels; ++i)
                    samples[i] = (int32_t)samples[i] * volume / 100;
            }
            used = 0;
        }
        int written = 0;
        if (count) {
            written = sink_write(sink, samples + used * a->channels, count - used);
            if (written < 0 && written != -EAGAIN && written != -EINTR) break;
            if (written > 0) {
                used += written;
                frame += written;
            }
        }
        long queued = sink_delay(sink);
        if (queued < 0) break;
        uint64_t heard = frame > (uint64_t)queued ? frame - (uint64_t)queued : 0;
        if (heard < last_heard) heard = last_heard;
        pthread_mutex_lock(&a->lock);
        bool current = a->generation == generation;
        if (current) a->info.position_ms = frame_ms(a, heard);
        pthread_mutex_unlock(&a->lock);
        if (!current) break;
        if (!count && !queued) {
            if (frame && (!a->length || frame >= a->length)) result = MUSIC_ENDED;
            break;
        }
        if (heard != last_heard || written > 0) last_progress = monotonic_ms();
        if (monotonic_ms() - last_progress >= 5000) break;
        last_heard = heard;
        if (written <= 0) nanosleep(&(struct timespec){.tv_nsec = 3000000}, NULL);
    }
    sink_close(sink);
    return result;
}

static void *audio_worker(void *ctx)
{
    music_audio_t *a = ctx;
    bool ready = decoder_open(a);
    pthread_mutex_lock(&a->lock);
    if (ready) {
        a->info.duration_ms = frame_ms(a, a->length);
        if (a->info.duration_ms && a->info.position_ms > a->info.duration_ms)
            a->info.position_ms = a->info.duration_ms;
    } else {
        a->info.state = MUSIC_ERROR;
    }
    while (ready && !atomic_load(&a->quit)) {
        if (a->info.state != MUSIC_PLAYING) {
            pthread_cond_wait(&a->changed, &a->lock);
            continue;
        }
        unsigned generation = a->generation;
        int64_t pos = a->info.position_ms;
        pthread_mutex_unlock(&a->lock);
        music_audio_state_t state = play_from(a, generation, pos);
        pthread_mutex_lock(&a->lock);
        if (generation == a->generation) {
            a->info.state = state;
            if (state == MUSIC_ENDED && a->info.duration_ms)
                a->info.position_ms = a->info.duration_ms;
        }
    }
    pthread_mutex_unlock(&a->lock);
    decoder_close(a);
    return NULL;
}

static int limit_volume(int value)
{
    if (value < 0) return 0;
    return value > 100 ? 100 : value;
}

#define MUSIC_STATE_DIR "/root/.epass"
#define MUSIC_VOLUME_FILE MUSIC_STATE_DIR "/.music_player_volume"

int music_volume_load(void)
{
    FILE *file = fopen(MUSIC_VOLUME_FILE, "r");
    if (!file) return 100;
    char line[32], *end;
    int volume = 100;
    if (fgets(line, sizeof(line), file)) {
        long value = strtol(line, &end, 10);
        if (end != line && (*end == '\0' || !strcmp(end, "\n")) && value >= 0 && value <= 100)
            volume = (int)value;
    }
    fclose(file);
    return volume;
}

void music_volume_save(int volume_percent)
{
    char temp[] = MUSIC_VOLUME_FILE ".XXXXXX";
    int fd = mkstemp(temp);
    if (fd < 0) { perror("music volume"); return; }
    bool ok = dprintf(fd, "%d\n", limit_volume(volume_percent)) > 0 && fsync(fd) == 0;
    if (close(fd) || !ok || rename(temp, MUSIC_VOLUME_FILE)) {
        perror("music volume");
        unlink(temp);
        return;
    }
    int dir = open(MUSIC_STATE_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0 || fsync(dir) < 0) perror("music volume directory");
    if (dir >= 0) close(dir);
}

music_audio_t *music_audio_open(const char *path, int volume_percent)
{
    if (!path) return NULL;
    music_audio_t *a = calloc(1, sizeof(*a));
    if (!a) return NULL;
    a->path = strdup(path);
    atomic_init(&a->quit, false);
    atomic_init(&a->volume, limit_volume(volume_percent));
    a->info.state = MUSIC_PLAYING;
    if (!a->path || pthread_mutex_init(&a->lock, NULL) != 0) goto fail;
    if (pthread_cond_init(&a->changed, NULL) != 0) goto fail_mutex;
    if (pthread_create(&a->thread, NULL, audio_worker, a) == 0) return a;
    pthread_cond_destroy(&a->changed);
fail_mutex:
    pthread_mutex_destroy(&a->lock);
fail:
    free(a->path);
    free(a);
    return NULL;
}

void music_audio_close(music_audio_t *a)
{
    if (!a) return;
    pthread_mutex_lock(&a->lock);
    atomic_store(&a->quit, true);
    pthread_cond_signal(&a->changed);
    pthread_mutex_unlock(&a->lock);
    pthread_join(a->thread, NULL);
    pthread_cond_destroy(&a->changed);
    pthread_mutex_destroy(&a->lock);
    free(a->path);
    free(a);
}

void music_audio_set_volume(music_audio_t *a, int volume_percent)
{
    if (a) atomic_store_explicit(&a->volume, limit_volume(volume_percent), memory_order_relaxed);
}

void music_audio_pause(music_audio_t *a, bool paused)
{
    if (!a) return;
    pthread_mutex_lock(&a->lock);
    music_audio_state_t state = paused ? MUSIC_PAUSED : MUSIC_PLAYING;
    if (a->info.state != MUSIC_ERROR && a->info.state != state) {
        if (!paused && a->info.state == MUSIC_ENDED) a->info.position_ms = 0;
        a->info.state = state;
        ++a->generation;
        pthread_cond_signal(&a->changed);
    }
    pthread_mutex_unlock(&a->lock);
}

void music_audio_seek(music_audio_t *a, int64_t ms)
{
    if (!a) return;
    pthread_mutex_lock(&a->lock);
    if (a->info.state != MUSIC_ERROR) {
        if (ms < 0) ms = 0;
        if (a->info.duration_ms && ms > a->info.duration_ms) ms = a->info.duration_ms;
        if (a->info.state == MUSIC_ENDED) a->info.state = MUSIC_PAUSED;
        a->info.position_ms = ms;
        ++a->generation;
        pthread_cond_signal(&a->changed);
    }
    pthread_mutex_unlock(&a->lock);
}

music_audio_info_t music_audio_info(music_audio_t *a)
{
    if (!a) return (music_audio_info_t){.state = MUSIC_ERROR};
    pthread_mutex_lock(&a->lock);
    music_audio_info_t info = a->info;
    pthread_mutex_unlock(&a->lock);
    return info;
}
