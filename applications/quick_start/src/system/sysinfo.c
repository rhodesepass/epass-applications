#define _POSIX_C_SOURCE 200809L

#include "sysinfo.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>
#if !EPASS_PLATFORM_F1C && defined(__riscv)
#include <epass_chip.h>
#endif

bool sysinfo_parse_memory_reg(const uint8_t *data, size_t len, unsigned *mb_out)
{
    /* F1C 是 32 位平台, #address-cells = #size-cells = 1, reg 为 (base,size) u32 对 */
    if(!data || len < 8 || len % 8 != 0) return false;
    uint64_t total = 0;
    for(size_t i = 0; i < len; i += 8) {
        const uint8_t *s = data + i + 4;
        total += ((uint32_t)s[0] << 24) | ((uint32_t)s[1] << 16) |
                 ((uint32_t)s[2] << 8) | (uint32_t)s[3];
    }
    if(total == 0) return false;
    *mb_out = (unsigned)(total / (1024 * 1024));
    return true;
}

unsigned sysinfo_round_meminfo_mb(unsigned long memtotal_kb)
{
    unsigned mb = (unsigned)(memtotal_kb / 1024);
    return (mb + 7) / 8 * 8;
}

bool sysinfo_parse_cma_mb(const char *meminfo, unsigned *mb_out)
{
    if(!meminfo) return false;
    for(const char *p = meminfo; p; p = strchr(p, '\n')) {
        if(p[0] == '\n') p++;
        unsigned long kb = 0;
        if(sscanf(p, "CmaTotal: %lu kB", &kb) == 1) {
            *mb_out = (unsigned)(kb / 1024);
            return true;
        }
    }
    return false;
}

bool sysinfo_mem_is_expected(unsigned mb)
{
    return mb == 64;
}

bool sysinfo_dma_is_expected(unsigned cma_mb, bool iommu)
{
    return EPASS_PLATFORM_F1C ? cma_mb == 32 : cma_mb > 0 || iommu;
}

sysinfo_boot_t sysinfo_parse_boot_source(const char *cmdline)
{
    if(!cmdline) return SYSINFO_BOOT_UNKNOWN;
    if(strstr(cmdline, "root=/dev/mmcblk")) return SYSINFO_BOOT_SD;
    if(strstr(cmdline, "root=ubi") || strstr(cmdline, "ubi.mtd") ||
       strstr(cmdline, "root=/dev/mtdblock"))
        return SYSINFO_BOOT_NAND;
    return SYSINFO_BOOT_UNKNOWN;
}

