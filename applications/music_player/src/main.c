#include "audio.h"
#include "hal_run.h"
#include "media_files.h"
#include "media_platform.h"
#include "metadata.h"
#include "ui.h"

#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

typedef struct {
    media_platform_t platform;
    media_files_t tracks;
    music_metadata_t metadata;
    music_audio_t *audio;
    music_ui_t *ui;
    int volume;
} music_player_t;

static volatile sig_atomic_t stopping;

static void stop_signal(int signo)
{
    (void)signo;
    stopping = 1;
}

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

static bool tick(void *context)
{
    music_player_t *player = context;
    if (stopping) return false;
    size_t current = player->tracks.current;
    size_t count = player->tracks.count;
    music_audio_info_t info = music_audio_info(player->audio);
    music_command_t command = music_ui_input(player->ui);
    switch (command.action) {
    case MUSIC_EXIT:
        return false;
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
    uint32_t wait = lv_timer_handler();
    hal_idle(LV_CLAMP(2, wait, 20));
    return true;
}

int main(int argc, char **argv)
{
    music_player_t player = {0};
    if (argc != 2 || !is_song(argv[1])) {
        fprintf(stderr, "usage: %s <song.mp3|song.wav|song.flac>\n", argv[0]);
        return 2;
    }
    if (!media_files_load(&player.tracks, argv[1], is_song)) {
        fprintf(stderr, "cannot open music directory for %s\n", argv[1]);
        return 1;
    }
    stopping = 0;
    player.volume = music_volume_load();
    signal(SIGINT, stop_signal);
    signal(SIGTERM, stop_signal);
    int result = 1;
    if (media_platform_init(&player.platform, hal_input_init)) {
        player.ui = music_ui_create(player.platform.width, player.platform.height,
                                    &player.platform.input, player.tracks.count,
                                    track_name, &player.tracks);
        if (player.ui) {
            play(&player, player.tracks.current);
            hal_run(tick, &player);
            music_audio_close(player.audio);
            music_ui_destroy(player.ui);
            music_metadata_clear(&player.metadata);
            result = 0;
        }
        media_platform_destroy(&player.platform);
    }
    media_files_free(&player.tracks);
    return result;
}
