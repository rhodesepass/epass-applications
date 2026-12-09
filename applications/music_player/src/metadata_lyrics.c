#define _POSIX_C_SOURCE 200809L
#include "metadata_internal.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static unsigned read_unit(const unsigned char *s, bool little)
{
    return little ? s[0] | (unsigned)s[1] << 8 : (unsigned)s[0] << 8 | s[1];
}

static char *write_utf8(char *dst, unsigned c)
{
    if (c < 0x80) {
        *dst++ = (char)c;
    } else if (c < 0x800) {
        *dst++ = (char)(0xc0 | (c >> 6));
        *dst++ = (char)(0x80 | (c & 0x3f));
    } else if (c < 0x10000) {
        *dst++ = (char)(0xe0 | (c >> 12));
        *dst++ = (char)(0x80 | ((c >> 6) & 0x3f));
        *dst++ = (char)(0x80 | (c & 0x3f));
    } else {
        *dst++ = (char)(0xf0 | (c >> 18));
        *dst++ = (char)(0x80 | ((c >> 12) & 0x3f));
        *dst++ = (char)(0x80 | ((c >> 6) & 0x3f));
        *dst++ = (char)(0x80 | (c & 0x3f));
    }
    return dst;
}

char *music_decode_text(const unsigned char *bytes, size_t len, unsigned encoding)
{
    if (len > MUSIC_TEXT_LIMIT || encoding > 4) return NULL;
    if (encoding == 3) {
        if (len >= 3 && !memcmp(bytes, "\xef\xbb\xbf", 3)) {
            bytes += 3;
            len -= 3;
        }
        return strndup((const char *)bytes, len);
    }
    bool little = encoding == 4;
    if (encoding != 0 && len >= 2 &&
        ((bytes[0] == 0xff && bytes[1] == 0xfe) || (bytes[0] == 0xfe && bytes[1] == 0xff))) {
        little = bytes[0] == 0xff;
        bytes += 2;
        len -= 2;
    }
    char *text = malloc(len * 2 + 1);
    if (!text) return NULL;
    char *out = text;
    for (size_t i = 0; i < len;) {
        unsigned c;
        if (encoding == 0) {
            c = bytes[i++];
        } else {
            if (len - i < 2) break;
            c = read_unit(bytes + i, little);
            i += 2;
            if (c >= 0xd800 && c <= 0xdbff && len - i >= 2) {
                unsigned low = read_unit(bytes + i, little);
                if (low >= 0xdc00 && low <= 0xdfff) {
                    c = 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00;
                    i += 2;
                }
            }
            if (c >= 0xd800 && c <= 0xdfff) c = 0xfffd;
        }
        if (!c) break;
        out = write_utf8(out, c);
    }
    *out = 0;
    return text;
}

static const char *timestamp(const char *p, int64_t *ms)
{
    if (*p++ != '[' || !isdigit((unsigned char)*p)) return NULL;
    char *end;
    long minute = strtol(p, &end, 10);
    if (minute > 100000 || *end != ':' || !isdigit((unsigned char)end[1])) return NULL;
    long second = strtol(end + 1, &end, 10);
    if (second >= 60) return NULL;
    long fraction = 0;
    if (*end == '.' || *end == ':') {
        end++;
        int place = 100;
        if (!isdigit((unsigned char)*end)) return NULL;
        while (isdigit((unsigned char)*end)) {
            fraction += (*end++ - '0') * place;
            place /= 10;
        }
    }
    if (*end != ']') return NULL;
    *ms = ((int64_t)minute * 60 + second) * 1000 + fraction;
    return end + 1;
}

typedef struct {
    music_metadata_t parsed;
    size_t capacity;
    size_t text_bytes;
} lyric_builder_t;

static bool append_line(lyric_builder_t *builder, int64_t ms, const char *text)
{
    music_metadata_t *m = &builder->parsed;
    size_t bytes = strlen(text) + 1;
    if (m->lyric_count == 4096 || bytes > MUSIC_TEXT_LIMIT - builder->text_bytes) return false;
    if (m->lyric_count == builder->capacity) {
        size_t cap = builder->capacity ? 2 * builder->capacity : 32;
        void *p = realloc(m->lyrics, cap * sizeof(*m->lyrics));
        if (!p) return false;
        m->lyrics = p;
        builder->capacity = cap;
    }
    char *copy = strdup(text);
    if (!copy) return false;
    m->lyrics[m->lyric_count++] = (music_lyric_line_t){ms, copy};
    builder->text_bytes += bytes;
    return true;
}

