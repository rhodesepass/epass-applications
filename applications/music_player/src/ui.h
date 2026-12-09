#pragma once

#include "audio.h"
#include "hal_input.h"
#include "metadata.h"

typedef struct music_ui music_ui_t;
typedef const char *(*music_track_name_t)(void *context, size_t index);

enum music_action {
    MUSIC_NONE, MUSIC_PREV, MUSIC_NEXT, MUSIC_TOGGLE, MUSIC_SEEK, MUSIC_SELECT, MUSIC_VOLUME, MUSIC_EXIT
};

typedef struct {
    enum music_action action;
    size_t index;
    uint32_t position_ms;
    int volume;
    bool save_volume;
} music_command_t;

music_ui_t *music_ui_create(int width, int height, hal_input_t *input, size_t count,
                            music_track_name_t name, void *context);
/* metadata stays owned by the caller until the next track change. */
void music_ui_set_track(music_ui_t *ui, size_t index, const music_metadata_t *metadata);
void music_ui_update(music_ui_t *ui, uint32_t position_ms, uint32_t duration_ms,
                     music_audio_state_t state, int volume, const char *error);
music_command_t music_ui_input(music_ui_t *ui);
void music_ui_destroy(music_ui_t *ui);
