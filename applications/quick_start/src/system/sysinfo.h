#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- 纯解析, 无 IO (单测覆盖) ---- */

/* device-tree memory/reg 原始字节: (base,size) 的 big-endian u32 对, 各对 size 求和 → MB */
bool sysinfo_parse_memory_reg(const uint8_t *data, size_t len, unsigned *mb_out);

/* MemTotal(kB) 向上取整到 8MB 档 (内核保留导致 meminfo 恒小于物理值) */
unsigned sysinfo_round_meminfo_mb(unsigned long memtotal_kb);

/* /proc/meminfo 全文 → CmaTotal 的 MB (CMA 由 dts 精确指定, 不需要取整) */
bool sysinfo_parse_cma_mb(const char *meminfo, unsigned *mb_out);

/* F1C200s 预期 64MB */
bool sysinfo_mem_is_expected(unsigned mb);

bool sysinfo_dma_is_expected(unsigned cma_mb, bool iommu);

typedef enum {
    SYSINFO_BOOT_NAND,
    SYSINFO_BOOT_SD,
    SYSINFO_BOOT_UNKNOWN,
} sysinfo_boot_t;

/* 从内核 cmdline 判断启动介质 (SD 启动 root 在 mmcblk, NAND 在 ubi/mtd) */
sysinfo_boot_t sysinfo_parse_boot_source(const char *cmdline);

/* 16 字节 sunxi-sid efuse 原始数据 → 4 个小端 u32 拼成的 32 位十六进制字符串 */
bool sysinfo_format_sid(const uint8_t *raw, size_t len, char *out, size_t size);

/* 解析 BMC 注入的 /proc/device-tree/chosen/srgn,bootinfo 键值 (如 platform=srgncity) */
bool sysinfo_parse_bootinfo_key(const char *data, size_t len, const char *key,
                                char *out, size_t size);

/* ---- 带 IO 的封装 ---- */

/* /proc/device-tree/model, NUL 结尾 */
bool sysinfo_read_model(char *buf, size_t size);
bool sysinfo_read_chip(char *buf, size_t size);
bool sysinfo_read_sid(char *buf, size_t size);
bool sysinfo_read_platform(char *buf, size_t size);
bool sysinfo_read_kernel(char *buf, size_t size);

/* 物理内存 MB: device-tree memory/reg 或 memory@<addr>/reg 优先, 回退 /proc/meminfo MemTotal */
bool sysinfo_read_memory_mb(unsigned *mb_out);

/* 未配置 CMA 时 /proc/meminfo 可省略 CmaTotal，按 0 MB 处理。 */
bool sysinfo_read_cma_mb(unsigned *mb_out);
bool sysinfo_display_uses_iommu(void);

/* /proc/cmdline → 启动介质 */
sysinfo_boot_t sysinfo_read_boot_source(void);
