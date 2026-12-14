#pragma once

#include <stdbool.h>
#include <stddef.h>

enum {
    REPORT_MODEL,
#if !EPASS_PLATFORM_F1C
    REPORT_CHIP,
    REPORT_SID,
    REPORT_PLATFORM,
#else
    REPORT_SCREEN,
#endif
    REPORT_KERNEL, REPORT_BOOT, REPORT_MEMORY, REPORT_NAND, REPORT_SD, REPORT_ROWS
};
typedef enum { REPORT_NORMAL, REPORT_OK, REPORT_WARN, REPORT_MUTED } report_status_t;

typedef struct {
    const char *caption;
    char value[96];
    report_status_t status;
} report_row_t;

typedef struct {
    report_row_t rows[REPORT_ROWS];
    bool warning, nand_warning, mem_iommu_warn;
    char nand_detail[88];
} device_report_t;

#define NAND_BAD_BLOCK_NOTE "NAND坏块数量依靠OOB内部标记判断，不准。仅供参考。"
#define REPORT_PASSED "环境检测通过"
#define REPORT_WARNING "环境检查和预期不一致，程序可能无法正常运行。"

report_status_t device_report_format_memory_d1s(unsigned mb, bool iommu,
                                                char *out, size_t size,
                                                bool *iommu_only_warn);
report_status_t device_report_format_nand_d1s(bool nand_present, const char *nand_name,
                                              bool ubi_ok, int ubi_bad, int ubi_reserved,
                                              char *out, size_t size);
void device_report_read(device_report_t *report, int width, int height);
