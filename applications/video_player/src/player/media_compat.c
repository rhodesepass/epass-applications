#include "media_compat.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef SRGNVDEC_HAVE_H265
#define SRGNVDEC_HAVE_H265 0
#endif
#ifndef SRGNVDEC_HAVE_AAC
#define SRGNVDEC_HAVE_AAC 0
#endif

#define FOURCC(a, b, c, d) \
    (((uint32_t)(unsigned char)(a) << 24) | ((uint32_t)(unsigned char)(b) << 16) | \
     ((uint32_t)(unsigned char)(c) << 8) | (uint32_t)(unsigned char)(d))

#define BOX_MOOV FOURCC('m', 'o', 'o', 'v')
#define BOX_TRAK FOURCC('t', 'r', 'a', 'k')
#define BOX_MDIA FOURCC('m', 'd', 'i', 'a')
#define BOX_MINF FOURCC('m', 'i', 'n', 'f')
#define BOX_STBL FOURCC('s', 't', 'b', 'l')
#define BOX_HDLR FOURCC('h', 'd', 'l', 'r')
#define BOX_STSD FOURCC('s', 't', 's', 'd')
#define HDLR_VIDE FOURCC('v', 'i', 'd', 'e')

struct probe {
    int boxes;
    bool saw_moov;
    bool in_trak;
    bool saw_vide;
    bool pending_bad;
    bool video_bad;
    uint32_t handler;
    char pending[5];
    char video[5];
};

static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint64_t rd64(const uint8_t *p)
{
    return ((uint64_t)rd32(p) << 32) | rd32(p + 4);
}

