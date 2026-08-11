#define _POSIX_C_SOURCE 200809L

#include "logo_patch.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <mtd/mtd-user.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define LOGO_MAX_SLOTS 8
#define LOGO_MAX_MTD_SIZE (16u * 1024 * 1024)
#define LOGO_GZIP_MAX (256u * 1024)
#define FIT_MAX_DEPTH 16

typedef struct {
    size_t data_off; /* 在 mtd 镜像中的字节偏移 */
    size_t data_len; /* 槽位长度 */
    char   node[64];
} logo_slot_t;

static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void set_err(char *error, size_t size, const char *fmt, ...)
{
    char text[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (error != NULL && size > 0U) {
        snprintf(error, size, "%s", text);
    }
}

/* ---- FIT 解析：找 /images/logo-* 节点的 data 属性 ---- */
static int fit_parse_logo_slots(const uint8_t *buf, size_t size,
                                logo_slot_t *slots, int max_slots)
{
    uint32_t off_struct, off_strings;
    size_t pos;
    char stack[FIT_MAX_DEPTH][64];
    int sp = 0;
    int n = 0;

    if (size < 40U) return -1;
    if (rd32(buf) != 0xd00dfeedU) return -1;
    off_struct = rd32(buf + 8);
    off_strings = rd32(buf + 12);
    if (off_struct >= size || off_strings >= size) return -1;

    pos = off_struct;
    while (pos + 4U <= size) {
        uint32_t tok = rd32(buf + pos);
        pos += 4U;
        if (tok == 1U) { /* FDT_BEGIN_NODE */
            size_t nl = strnlen((const char *)(buf + pos), size - pos);
            if (sp < FIT_MAX_DEPTH) {
                snprintf(stack[sp], sizeof(stack[sp]), "%s",
                         (const char *)(buf + pos));
                ++sp;
            }
            pos = (pos + nl + 1U + 3U) & ~3U;
        } else if (tok == 2U) { /* FDT_END_NODE */
            if (sp > 0) --sp;
        } else if (tok == 3U) { /* FDT_PROP */
            uint32_t plen = rd32(buf + pos);
            uint32_t nameoff = rd32(buf + pos + 4U);
            const char *pname;
            pos += 8U;
            if (nameoff >= size) return n;
            pname = (const char *)(buf + off_strings + nameoff);
            if (sp >= 2 && strcmp(stack[sp - 2], "images") == 0 &&
                strncmp(stack[sp - 1], "logo-", 5) == 0 &&
                strcmp(pname, "data") == 0) {
                if (n < max_slots) {
                    slots[n].data_off = pos;
                    slots[n].data_len = plen;
                    snprintf(slots[n].node, sizeof(slots[n].node), "%s",
                             stack[sp - 1]);
                    ++n;
                }
            }
            pos = (pos + plen + 3U) & ~3U;
        } else if (tok == 4U) { /* FDT_NOP */
            continue;
        } else if (tok == 9U) { /* FDT_END */
            break;
        } else {
            return n;
        }
    }
    return n;
}

/* ---- 找 label 为 "boot" 的 MTD 分区 ---- */
static int find_mtd_by_label(const char *label, char *path, size_t path_size)
{
    DIR *dir = opendir("/sys/class/mtd");
    struct dirent *ent;
    if (dir == NULL) return -1;
    while ((ent = readdir(dir)) != NULL) {
        char name_path[512];
        char name[64];
        FILE *fp;
        size_t len;
        const char *suffix;
        if (strncmp(ent->d_name, "mtd", 3) != 0) continue;
        suffix = ent->d_name + 3;
        if (*suffix == '\0') continue;
        while (*suffix >= '0' && *suffix <= '9') ++suffix;
        if (*suffix != '\0') continue;
        snprintf(name_path, sizeof(name_path), "/sys/class/mtd/%s/name",
                 ent->d_name);
        fp = fopen(name_path, "r");
        if (fp == NULL) continue;
        len = fread(name, 1, sizeof(name) - 1U, fp);
        fclose(fp);
        while (len > 0U && (name[len - 1U] == '\n' || name[len - 1U] == '\r'))
            --len;
        name[len] = '\0';
        if (strcmp(name, label) == 0) {
            snprintf(path, path_size, "/dev/%s", ent->d_name);
            closedir(dir);
            return 0;
        }
    }
    closedir(dir);
    return -1;
}

/* ---- 图片 -> 360x640 RGB565（等比缩放 + 黑边）---- */
static int image_to_rgb565(const char *path, uint8_t *out, size_t out_size,
                           char *error, size_t error_size)
{
    int w, h, n;
    unsigned char *px;
    uint8_t *canvas;
    float scale;
    int nw, nh, ox, oy;
    int x, y;

    if (out_size < LOGO_PATCH_RAW_SIZE) {
        set_err(error, error_size, "输出缓冲不足");
        return -1;
    }
    px = stbi_load(path, &w, &h, &n, 4);
    if (px == NULL) {
        set_err(error, error_size, "无法解码图片: %s", path);
        return -1;
    }
    scale = (float)LOGO_PATCH_IMAGE_W / (float)w;
    if ((float)LOGO_PATCH_IMAGE_H / (float)h < scale)
        scale = (float)LOGO_PATCH_IMAGE_H / (float)h;
    nw = (int)(w * scale + 0.5f);
    nh = (int)(h * scale + 0.5f);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    ox = (LOGO_PATCH_IMAGE_W - nw) / 2;
    oy = (LOGO_PATCH_IMAGE_H - nh) / 2;

    canvas = calloc(LOGO_PATCH_RAW_SIZE, 1);
    if (canvas == NULL) {
        stbi_image_free(px);
        set_err(error, error_size, "内存不足");
        return -1;
    }
    for (y = 0; y < nh; ++y) {
        int sy = (int)((float)y / scale);
        if (sy >= h) sy = h - 1;
        for (x = 0; x < nw; ++x) {
            int sx = (int)((float)x / scale);
            const unsigned char *s;
            uint16_t rgb;
            size_t di;
            if (sx >= w) sx = w - 1;
            s = px + ((size_t)sy * w + sx) * 4;
            rgb = (uint16_t)(((s[0] >> 3) << 11) | ((s[1] >> 2) << 5) |
                             (s[2] >> 3));
            di = ((size_t)(oy + y) * LOGO_PATCH_IMAGE_W + (ox + x)) * 2;
            canvas[di] = (uint8_t)(rgb & 0xff);
            canvas[di + 1U] = (uint8_t)(rgb >> 8);
        }
    }
    stbi_image_free(px);
    memcpy(out, canvas, LOGO_PATCH_RAW_SIZE);
    free(canvas);
    return 0;
}

/* ---- gzip（调用 busybox gzip）---- */
static int gzip_buffer(const uint8_t *raw, size_t raw_len,
                       uint8_t *out, size_t cap, size_t *out_len,
                       char *error, size_t error_size)
{
    char tmp_in[] = "/tmp/logo_raw_XXXXXX";
    char cmd[256];
    FILE *fp;
    size_t total = 0;
    int fd = mkstemp(tmp_in);
    if (fd < 0) {
        set_err(error, error_size, "无法创建临时文件");
        return -1;
    }
    if (write(fd, raw, raw_len) != (ssize_t)raw_len) {
        close(fd);
        unlink(tmp_in);
        set_err(error, error_size, "临时文件写入失败");
        return -1;
    }
    close(fd);
    snprintf(cmd, sizeof(cmd), "gzip -c %s", tmp_in);
    fp = popen(cmd, "r");
    if (fp == NULL) {
        unlink(tmp_in);
        set_err(error, error_size, "gzip 不可用");
        return -1;
    }
    while (total < cap) {
        size_t got = fread(out + total, 1, cap - total, fp);
        if (got == 0) break;
        total += got;
    }
    if (pclose(fp) != 0) {
        unlink(tmp_in);
        set_err(error, error_size, "gzip 压缩失败");
        return -1;
    }
    unlink(tmp_in);
    if (total == 0 || total >= cap) {
        set_err(error, error_size, "gzip 输出异常");
        return -1;
    }
    *out_len = total;
    return 0;
}

/* ---- 主流程 ---- */
int logo_patch_apply(const char *image_path, char *error, size_t error_size)
{
    char mtd_path[128];
    int fd;
    struct mtd_info_user mi;
    uint8_t *image = NULL;
    size_t image_size = 0;
    logo_slot_t slots[LOGO_MAX_SLOTS];
    int slot_count;
    uint8_t raw[LOGO_PATCH_RAW_SIZE];
    uint8_t gz[LOGO_GZIP_MAX];
    size_t gz_len = 0;
    size_t min_off = SIZE_MAX, max_off = 0;
    int i;
    int rc = -1;

    if (find_mtd_by_label("boot", mtd_path, sizeof(mtd_path)) != 0) {
        set_err(error, error_size, "未找到 boot 分区 MTD 设备");
        return -1;
    }
    fd = open(mtd_path, O_RDWR);
    if (fd < 0) {
        set_err(error, error_size, "无法打开 %s: %s", mtd_path,
                strerror(errno));
        return -1;
    }
    if (ioctl(fd, MEMGETINFO, &mi) < 0) {
        set_err(error, error_size, "MEMGETINFO 失败: %s", strerror(errno));
        close(fd);
        return -1;
    }
    if (mi.size == 0 || mi.size > LOGO_MAX_MTD_SIZE ||
        mi.erasesize == 0 || mi.writesize == 0) {
        set_err(error, error_size, "boot 分区布局异常");
        close(fd);
        return -1;
    }
    if (mi.size % mi.erasesize != 0) {
        set_err(error, error_size, "boot 分区大小与擦除块不对齐");
        close(fd);
        return -1;
    }
    image_size = mi.size;
    image = malloc(image_size);
    if (image == NULL) {
        set_err(error, error_size, "内存不足");
        close(fd);
        return -1;
    }
    if (read(fd, image, image_size) != (ssize_t)image_size) {
        set_err(error, error_size, "读取 boot 分区失败: %s", strerror(errno));
        goto out;
    }

    slot_count = fit_parse_logo_slots(image, image_size, slots, LOGO_MAX_SLOTS);
    if (slot_count <= 0) {
        if (rd32(image) != 0xd00dfeedU) {
            set_err(error, error_size, "boot 分区不是有效的 FIT 镜像");
        } else {
            set_err(error, error_size, "boot 分区中未找到 logo 节点");
        }
        goto out;
    }

    if (image_to_rgb565(image_path, raw, sizeof(raw), error, error_size) != 0)
        goto out;
    if (gzip_buffer(raw, sizeof(raw), gz, sizeof(gz), &gz_len,
                    error, error_size) != 0)
        goto out;

    /* 只处理 360x640 的三个节点（hsd/boe/laowu），720 节点跳过 */
    for (i = 0; i < slot_count; ++i) {
        const char *nm = slots[i].node;
        int is_360;
        if (strcmp(nm, "logo-hsd") == 0) is_360 = 1;
        else if (strcmp(nm, "logo-boe") == 0) is_360 = 1;
        else if (strcmp(nm, "logo-laowu") == 0) is_360 = 1;
        else is_360 = 0;
        if (!is_360) continue;

        if (slots[i].data_off + slots[i].data_len > image_size) {
            set_err(error, error_size, "logo 槽位越界");
            goto out;
        }
        if (gz_len > slots[i].data_len) {
            set_err(error, error_size,
                    "%s 槽位 %zu 字节，新图压缩后 %zu 字节，超出容量（换更简单的图）",
                    slots[i].node, slots[i].data_len, gz_len);
            goto out;
        }
        /* 等长替换：不足部分补零 */
        memset(image + slots[i].data_off, 0, slots[i].data_len);
        memcpy(image + slots[i].data_off, gz, gz_len);
        if (slots[i].data_off < min_off) min_off = slots[i].data_off;
        if (slots[i].data_off + slots[i].data_len > max_off)
            max_off = slots[i].data_off + slots[i].data_len;
    }
    if (min_off == SIZE_MAX) {
        set_err(error, error_size, "未找到 360x640 的 logo 槽位");
        goto out;
    }

    /* 擦除 + 写回受影响的 eraseblock（read-modify-write） */
    {
        uint32_t es = mi.erasesize;
        uint32_t block = (uint32_t)(min_off / es) * es;
        uint32_t end = ((uint32_t)max_off + es - 1U) / es * es;
        if (end > image_size) end = (uint32_t)image_size;
        while (block < end) {
            struct erase_info_user ei;
            uint32_t chunk;
            ei.start = block;
            ei.length = es;
            if (ioctl(fd, MEMERASE, &ei) < 0) {
                set_err(error, error_size, "擦除 0x%x 失败: %s", block,
                        strerror(errno));
                goto out;
            }
            if (lseek(fd, block, SEEK_SET) < 0) {
                set_err(error, error_size, "lseek 失败");
                goto out;
            }
            for (chunk = 0; chunk < es; chunk += mi.writesize) {
                ssize_t w = write(fd, image + block + chunk, mi.writesize);
                if (w != (ssize_t)mi.writesize) {
                    set_err(error, error_size, "写入 0x%x 失败: %s",
                            block + chunk, strerror(errno));
                    goto out;
                }
            }
            block += es;
        }
    }

    /* 校验：读回 logo 区域比对 */
    {
        int ok = 1;
        if (lseek(fd, 0, SEEK_SET) < 0) ok = 0;
        for (i = 0; i < slot_count && ok; ++i) {
            const char *nm = slots[i].node;
            int is_360 = (strcmp(nm, "logo-hsd") == 0 ||
                          strcmp(nm, "logo-boe") == 0 ||
                          strcmp(nm, "logo-laowu") == 0);
            if (!is_360) continue;
            {
                uint8_t *check = malloc(slots[i].data_len);
                if (check == NULL) { ok = 0; break; }
                if (lseek(fd, (off_t)slots[i].data_off, SEEK_SET) < 0) {
                    free(check);
                    ok = 0;
                    break;
                }
                if (read(fd, check, slots[i].data_len) !=
                    (ssize_t)slots[i].data_len) {
                    free(check);
                    ok = 0;
                    break;
                }
                if (memcmp(check, image + slots[i].data_off,
                           slots[i].data_len) != 0) ok = 0;
                free(check);
            }
        }
        if (!ok) {
            set_err(error, error_size, "写入校验失败，建议重新刷 boot 分区");
            goto out;
        }
    }

    rc = 0;
    set_err(error, error_size, "ok");
out:
    free(image);
    close(fd);
    return rc;
}
