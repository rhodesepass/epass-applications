#include "device_report.h"
#include "storage.h"
#include "sysinfo.h"

#include <stdio.h>
#include <string.h>

void device_report_read(device_report_t *r, int width, int height)
{
    *r = (device_report_t){.rows = {
        [REPORT_MODEL] = {.caption = "设备版本"}, [REPORT_SCREEN] = {.caption = "机种类型"},
        [REPORT_BOOT] = {.caption = "启动方式"}, [REPORT_MEMORY] = {.caption = "实际内存"},
        [REPORT_NAND] = {.caption = "NAND"}, [REPORT_SD] = {.caption = "SD 卡"}
    }};
    report_row_t *row = &r->rows[REPORT_MODEL];
    if(!sysinfo_read_model(row->value, sizeof(row->value))) {
        strcpy(row->value, "读取失败   WARNING");
        row->status = REPORT_WARN;
    }
#if !EPASS_PLATFORM_F1C
    row = &r->rows[REPORT_CHIP];
    row->caption = "芯片型号：";
    if(!sysinfo_read_chip(row->value, sizeof(row->value))) {
        strcpy(row->value, "读取失败");
        row->status = REPORT_MUTED;
    }
#endif
    row = &r->rows[REPORT_SCREEN];
    if((width == 360 && height == 640) || (width == 720 && height == 1280))
        snprintf(row->value, sizeof(row->value), "%dp (%dx%d)", width, width, height);
    else {
        snprintf(row->value, sizeof(row->value), "%dx%d   WARNING", width, height);
        row->status = REPORT_WARN;
    }
    row = &r->rows[REPORT_BOOT];
    switch(sysinfo_read_boot_source()) {
    case SYSINFO_BOOT_NAND: strcpy(row->value, "NAND"); break;
    case SYSINFO_BOOT_SD: strcpy(row->value, "SD 卡"); break;
    default: strcpy(row->value, "未知   WARNING"); row->status = REPORT_WARN; break;
    }
    row = &r->rows[REPORT_MEMORY];
    unsigned mb, cma_mb;
    if(sysinfo_read_memory_mb(&mb)) {
        bool ok = sysinfo_mem_is_expected(mb);
        if(sysinfo_read_cma_mb(&cma_mb)) {
            bool iommu = sysinfo_display_uses_iommu();
            ok = ok && sysinfo_dma_is_expected(cma_mb, iommu);
            const char *iommu_status = "";
            if(!EPASS_PLATFORM_F1C)
                iommu_status = iommu ? " / IOMMU 已启用" : " / IOMMU 未启用";
            snprintf(row->value, sizeof(row->value), "%u MB / CMA %u MB%s   %s",
                     mb, cma_mb, iommu_status, ok ? "OK" : "WARNING");
        } else {
            snprintf(row->value, sizeof(row->value), "%u MB / CMA 读取失败   WARNING", mb);
            ok = false;
        }
        row->status = ok ? REPORT_OK : REPORT_WARN;
    } else {
        strcpy(row->value, "读取失败   WARNING");
        row->status = REPORT_WARN;
    }
    /* SD-only 也是支持的配置，存储状态单独展示。 */
    for(int i = REPORT_MODEL; i <= REPORT_MEMORY; ++i)
        r->warning |= r->rows[i].status == REPORT_WARN;

    storage_info_t st;
    storage_probe(&st);
    row = &r->rows[REPORT_NAND];
    if(st.nand_name[0]) snprintf(row->value, sizeof(row->value), "%s", st.nand_name);
    else if(st.nand_present) strcpy(row->value, "已检出");
    else { strcpy(row->value, "未检出"); row->status = REPORT_WARN; }
    if(st.nand_present) {
        if(st.ubi_ok) {
            snprintf(r->nand_detail, sizeof(r->nand_detail), "已知坏块 %d，还可容纳 %d 块",
                     st.ubi_bad, st.ubi_reserved);
            r->nand_warning = st.ubi_bad > 0 || st.ubi_reserved == 0;
        } else {
            strcpy(r->nand_detail, "UBI 卷信息读取失败");
            r->nand_warning = true;
        }
    }
    row = &r->rows[REPORT_SD];
    if(st.sd_present) storage_format_size(st.sd_bytes, row->value, sizeof(row->value));
    else { strcpy(row->value, "未插入"); row->status = REPORT_MUTED; }
}
