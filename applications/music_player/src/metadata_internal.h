#ifndef MUSIC_METADATA_INTERNAL_H
#define MUSIC_METADATA_INTERNAL_H

#include "metadata.h"

#define MUSIC_TEXT_LIMIT (256 * 1024u)

/* ID3 uses 0 for Latin-1, 1 for UTF-16 with BOM, 2 for UTF-16BE and 3 for UTF-8.
 * 4 preserves a little-endian BOM from an earlier field in the same frame. */
char *music_decode_text(const unsigned char *bytes, size_t len, unsigned encoding);
void music_set_lyrics(music_metadata_t *metadata, char *text);
void music_set_sylt(music_metadata_t *metadata, const unsigned char *p, size_t n, unsigned encoding);
void music_clear_lyrics(music_metadata_t *metadata);
size_t music_after_description(const unsigned char *p, size_t n, unsigned encoding);

#endif
