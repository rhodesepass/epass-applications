#ifndef MUSIC_METADATA_H
#define MUSIC_METADATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int64_t time_ms;
    char *text;
} music_lyric_line_t;

typedef struct {
    char *title;
    char *artist;
    char *cover_path;
    music_lyric_line_t *lyrics;
    size_t lyric_count;
    bool lyrics_timed;
    bool temporary_cover;
    int cover_fd;
} music_metadata_t;

/* Initialize to zero before the first load. Release any LVGL reference to
 * cover_path before reloading or clearing the metadata. */
void music_metadata_load(music_metadata_t *metadata, const char *song_path);
void music_metadata_clear(music_metadata_t *metadata);
int music_metadata_lyric_index(const music_metadata_t *metadata, int64_t position_ms);

#endif
