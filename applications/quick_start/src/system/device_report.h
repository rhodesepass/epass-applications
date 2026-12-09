#pragma once

#include <stdbool.h>

enum {
    REPORT_MODEL,
#if !EPASS_PLATFORM_F1C
    REPORT_CHIP,
#endif
    REPORT_SCREEN, REPORT_BOOT, REPORT_MEMORY, REPORT_NAND, REPORT_SD, REPORT_ROWS
};
typedef enum { REPORT_NORMAL, REPORT_OK, REPORT_WARN, REPORT_MUTED } report_status_t;

typedef struct {
    const char *caption;
    char value[96];
    report_status_t status;
} report_row_t;

typedef struct {
    report_row_t rows[REPORT_ROWS];
    bool warning, nand_warning;
    char nand_detail[88];
} device_report_t;

#define NAND_BAD_BLOCK_NOTE "NAND坏块数量依靠OOB内部标记判断，不准。仅供参考。"
#define REPORT_PASSED "环境检测通过"
#define REPORT_WARNING "环境检查和预期不一致，程序可能无法正常运行。"

void device_report_read(device_report_t *report, int width, int height);
