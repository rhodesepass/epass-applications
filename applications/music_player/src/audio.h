#ifndef EPASS_MUSIC_AUDIO_H
#define EPASS_MUSIC_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

typedef struct music_audio music_audio_t;

typedef enum {
    MUSIC_PLAYING,
    MUSIC_PAUSED,
    MUSIC_ENDED,
    MUSIC_ERROR
} music_audio_state_t;

typedef struct {
    music_audio_state_t state;
    int64_t position_ms;
    int64_t duration_ms;
} music_audio_info_t;

music_audio_t *music_audio_open(const char *path, int volume_percent);
void music_audio_close(music_audio_t *audio);
void music_audio_set_volume(music_audio_t *audio, int volume_percent);
void music_audio_pause(music_audio_t *audio, bool paused);
void music_audio_seek(music_audio_t *audio, int64_t position_ms);
music_audio_info_t music_audio_info(music_audio_t *audio);
int music_volume_load(void);
void music_volume_save(int volume_percent);

#endif
