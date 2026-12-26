#define _GNU_SOURCE
#include "metadata_internal.h"

#include <dirent.h>
#include <errno.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define TAG_LIMIT (8 * 1024 * 1024u)

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

static uint32_t syncsafe(const unsigned char *p)
{
    if ((p[0] | p[1] | p[2] | p[3]) & 0x80) return UINT32_MAX;
    return (uint32_t)p[0] << 21 | (uint32_t)p[1] << 14 | (uint32_t)p[2] << 7 | p[3];
}

static unsigned char *read_block(FILE *f, size_t size)
{
    if (!size || size > TAG_LIMIT) return NULL;
    unsigned char *data = malloc(size);
    if (data && fread(data, 1, size, f) != size) {
        free(data);
        data = NULL;
    }
    return data;
}

static void set_field(char **field, const unsigned char *p, size_t size, unsigned encoding)
{
    if (*field || !size || size > MUSIC_TEXT_LIMIT) return;
    char *s = music_decode_text(p, size, encoding);
    if (s && *s) *field = s;
    else free(s);
}

static void parse_lyrics(music_metadata_t *m, const unsigned char *p, size_t size, unsigned encoding)
{
    char *text = music_decode_text(p, size, encoding);
    music_set_lyrics(m, text);
    free(text);
}

static void clear_cover(music_metadata_t *m)
{
    if (m->temporary_cover) close(m->cover_fd);
    free(m->cover_path);
    m->cover_path = NULL;
    m->temporary_cover = false;
}

static const char *image_suffix(const unsigned char *p, size_t n)
{
    if (n >= 24 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8)) return ".png";
    if (n >= 4 && p[0] == 0xff && p[1] == 0xd8 && p[2] == 0xff) return ".jpg";
    return NULL;
}

static bool save_cover(music_metadata_t *m, const unsigned char *p, size_t n)
{
    const char *suffix = image_suffix(p, n);
    if (!suffix || n > TAG_LIMIT) return false;
    /* The decoder probes the signature. Keep no named file in tmpfs,
     * including when the player is killed before metadata cleanup. */
    int fd = memfd_create("epass-cover", MFD_CLOEXEC);
    if (fd < 0) return false;
    size_t done = 0;
    while (done < n) {
        ssize_t written = write(fd, p + done, n - done);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) { close(fd); return false; }
        done += written;
    }
    char path[48];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
    char *copy = strdup(path);
    if (!copy) { close(fd); return false; }
    clear_cover(m);
    m->cover_fd = fd;
    m->cover_path = copy;
    m->temporary_cover = true;
    return true;
}

/* UTF-16 descriptions terminate on a code unit boundary. */
size_t music_after_description(const unsigned char *p, size_t n, unsigned encoding)
{
    if (encoding == 1 || encoding == 2 || encoding == 4) {
        for (size_t i = 0; i + 1 < n; i += 2)
            if (!p[i] && !p[i + 1]) return i + 2;
    } else {
        const unsigned char *end = memchr(p, 0, n);
        if (end) return (size_t)(end - p) + 1;
    }
    return n;
}

static size_t deunsync(unsigned char *p, size_t n)
{
    size_t dst = 0;
    for (size_t i = 0; i < n; i++) {
        p[dst++] = p[i];
        if (p[i] == 0xff && i + 1 < n && !p[i + 1]) i++;
    }
    return dst;
}

static void parse_id3_frame(music_metadata_t *m, const unsigned char *id,
                            const unsigned char *p, size_t n, bool *front)
{
    if (!n || p[0] > 3) return;
    unsigned enc = *p++;
    n--;
    if (!memcmp(id, "TIT2", 4)) set_field(&m->title, p, n, enc);
    else if (!memcmp(id, "TPE1", 4)) set_field(&m->artist, p, n, enc);
    else if (!memcmp(id, "USLT", 4) || !memcmp(id, "SYLT", 4)) {
        bool synced = id[0] == 'S';
        size_t prefix = synced ? 5 : 3;
        if (n < prefix || (!synced && m->lyrics_timed)) return;
        if (synced && (p[3] != 2 || p[4] > 1)) return;
        if (enc == 1 && n - prefix >= 2 && !memcmp(p + prefix, "\xff\xfe", 2)) enc = 4;
        size_t off = prefix + music_after_description(p + prefix, n - prefix, enc);
        if (synced) music_set_sylt(m, p + off, n - off, enc);
        else parse_lyrics(m, p + off, n - off, enc);
    } else if (!memcmp(id, "APIC", 4) && !*front) {
        size_t off = music_after_description(p, n, 0);
        if (off == n) return;
        unsigned type = p[off++];
        if (m->cover_path && type != 3) return;
        off += music_after_description(p + off, n - off, enc);
        if (save_cover(m, p + off, n - off)) *front = type == 3;
    }
}

