#include "audio.h"
#include "media_files.h"
#include "media_platform.h"
#include "metadata.h"
#include "ui.h"
#ifdef MUSIC_CACHED_DISPLAY
#include "display.h"
#endif

#include <limits.h>
#include "epass/app.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

typedef struct {
    media_files_t tracks;
    music_metadata_t metadata;
    music_audio_t *audio;
    music_ui_t *ui;
    int volume;
} music_player_t;

static bool is_song(const char *name)
{
    const char *ext = strrchr(name, '.');
    return ext && (!strcasecmp(ext, ".mp3") || !strcasecmp(ext, ".wav") ||
                   !strcasecmp(ext, ".flac"));
}

static const char *track_name(void *context, size_t index)
{
    const media_files_t *tracks = context;
    return strrchr(tracks->paths[index], '/') + 1;
}

static void play(music_player_t *player, size_t index)
{
    const char *path = player->tracks.paths[index];
    music_audio_close(player->audio);
    player->audio = music_audio_open(path, player->volume);
    player->tracks.current = index;

    /* LVGL releases the old cover while attaching the new track. */
    music_metadata_t old = player->metadata;
    player->metadata = (music_metadata_t){0};
    music_metadata_load(&player->metadata, path);
    music_ui_set_track(player->ui, index, &player->metadata);
    music_metadata_clear(&old);
}

static uint32_t display_ms(int64_t ms)
{
    if (ms <= 0) return 0;
    return ms > UINT32_MAX ? UINT32_MAX : (uint32_t)ms;
}

static music_player_t state;

static void create(void)
{
    media_platform_t *platform = epass_platform();
#ifdef MUSIC_CACHED_DISPLAY
    music_display_init(platform);
#endif
    state.volume = music_volume_load();
    state.ui = music_ui_create(platform->width, platform->height, &platform->input,
                               state.tracks.count, track_name, &state.tracks);
    if (!state.ui) epass_fail();
    else play(&state, state.tracks.current);
}

static void destroy(void)
{
    if (!state.ui) return;
    music_audio_close(state.audio);
    music_ui_destroy(state.ui);
    music_metadata_clear(&state.metadata);
}

static void tick(void)
{
    music_player_t *player = &state;
    size_t current = player->tracks.current;
    size_t count = player->tracks.count;
    music_audio_info_t info = music_audio_info(player->audio);
    music_command_t command = music_ui_input(player->ui);
    switch (command.action) {
    case MUSIC_EXIT:
        epass_exit();
        return;
    case MUSIC_PREV:
        play(player, current ? current - 1 : count - 1);
        break;
    case MUSIC_NEXT:
        play(player, (current + 1) % count);
        break;
    case MUSIC_SELECT:
        if (command.index < count) play(player, command.index);
        break;
    case MUSIC_TOGGLE:
        if (info.state == MUSIC_ERROR)
            play(player, current);
        else
            music_audio_pause(player->audio, info.state == MUSIC_PLAYING);
        break;
    case MUSIC_SEEK:
        music_audio_seek(player->audio, command.position_ms);
        break;
    case MUSIC_VOLUME:
        player->volume = command.volume;
        music_audio_set_volume(player->audio, player->volume);
        if (command.save_volume && player->volume != music_volume_load())
            music_volume_save(player->volume);
        break;
    case MUSIC_NONE:
        if (info.state == MUSIC_ENDED && current + 1 < count)
            play(player, current + 1);
        break;
    }
    info = music_audio_info(player->audio);
    music_ui_update(player->ui, display_ms(info.position_ms), display_ms(info.duration_ms),
                    info.state, player->volume,
                    info.state == MUSIC_ERROR ? "播放失败，请检查文件和音频输出" : NULL);
}

int main(int argc, char **argv)
{
    if (argc != 2 || !is_song(argv[1])) {
        fprintf(stderr, "usage: %s <song.mp3|song.wav|song.flac>\n", argv[0]);
        return 2;
    }
    if (!media_files_load(&state.tracks, argv[1], is_song)) {
        fprintf(stderr, "cannot open music directory for %s\n", argv[1]);
        return 1;
    }
    int result = epass_run(argc, argv, &(epass_app_t){
        .on_create = create, .on_tick = tick, .on_destroy = destroy, .manual_input = true
    });
    media_files_free(&state.tracks);
    return result;
}