void music_clear_lyrics(music_metadata_t *m)
{
    for (size_t i = 0; i < m->lyric_count; i++) free(m->lyrics[i].text);
    free(m->lyrics);
    m->lyrics = NULL;
    m->lyric_count = 0;
    m->lyrics_timed = false;
}

static int compare_lines(const void *a, const void *b)
{
    const music_lyric_line_t *left = a, *right = b;
    return (left->time_ms > right->time_ms) - (left->time_ms < right->time_ms);
}

static void apply_lyrics(music_metadata_t *m, lyric_builder_t *b, long offset)
{
    if (!b->parsed.lyric_count) return;
    if (b->parsed.lyrics_timed) {
        qsort(b->parsed.lyrics, b->parsed.lyric_count, sizeof(*b->parsed.lyrics), compare_lines);
        for (size_t i = 0; i < b->parsed.lyric_count; i++)
            b->parsed.lyrics[i].time_ms -= offset;
    }
    music_clear_lyrics(m);
    m->lyrics = b->parsed.lyrics;
    m->lyric_count = b->parsed.lyric_count;
    m->lyrics_timed = b->parsed.lyrics_timed;
}

void music_set_sylt(music_metadata_t *m, const unsigned char *p, size_t n, unsigned encoding)
{
    if (n > MUSIC_TEXT_LIMIT) return;
    lyric_builder_t b = {0};
    b.parsed.lyrics_timed = true;
    unsigned term = encoding == 1 || encoding == 2 || encoding == 4 ? 2 : 1;
    while (n > 4) {
        size_t skip = music_after_description(p, n, encoding);
        if (skip < term || n - skip < 4) break;
        const unsigned char *t = p + skip;
        uint32_t ms = (uint32_t)t[0] << 24 | (uint32_t)t[1] << 16 | (uint32_t)t[2] << 8 | t[3];
        char *words = music_decode_text(p, skip - term, encoding);
        if (!words) break;
        const char *start = words + strspn(words, "\r\n");
        bool ok = append_line(&b, ms, start);
        free(words);
        if (!ok) break;
        p += skip + 4;
        n -= skip + 4;
    }
    apply_lyrics(m, &b, 0);
}

void music_set_lyrics(music_metadata_t *m, char *text)
{
    if (!text) return;
    lyric_builder_t b = {0};
    long offset = 0;
    char *save = NULL;
    for (char *line = strtok_r(text, "\n\r", &save); line; line = strtok_r(NULL, "\n\r", &save)) {
        while (*line == ' ' || *line == '\t') line++;
        int64_t ms;
        const char *after = timestamp(line, &ms);
        if (after) {
            if (!b.parsed.lyrics_timed) {
                music_clear_lyrics(&b.parsed);
                b.capacity = b.text_bytes = 0;
                b.parsed.lyrics_timed = true;
            }
            const char *words = after;
            while ((after = timestamp(words, &ms))) words = after;
            const char *p = line;
            while (p < words) {
                p = timestamp(p, &ms);
                if (!append_line(&b, ms, words)) break;
            }
        } else if (!strncasecmp(line, "[offset:", 8)) {
            char *end;
            long val = strtol(line + 8, &end, 10);
            if (*end == ']' && val >= -3600000 && val <= 3600000) offset = val;
        } else if (*line && !b.parsed.lyrics_timed) {
            /* LRC metadata such as [ar:...] must not become a lyric. */
            if (*line == '[' && strchr(line, ':') && strchr(line, ']')) continue;
            if (!append_line(&b, -1, line)) break;
        }
    }
    apply_lyrics(m, &b, offset);
}

int music_metadata_lyric_index(const music_metadata_t *m, int64_t position_ms)
{
    if (!m->lyrics_timed) return -1;
    size_t low = 0, high = m->lyric_count;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (m->lyrics[mid].time_ms <= position_ms) low = mid + 1;
        else high = mid;
    }
    return (int)low - 1;
}