static void read_id3(music_metadata_t *m, FILE *f, size_t available)
{
    unsigned char h[10];
    if (available < sizeof(h) || fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3)) return;
    unsigned version = h[3], flags = h[5];
    size_t size = syncsafe(h + 6);
    if ((version != 3 && version != 4) || size > available - 10) return;
    unsigned char *tag = read_block(f, size);
    if (!tag) return;
    if (version == 3 && (flags & 0x80)) size = deunsync(tag, size);
    size_t off = 0;
    if ((flags & 0x40) && size >= 4) {
        uint32_t ext = version == 3 ? be32(tag) : syncsafe(tag);
        if (ext > size || (version == 3 && ext > size - 4)) goto done;
        off = ext + (version == 3 ? 4 : 0);
    }
    bool front = false;
    while (size - off >= 10 && tag[off]) {
        const unsigned char *id = tag + off;
        size_t n = version == 3 ? be32(id + 4) : syncsafe(id + 4);
        unsigned format = id[9];
        off += 10;
        if (n > size - off) break;
        unsigned char *p = tag + off;
        off += n;
        /* Compressed, encrypted and grouped frames carry a different payload. */
        if (format & (version == 3 ? 0xe0 : 0x4c)) continue;
        if (version == 4) {
            if ((flags & 0x80) || (format & 2)) n = deunsync(p, n);
            if (format & 1) {
                if (n < 4) continue;
                p += 4;
                n -= 4;
            }
        }
        parse_id3_frame(m, id, p, n, &front);
    }
done:
    free(tag);
}

static void parse_comments(music_metadata_t *m, const unsigned char *p, size_t size)
{
    if (size < 8 || le32(p) > size - 8) return;
    size_t off = 4u + le32(p);
    uint32_t count = le32(p + off);
    off += 4;
    for (uint32_t i = 0; i < count && size - off >= 4; i++) {
        size_t n = le32(p + off);
        off += 4;
        if (n > size - off) return;
        const char *key = (const char *)p + off;
        if (n >= 6 && !strncasecmp(key, "TITLE=", 6))
            set_field(&m->title, p + off + 6, n - 6, 3);
        else if (n >= 7 && !strncasecmp(key, "ARTIST=", 7))
            set_field(&m->artist, p + off + 7, n - 7, 3);
        else if (n >= 7 && !strncasecmp(key, "LYRICS=", 7))
            parse_lyrics(m, p + off + 7, n - 7, 3);
        else if (n >= 15 && !strncasecmp(key, "UNSYNCEDLYRICS=", 15))
            parse_lyrics(m, p + off + 15, n - 15, 3);
        off += n;
    }
}

static void parse_flac_picture(music_metadata_t *m, const unsigned char *p, size_t size, bool *front)
{
    if (size < 32 || *front) return;
    uint32_t type = be32(p);
    if (m->cover_path && type != 3) return;
    size_t off = 4;
    for (int i = 0; i < 2; i++) {
        if (size - off < 4) return;
        size_t len = be32(p + off);
        off += 4;
        if (len > size - off) return;
        off += len;
    }
    if (size - off < 20) return;
    size_t n = be32(p + off + 16);
    off += 20;
    if (n <= size - off && save_cover(m, p + off, n)) *front = type == 3;
}

static void read_flac(music_metadata_t *m, FILE *f)
{
    bool front = false;
    unsigned char h[4];
    while (fread(h, 1, 4, f) == 4) {
        unsigned type = h[0] & 0x7f;
        size_t n = be32(h) & 0xffffff;
        if (n <= TAG_LIMIT && n && (type == 4 || (type == 6 && !front))) {
            unsigned char *p = read_block(f, n);
            if (!p) break;
            if (type == 4) parse_comments(m, p, n);
            else parse_flac_picture(m, p, n, &front);
            free(p);
        } else if (fseek(f, (long)n, SEEK_CUR)) break;
        if (h[0] & 0x80) break;
    }
}

static void read_wav_info(music_metadata_t *m, FILE *f, size_t remaining)
{
    unsigned char h[8];
    if (remaining < 4 || fread(h, 1, 4, f) != 4 || memcmp(h, "INFO", 4)) return;
    remaining -= 4;
    while (remaining >= 8 && fread(h, 1, 8, f) == 8) {
        remaining -= 8;
        size_t n = le32(h + 4);
        if (n > remaining || n + (n & 1) > remaining) break;
        char **field = NULL;
        if (!memcmp(h, "INAM", 4)) field = &m->title;
        if (!memcmp(h, "IART", 4)) field = &m->artist;
        if (field && n && n <= MUSIC_TEXT_LIMIT) {
            unsigned char *p = read_block(f, n);
            if (!p) break;
            set_field(field, p, n, 3);
            free(p);
            if (n & 1) fgetc(f);
        } else if (fseek(f, (long)(n + (n & 1)), SEEK_CUR)) break;
        remaining -= n + (n & 1);
    }
}