bool sysinfo_format_sid(const uint8_t *raw, size_t len, char *out, size_t size)
{
    if(!raw || len < 16 || !out || size < 33) return false;
    uint32_t w[4];
    for(int i = 0; i < 4; ++i) {
        const uint8_t *b = raw + i * 4;
        w[i] = (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
               ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    }
    if(!(w[0] | w[1] | w[2] | w[3]) ||
       (w[0] & w[1] & w[2] & w[3]) == UINT32_MAX)
        return false;
    snprintf(out, size, "%08x%08x%08x%08x", w[0], w[1], w[2], w[3]);
    return true;
}

bool sysinfo_parse_bootinfo_key(const char *data, size_t len, const char *key,
                                char *out, size_t size)
{
    if(!data || !key || !key[0] || !out || size < 2) return false;
    size_t klen = strlen(key);
    size_t pos = 0;
    while(pos < len && data[pos] != '\0') {
        size_t eol = pos;
        while(eol < len && data[eol] != '\0' && data[eol] != '\n')
            ++eol;
        size_t line_len = eol - pos;
        if(line_len > 0 && data[pos + line_len - 1] == '\r')
            --line_len;
        if(line_len > klen + 1 &&
           memcmp(data + pos, key, klen) == 0 &&
           data[pos + klen] == '=') {
            size_t vlen = line_len - (klen + 1);
            if(vlen >= size) vlen = size - 1;
            memcpy(out, data + pos + klen + 1, vlen);
            out[vlen] = '\0';
            return out[0] != '\0';
        }
        pos = (eol < len && data[eol] == '\n') ? eol + 1 : eol;
    }
    return false;
}

bool sysinfo_read_model(char *buf, size_t size)
{
    FILE *fp = fopen("/proc/device-tree/model", "r");
    if(!fp) return false;
    size_t n = fread(buf, 1, size - 1, fp);
    fclose(fp);
    if(n == 0) return false;
    buf[n] = '\0';
    return true;
}

bool sysinfo_read_chip(char *buf, size_t size)
{
#if !EPASS_PLATFORM_F1C && defined(__riscv)
    return epass_read_chip(buf, size);
#else
    (void)buf;
    (void)size;
    return false;
#endif
}

bool sysinfo_read_sid(char *buf, size_t size)
{
    FILE *fp = fopen("/sys/bus/nvmem/devices/sunxi-sid0/nvmem", "rb");
    if(!fp) return false;
    uint8_t raw[16];
    size_t n = fread(raw, 1, sizeof(raw), fp);
    fclose(fp);
    return sysinfo_format_sid(raw, n, buf, size);
}

bool sysinfo_read_platform(char *buf, size_t size)
{
    if(!buf || size < 2) return false;
    FILE *fp = fopen("/proc/device-tree/chosen/srgn,bootinfo", "rb");
    if(fp) {
        char raw[768];
        size_t n = fread(raw, 1, sizeof(raw), fp);
        fclose(fp);
        if(sysinfo_parse_bootinfo_key(raw, n, "platform", buf, size))
            return true;
    }
    fp = fopen("/proc/device-tree/srgn,platform", "rb");
    if(!fp) return false;
    size_t n = fread(buf, 1, size - 1, fp);
    fclose(fp);
    if(n == 0) return false;
    buf[n] = '\0';
    size_t len = strlen(buf);
    while(len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
        buf[--len] = '\0';
    return len > 0;
}

bool sysinfo_read_kernel(char *buf, size_t size)
{
    if(!buf || size < 2) return false;
    struct utsname u;
    if(uname(&u) != 0 || !u.release[0]) return false;
    snprintf(buf, size, "%s", u.release);
    return true;
}

static bool read_memory_reg_file(const char *path, unsigned *mb_out)
{
    FILE *fp = fopen(path, "r");
    if(!fp) return false;
    uint8_t raw[64];
    size_t n = fread(raw, 1, sizeof(raw), fp);
    fclose(fp);
    return sysinfo_parse_memory_reg(raw, n, mb_out);
}

bool sysinfo_read_memory_mb(unsigned *mb_out)
{
    if(read_memory_reg_file("/proc/device-tree/memory/reg", mb_out)) return true;
    /* d1s 的节点名带地址，procfs 是 memory@40000000 而不是 memory */
    DIR *dir = opendir("/proc/device-tree");
    if(dir) {
        struct dirent *ent;
        while((ent = readdir(dir))) {
            if(strncmp(ent->d_name, "memory@", 7) != 0) continue;
            char path[288];
            snprintf(path, sizeof(path), "/proc/device-tree/%s/reg", ent->d_name);
            if(read_memory_reg_file(path, mb_out)) {
                closedir(dir);
                return true;
            }
        }
        closedir(dir);
    }
    FILE *fp = fopen("/proc/meminfo", "r");
    if(!fp) return false;
    char line[128];
    unsigned long kb = 0;
    while(fgets(line, sizeof(line), fp)) {
        if(sscanf(line, "MemTotal: %lu kB", &kb) == 1) break;
    }
    fclose(fp);
    if(kb == 0) return false;
    *mb_out = sysinfo_round_meminfo_mb(kb);
    return true;
}

bool sysinfo_read_cma_mb(unsigned *mb_out)
{
    FILE *fp = fopen("/proc/meminfo", "r");
    if(!fp) return false;
    char line[128];
    unsigned mb = 0;
    while(fgets(line, sizeof(line), fp)) {
        if(sysinfo_parse_cma_mb(line, &mb)) break;
    }
    bool ok = !ferror(fp);
    fclose(fp);
    if(ok) *mb_out = mb;
    return ok;
}

bool sysinfo_display_uses_iommu(void)
{
#if EPASS_PLATFORM_F1C
    return false;
#else
    FILE *fp = fopen("/sys/bus/platform/devices/5100000.mixer/iommu_group/type", "r");
    if(!fp) return false;
    char type[16];
    bool translated = fscanf(fp, "%15s", type) == 1 &&
        (!strcmp(type, "DMA") || !strcmp(type, "DMA-FQ"));
    fclose(fp);
    return translated;
#endif
}

sysinfo_boot_t sysinfo_read_boot_source(void)
{
    FILE *fp = fopen("/proc/cmdline", "r");
    if(!fp) return SYSINFO_BOOT_UNKNOWN;
    char line[1024];
    size_t n = fread(line, 1, sizeof(line) - 1, fp);
    fclose(fp);
    line[n] = '\0';
    return sysinfo_parse_boot_source(line);
}
