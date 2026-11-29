#define _POSIX_C_SOURCE 200809L
#include "player/media_compat.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct blob {
    uint8_t *data;
    size_t len;
    size_t cap;
};

static void blob_put(struct blob *b, const void *p, size_t n)
{
    if (b->len + n > b->cap) {
        b->cap = b->cap ? b->cap * 2 : 64;
        while (b->len + n > b->cap)
            b->cap *= 2;
        b->data = realloc(b->data, b->cap);
        assert(b->data);
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

static void blob_u32(struct blob *b, uint32_t v)
{
    uint8_t p[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16),
                     (uint8_t)(v >> 8), (uint8_t)v };
    blob_put(b, p, 4);
}

static size_t box_begin(struct blob *b, const char *type)
{
    size_t at = b->len;
    blob_u32(b, 0);
    blob_put(b, type, 4);
    return at;
}

static void box_end(struct blob *b, size_t at)
{
    uint32_t size = (uint32_t)(b->len - at);
    b->data[at] = (uint8_t)(size >> 24);
    b->data[at + 1] = (uint8_t)(size >> 16);
    b->data[at + 2] = (uint8_t)(size >> 8);
    b->data[at + 3] = (uint8_t)size;
}

static void add_trak(struct blob *b, const char *handler, const uint8_t *fcc)
{
    size_t trak = box_begin(b, "trak");
    size_t mdia = box_begin(b, "mdia");
    size_t hdlr = box_begin(b, "hdlr");
    blob_u32(b, 0);
    blob_u32(b, 0);
    blob_put(b, handler, 4);
    box_end(b, hdlr);
    size_t minf = box_begin(b, "minf");
    size_t stbl = box_begin(b, "stbl");
    size_t stsd = box_begin(b, "stsd");
    blob_u32(b, 0);
    blob_u32(b, 1);
    blob_u32(b, 16);
    blob_put(b, fcc, 4);
    box_end(b, stsd);
    box_end(b, stbl);
    box_end(b, minf);
    box_end(b, mdia);
    box_end(b, trak);
}

static char *write_temp(const struct blob *b)
{
    char path[] = "/tmp/vp-media-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    assert(write(fd, b->data, b->len) == (ssize_t)b->len);
    close(fd);
    return strdup(path);
}

static void reason_of(const struct blob *b, char *zh, char *en)
{
    char *path = write_temp(b);
    media_incompatible_reason(path, zh, 96, en, 96);
    unlink(path);
    free(path);
}

static struct blob mp4_with(const uint8_t *fcc, int leading_mdat)
{
    struct blob b = { 0 };
    size_t moov;
    if (leading_mdat) {
        size_t mdat = box_begin(&b, "mdat");
        blob_put(&b, "junk-sample", 11);
        box_end(&b, mdat);
    }
    moov = box_begin(&b, "moov");
    add_trak(&b, "vide", fcc);
    box_end(&b, moov);
    return b;
}

int main(void)
{
    char zh[96], en[96], notice[512];
    struct blob b;
    const uint8_t vp09[4] = { 'v', 'p', '0', '9' };
    const uint8_t avc1[4] = { 'a', 'v', 'c', '1' };
    const uint8_t hvc1[4] = { 'h', 'v', 'c', '1' };
    const uint8_t bad[4] = { 1, 2, 3, 4 };
    const uint8_t mp4a[4] = { 'm', 'p', '4', 'a' };

    b = mp4_with(vp09, 1);
    reason_of(&b, zh, en);
    assert(strcmp(zh, "视频编码 VP9") == 0);
    assert(strcmp(en, "video codec VP9") == 0);
    free(b.data);

    b = mp4_with(avc1, 0);
    reason_of(&b, zh, en);
    assert(strcmp(zh, "视频编码 H.264，码流参数不受支持") == 0);
    free(b.data);

    b = mp4_with(hvc1, 0);
    reason_of(&b, zh, en);
#if SRGNVDEC_HAVE_H265
    assert(strcmp(zh, "视频编码 H.265，码流参数不受支持") == 0);
#else
    assert(strcmp(zh, "视频编码 H.265") == 0);
    assert(strcmp(en, "video codec H.265") == 0);
#endif
    free(b.data);

    b = mp4_with(bad, 0);
    reason_of(&b, zh, en);
    assert(strcmp(zh, "未知视频编码") == 0);
    free(b.data);

    memset(&b, 0, sizeof(b));
    {
        size_t moov = box_begin(&b, "moov");
        add_trak(&b, "soun", mp4a);
        box_end(&b, moov);
    }
    reason_of(&b, zh, en);
    assert(strcmp(zh, "没有视频轨") == 0);
    free(b.data);

    memset(&b, 0, sizeof(b));
    blob_put(&b, "not a media file", 16);
    reason_of(&b, zh, en);
    assert(strcmp(zh, "不是 MP4") == 0);
    free(b.data);

    memset(&b, 0, sizeof(b));
    {
        size_t moov = box_begin(&b, "moov");
        blob_u32(&b, 0x00ffffff);
        blob_put(&b, "trak", 4);
        box_end(&b, moov);
    }
    reason_of(&b, zh, en);
    assert(strcmp(zh, "文件损坏") == 0);
    free(b.data);

    media_incompatible_reason("/no/such/video-player-file.mp4", zh, 96, en, 96);
    assert(strcmp(zh, "文件不存在") == 0);

    media_format_notice("视频编码 VP9", "video codec VP9", true,
                        notice, sizeof(notice));
    assert(strstr(notice, "媒体不兼容：视频编码 VP9"));
    assert(strstr(notice, "支持的视频编码："));
    assert(strstr(notice, "H.264"));
    assert(strstr(notice, "支持的音频编码："));
#if SRGNVDEC_HAVE_AAC
    assert(strstr(notice, "AAC-LC"));
#else
    assert(strstr(notice, "无"));
#endif
#if SRGNVDEC_HAVE_H265
    assert(strstr(notice, "H.265"));
#else
    assert(strstr(notice, "H.265") == NULL);
#endif
    assert(strstr(notice, "轻触或长按退出"));

    media_format_notice("视频编码 VP9", "video codec VP9", false,
                        notice, sizeof(notice));
    assert(strstr(notice, "incompatible: video codec VP9"));
    assert(strstr(notice, "tap or hold to exit"));

    puts("media compat: PASS");
    return 0;
}
