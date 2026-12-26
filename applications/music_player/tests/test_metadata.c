#define _POSIX_C_SOURCE 200809L
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "metadata.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

typedef struct {
    unsigned char data[2048];
    size_t len;
} fixture_t;

static void add(fixture_t *b, const void *p, size_t n)
{
    assert(n <= sizeof(b->data) - b->len);
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

static void number(fixture_t *b, size_t n, bool big)
{
    unsigned char bytes[4];
    for (int i = 0; i < 4; i++) bytes[big ? 3 - i : i] = (unsigned char)(n >> (8 * i));
    add(b, bytes, 4);
}

static void write_data(const char *path, const void *p, size_t n)
{
    FILE *out = fopen(path, "wb");
    assert(out && fwrite(p, 1, n, out) == n && !fclose(out));
}

static void frame(fixture_t *b, const char *id, const void *p, size_t size)
{
    add(b, id, 4);
    number(b, size, true);
    add(b, "\0\0", 2);
    add(b, p, size);
}

static void check_cover(const music_metadata_t *m)
{
    assert(m->cover_path);
    FILE *f = fopen(m->cover_path, "rb");
    assert(f);
    unsigned char data[4];
    assert(fread(data, 1, 4, f) == 4 && !memcmp(data, "\xff\xd8\xff\xe0", 4));
    fclose(f);
}

static void test_mp3(void)
{
    fixture_t tag = {0};
    add(&tag, "ID3\3\0\0\0\0\0\0", 10);
    static const unsigned char title[] = {1, 0xff, 0xfe, 0x4c, 0x6b, 0x3c, 0xd8, 0xb5, 0xdf};
    frame(&tag, "TIT2", title, sizeof(title));
    frame(&tag, "TPE1", "\0Bj\xf6rk", 6);
    static const char lyric[] = "\3eng\0first line\r\nsecond line";
    frame(&tag, "USLT", lyric, sizeof(lyric));
    static const char cover[] = "\3image/jpeg\0\3\0\xff\xd8\xff\xe0";
    frame(&tag, "APIC", cover, sizeof(cover) - 1);
    size_t n = tag.len - 10;
    tag.data[8] = (unsigned char)(n >> 7);
    tag.data[9] = (unsigned char)(n & 0x7f);
    write_data("song.mp3", tag.data, tag.len);
    music_metadata_t m = {0};
    music_metadata_load(&m, "song.mp3");
    assert(!strcmp(m.title, "歌🎵") && !strcmp(m.artist, "Björk"));
    assert(!m.lyrics_timed && m.lyric_count == 2 && !strcmp(m.lyrics[1].text, "second line"));
    assert(music_metadata_lyric_index(&m, 0) == -1);
    check_cover(&m);
    char *old_cover = strdup(m.cover_path);
    assert(old_cover && m.temporary_cover && !strncmp(old_cover, "/proc/self/fd/", 14));
    struct stat before, after;
    assert(!stat(old_cover, &before) && !before.st_nlink);
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        music_metadata_load(&m, "song.mp3");
        check_cover(&m);
        assert(!stat(m.cover_path, &after) && !after.st_nlink);
        _exit(0); /* No metadata cleanup on abnormal termination. */
    }
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    static const char lrc[] = "\xef\xbb\xbf[ar:测试]\r\n[00:02.50][00:04]副歌\n[00:01.201]第一行\n[offset:100]";
    write_data("song.LRC", lrc, sizeof(lrc) - 1);
    music_metadata_load(&m, "song.mp3");
    /* File descriptor numbers can be reused when switching tracks. */
    assert(stat(old_cover, &after) || before.st_ino != after.st_ino);
    check_cover(&m);
    assert(m.lyrics_timed && m.lyric_count == 3 && !strcmp(m.lyrics[0].text, "第一行"));
    assert(music_metadata_lyric_index(&m, 1100) == -1);
    assert(music_metadata_lyric_index(&m, 1101) == 0);
    assert(music_metadata_lyric_index(&m, 2399) == 0);
    assert(music_metadata_lyric_index(&m, 2400) == 1);
    assert(music_metadata_lyric_index(&m, 3900) == 2);
    music_metadata_clear(&m);
    assert(access(old_cover, F_OK) != 0);
    free(old_cover);
    unlink("song.LRC");
    unlink("song.mp3");
}