static void read_wav(music_metadata_t *m, FILE *f)
{
    unsigned char h[8];
    if (fread(h, 1, 8, f) != 8 || memcmp(h + 4, "WAVE", 4)) return;
    uint32_t size = le32(h);
    if (size < 4) return;
    uint64_t remaining = size - 4;
    while (remaining >= 8 && fread(h, 1, 8, f) == 8) {
        uint32_t n = le32(h + 4);
        uint64_t padded = (uint64_t)n + (n & 1);
        remaining -= 8;
        if (padded > remaining) break;
        off_t start = ftello(f);
        if (start < 0) break;
        if (!memcmp(h, "LIST", 4)) read_wav_info(m, f, n);
        else if (!strncasecmp((const char *)h, "id3 ", 4)) read_id3(m, f, n);
        if (fseeko(f, start + (off_t)padded, SEEK_SET)) break;
        remaining -= padded;
    }
}

static char *join_path(const char *dir, const char *name)
{
    char *path = NULL;
    if (asprintf(&path, "%s/%s", dir, name) < 0) return NULL;
    return path;
}

static void sidecar_lyrics(music_metadata_t *m, const char *path, size_t n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return;
    unsigned char *data = read_block(f, n);
    fclose(f);
    if (!data) return;
    bool utf16 = n >= 2 && (!memcmp(data, "\xff\xfe", 2) || !memcmp(data, "\xfe\xff", 2));
    parse_lyrics(m, data, n, utf16 ? 1 : 3);
    free(data);
}

static void read_sidecars(music_metadata_t *m, const char *dir, const char *stem)
{
    DIR *d = opendir(dir);
    if (!d) return;
    int best = 4;
    char *cover = NULL;
    struct dirent *e;
    while ((e = readdir(d))) {
        const char *ext = strrchr(e->d_name, '.');
        if (!ext || ext == e->d_name) continue;
        size_t n = (size_t)(ext - e->d_name);
        bool same = n == strlen(stem) && !strncasecmp(e->d_name, stem, n);
        bool lyric = same && !strcasecmp(ext, ".lrc");
        int rank = 4;
        if (!m->cover_path && (!strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg") ||
                               !strcasecmp(ext, ".png"))) {
            if (same) rank = 0;
            else if (n == 5 && !strncasecmp(e->d_name, "cover", n)) rank = 1;
            else if (n == 6 && !strncasecmp(e->d_name, "folder", n)) rank = 2;
            else if (n == 5 && !strncasecmp(e->d_name, "front", n)) rank = 3;
        }
        if (!lyric && rank >= best) continue;
        char *path = join_path(dir, e->d_name);
        struct stat st;
        if (path && !stat(path, &st) && S_ISREG(st.st_mode) && st.st_size > 0) {
            if (lyric && st.st_size <= MUSIC_TEXT_LIMIT) sidecar_lyrics(m, path, (size_t)st.st_size);
            if (rank < best && st.st_size <= TAG_LIMIT) {
                free(cover);
                cover = path;
                path = NULL;
                best = rank;
            }
        }
        free(path);
    }
    closedir(d);
    if (cover) m->cover_path = cover;
}

void music_metadata_load(music_metadata_t *m, const char *path)
{
    music_metadata_clear(m);
    if (!path) return;
    FILE *f = fopen(path, "rb");
    if (f) {
        unsigned char h[4];
        if (fread(h, 1, 4, f) == 4) {
            if (!memcmp(h, "fLaC", 4)) read_flac(m, f);
            else if (!memcmp(h, "RIFF", 4)) read_wav(m, f);
            else if (!memcmp(h, "ID3", 3) && !fseek(f, 0, SEEK_SET)) read_id3(m, f, SIZE_MAX);
        }
        fclose(f);
    }
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    const char *ext = strrchr(name, '.');
    char *stem = ext && ext != name ? strndup(name, (size_t)(ext - name)) : strdup(name);
    char *dir = slash && slash != path ? strndup(path, (size_t)(slash - path)) : strdup(slash ? "/" : ".");
    if (dir && stem) read_sidecars(m, dir, stem);
    free(dir);
    if (!m->title) m->title = stem;
    else free(stem);
}

void music_metadata_clear(music_metadata_t *m)
{
    free(m->title);
    free(m->artist);
    clear_cover(m);
    music_clear_lyrics(m);
    *m = (music_metadata_t){0};
}