static int read_full(int fd, void *buf, size_t len)
{
    uint8_t *p = buf;

    while (len) {
        ssize_t n = read(fd, p, len);
        if (n <= 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int fourcc_text(const uint8_t *p, char out[5])
{
    char tmp[5];
    int i;

    for (i = 0; i < 4; i++) {
        if (p[i] < 0x20 || p[i] > 0x7e)
            return -1;
        tmp[i] = (char)p[i];
    }
    tmp[4] = '\0';
    memcpy(out, tmp, sizeof(tmp));
    return 0;
}

static const char *codec_name(const char *fcc)
{
    if (!strcmp(fcc, "avc1") || !strcmp(fcc, "avc3"))
        return "H.264";
    if (!strcmp(fcc, "hvc1") || !strcmp(fcc, "hev1"))
        return "H.265";
    if (!strcmp(fcc, "vp08"))
        return "VP8";
    if (!strcmp(fcc, "vp09"))
        return "VP9";
    if (!strcmp(fcc, "av01"))
        return "AV1";
    if (!strcmp(fcc, "mp4v"))
        return "MPEG-4";
    return NULL;
}

static int codec_supported(const char *fcc)
{
    if (!strcmp(fcc, "avc1") || !strcmp(fcc, "avc3"))
        return 1;
#if SRGNVDEC_HAVE_H265
    if (!strcmp(fcc, "hvc1") || !strcmp(fcc, "hev1"))
        return 1;
#endif
    return 0;
}

static int is_container(uint32_t type)
{
    return type == BOX_MOOV || type == BOX_TRAK || type == BOX_MDIA ||
           type == BOX_MINF || type == BOX_STBL;
}

static int walk(int fd, uint64_t end, int depth, struct probe *pr)
{
    uint64_t pos;

    off_t cur;

    if (depth > 8)
        return -1;
    cur = lseek(fd, 0, SEEK_CUR);
    if (cur < 0)
        return -1;
    pos = (uint64_t)cur;
    while (pos < end && end - pos >= 8) {
        uint8_t hdr[16];
        uint64_t size, payload, next;
        uint32_t type;
        unsigned header;

        if (++pr->boxes > 4096)
            return -1;
        if (lseek(fd, (off_t)pos, SEEK_SET) < 0 || read_full(fd, hdr, 8) < 0)
            return -1;
        size = rd32(hdr);
        type = rd32(hdr + 4);
        if (size == 1) {
            if (read_full(fd, hdr + 8, 8) < 0)
                return -1;
            size = rd64(hdr + 8);
            header = 16;
        } else if (size == 0) {
            size = end - pos;
            header = 8;
        } else {
            header = 8;
        }
        if (size < header || size > end - pos)
            return -1;
        payload = pos + header;
        next = pos + size;

        if (type == BOX_MOOV)
            pr->saw_moov = true;
        if (type == BOX_TRAK) {
            int save_in = pr->in_trak;
            bool save_bad = pr->pending_bad;
            uint32_t save_handler = pr->handler;
            char save_pending[5];

            memcpy(save_pending, pr->pending, sizeof(save_pending));
            pr->in_trak = true;
            pr->pending_bad = false;
            pr->handler = 0;
            pr->pending[0] = '\0';
            if (lseek(fd, (off_t)payload, SEEK_SET) < 0 ||
                walk(fd, next, depth + 1, pr) < 0)
                return -1;
            if (pr->handler == HDLR_VIDE) {
                pr->saw_vide = true;
                if (!pr->video[0] && !pr->video_bad) {
                    if (pr->pending[0])
                        memcpy(pr->video, pr->pending, sizeof(pr->video));
                    else if (pr->pending_bad)
                        pr->video_bad = true;
                }
            }
            pr->in_trak = save_in;
            pr->pending_bad = save_bad;
            pr->handler = save_handler;
            memcpy(pr->pending, save_pending, sizeof(pr->pending));
        } else if (is_container(type)) {
            if (lseek(fd, (off_t)payload, SEEK_SET) < 0 ||
                walk(fd, next, depth + 1, pr) < 0)
                return -1;
        } else if (type == BOX_HDLR && pr->in_trak && next - payload >= 12) {
            uint8_t body[12];

            if (lseek(fd, (off_t)payload, SEEK_SET) < 0 ||
                read_full(fd, body, sizeof(body)) < 0)
                return -1;
            pr->handler = rd32(body + 8);
        } else if (type == BOX_STSD && pr->in_trak && !pr->pending[0] &&
                   !pr->pending_bad && next - payload >= 16) {
            uint8_t body[16];

            if (lseek(fd, (off_t)payload, SEEK_SET) < 0 ||
                read_full(fd, body, sizeof(body)) < 0)
                return -1;
            if (rd32(body + 4) >= 1 && fourcc_text(body + 12, pr->pending) < 0)
                pr->pending_bad = true;
        }
        pos = next;
    }
    return 0;
}

static void set_pair(char *zh, size_t zh_len, char *en, size_t en_len,
                     const char *z, const char *e)
{
    snprintf(zh, zh_len, "%s", z);
    snprintf(en, en_len, "%s", e);
}

static void codec_reason(const char *fcc, char *zh, size_t zh_len,
                         char *en, size_t en_len)
{
    const char *name = codec_name(fcc);
    const char *shown = name ? name : fcc;

    if (fcc[0] == '\0') {
        set_pair(zh, zh_len, en, en_len, "未知视频编码", "unknown video codec");
        return;
    }
    if (codec_supported(fcc)) {
        snprintf(zh, zh_len, "视频编码 %s，码流参数不受支持", shown);
        snprintf(en, en_len, "%s bitstream not supported", shown);
    } else {
        snprintf(zh, zh_len, "视频编码 %s", shown);
        snprintf(en, en_len, "video codec %s", shown);
    }
}

static const char *supported_video(bool cn)
{
#if SRGNVDEC_HAVE_H265
    return cn ? "H.264、H.265" : "H.264, H.265";
#else
    (void)cn;
    return "H.264";
#endif
}

static const char *supported_audio(bool cn)
{
#if SRGNVDEC_HAVE_AAC
    (void)cn;
    return "AAC-LC";
#else
    return cn ? "无" : "none";
#endif
}

void media_incompatible_reason(const char *path, char *zh, size_t zh_len,
                               char *en, size_t en_len)
{
    struct probe pr;
    struct stat st;
    int fd, rc;

    if (!zh || !en || zh_len == 0 || en_len == 0)
        return;
    zh[0] = '\0';
    en[0] = '\0';
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT)
            set_pair(zh, zh_len, en, en_len, "文件不存在", "file not found");
        else
            set_pair(zh, zh_len, en, en_len, "无法打开文件", "cannot open file");
        return;
    }
    if (fstat(fd, &st) < 0 || st.st_size <= 0) {
        close(fd);
        set_pair(zh, zh_len, en, en_len, "不是 MP4", "not an MP4");
        return;
    }
    memset(&pr, 0, sizeof(pr));
    if (lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        set_pair(zh, zh_len, en, en_len, "无法打开文件", "cannot open file");
        return;
    }
    rc = walk(fd, (uint64_t)st.st_size, 0, &pr);
    close(fd);
    if (pr.video[0])
        codec_reason(pr.video, zh, zh_len, en, en_len);
    else if (pr.video_bad)
        set_pair(zh, zh_len, en, en_len, "未知视频编码", "unknown video codec");
    else if (!pr.saw_moov)
        set_pair(zh, zh_len, en, en_len, "不是 MP4", "not an MP4");
    else if (rc < 0)
        set_pair(zh, zh_len, en, en_len, "文件损坏", "file is damaged");
    else if (pr.saw_vide)
        set_pair(zh, zh_len, en, en_len, "视频轨损坏", "video track is damaged");
    else
        set_pair(zh, zh_len, en, en_len, "没有视频轨", "no video track");
}

void media_format_notice(const char *reason_zh, const char *reason_en,
                         bool cn, char *out, size_t out_len)
{
    const char *reason = cn ? reason_zh : reason_en;
    const char *hint = cn ? "轻触或长按退出" : "tap or hold to exit";

    if (!reason || !reason[0])
        reason = cn ? "无法播放" : "cannot play";
    if (cn) {
        snprintf(out, out_len,
                 "媒体不兼容：%s\n\n支持的视频编码：%s\n支持的音频编码：%s\n\n%s",
                 reason, supported_video(true), supported_audio(true), hint);
    } else {
        snprintf(out, out_len,
                 "incompatible: %s\n\nvideo: %s\naudio: %s\n\n%s",
                 reason, supported_video(false), supported_audio(false), hint);
    }
}