static void test_wav(void)
{
    fixture_t wav = {0};
    add(&wav, "RIFF", 4);
    number(&wav, 42, false);
    add(&wav, "WAVELIST", 8);
    number(&wav, 30, false);
    add(&wav, "INFOINAM", 8);
    number(&wav, 5, false);
    add(&wav, "Theme\0IART", 10);
    number(&wav, 3, false);
    add(&wav, "Max\0", 4);
    write_data("disc.wav", wav.data, wav.len);
    static const unsigned char lrc[] = {0xff, 0xfe, 0x4c, 0x6b, '\n', 0, 'B', 0};
    write_data("disc.lrc", lrc, sizeof(lrc));
    write_data("Folder.JPG", "\xff\xd8\xff\xe0", 4);
    music_metadata_t m = {0};
    music_metadata_load(&m, "disc.wav");
    assert(!strcmp(m.title, "Theme") && !strcmp(m.artist, "Max"));
    assert(!m.lyrics_timed && m.lyric_count == 2 && !strcmp(m.lyrics[0].text, "歌"));
    check_cover(&m);
    music_metadata_clear(&m);
    assert(!access("Folder.JPG", F_OK));
    unlink("Folder.JPG");
    unlink("disc.lrc");
    unlink("disc.wav");
}

static void test_synced_id3(void)
{
    fixture_t tag = {0};
    add(&tag, "ID3\4\0\0\0\0\0\0", 10);
    static const unsigned char lyric[] = {
        1, 'e','n','g', 2, 1, 0xff,0xfe, 0,0,
        0x4c,0x6b, 0,0, 0,0,0,250,
        'B',0, 0,0, 0,0,1,244
    };
    frame(&tag, "SYLT", lyric, sizeof(lyric));
    frame(&tag, "USLT", "\3eng\0ignore", 11);
    tag.data[9] = (unsigned char)(tag.len - 10);
    write_data("sync.mp3", tag.data, tag.len);
    music_metadata_t m = {0};
    music_metadata_load(&m, "sync.mp3");
    assert(m.lyrics_timed && m.lyric_count == 2 && m.lyrics[1].time_ms == 500);
    assert(!strcmp(m.lyrics[0].text, "歌"));
    music_metadata_clear(&m);
    unlink("sync.mp3");
}

static void test_flac(void)
{
    fixture_t comment = {0}, pic = {0}, flac = {0};
    number(&comment, 0, false);
    number(&comment, 3, false);
    const char *entries[] = {"artist=作者", "TITLE=FLAC 曲", "LYRICS=[00:12.4]歌词"};
    for (size_t i = 0; i < 3; i++) {
        number(&comment, strlen(entries[i]), false);
        add(&comment, entries[i], strlen(entries[i]));
    }
    number(&pic, 3, true);
    number(&pic, 10, true);
    add(&pic, "image/jpeg", 10);
    number(&pic, 0, true);
    for (int i = 0; i < 4; i++) number(&pic, 0, true);
    number(&pic, 4, true);
    add(&pic, "\xff\xd8\xff\xe0", 4);
    add(&flac, "fLaC", 4);
    number(&flac, (4u << 24) | comment.len, true);
    add(&flac, comment.data, comment.len);
    number(&flac, (0x86u << 24) | pic.len, true);
    add(&flac, pic.data, pic.len);
    write_data("piece.flac", flac.data, flac.len);
    music_metadata_t m = {0};
    music_metadata_load(&m, "piece.flac");
    assert(!strcmp(m.title, "FLAC 曲") && !strcmp(m.artist, "作者"));
    assert(m.lyrics_timed && m.lyric_count == 1 && m.lyrics[0].time_ms == 12400);
    check_cover(&m);
    music_metadata_load(&m, "broken.mp3");
    assert(!strcmp(m.title, "broken") && !m.artist && !m.cover_path && !m.lyric_count);
    music_metadata_clear(&m);
    unlink("piece.flac");
}

int main(void)
{
    char dir[] = "/tmp/music-metadata-test-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    test_mp3();
    test_synced_id3();
    test_wav();
    test_flac();
    static const char broken[] = "ID3\004\000\000\000\000\000\012APIC\177\177\177\177\000\000";
    write_data("broken.mp3", broken, sizeof(broken) - 1);
    music_metadata_t m = {0};
    music_metadata_load(&m, "broken.mp3");
    assert(!strcmp(m.title, "broken") && !m.cover_path && !m.lyric_count);
    music_metadata_clear(&m);
    unlink("broken.mp3");
    assert(!chdir("/") && !rmdir(dir));
    return 0;
}
