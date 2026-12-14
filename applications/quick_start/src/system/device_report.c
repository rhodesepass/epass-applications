#include "device_report.h"
#include "storage.h"
#include "sysinfo.h"

#include <stdio.h>
#include <string.h>

report_status_t device_report_format_memory_d1s(unsigned mb, bool iommu,
                                                char *out, size_t size,
                                                bool *iommu_only_warn)
{
    bool mem_ok = sysinfo_mem_is_expected(mb);
    snprintf(out, size, "%uMB/IOMMU %s", mb, iommu ? "ON" : "OFF");
    if(iommu_only_warn) *iommu_only_warn = mem_ok && !iommu;
    return (mem_ok && iommu) ? REPORT_NORMAL : REPORT_WARN;
}

report_status_t device_report_format_nand_d1s(bool nand_present, const char *nand_name,
                                              bool ubi_ok, int ubi_bad, int ubi_reserved,
                                              char *out, size_t size)
{
    if(!nand_present) {
        snprintf(out, size, "未检出");
        return REPORT_WARN;
    }
    const char *name = (nand_name && nand_name[0]) ? nand_name : "NAND";
    if(!ubi_ok) {
        snprintf(out, size, "%s BB:--", name);
        return REPORT_WARN;
    }
    snprintf(out, size, "%s BB:%d/%d", name, ubi_bad, ubi_bad + ubi_reserved);
    return ubi_reserved > 0 ? REPORT_NORMAL : REPORT_WARN;
}

void device_report_read(device_report_t *r, int width, int height)
{
    *r = (device_report_t){.rows = {
        [REPORT_MODEL] = {.caption = "设备版本"},
#if !EPASS_PLATFORM_F1C
        [REPORT_CHIP] = {.caption = "芯片型号"},
        [REPORT_SID] = {.caption = "SID"},
        [REPORT_PLATFORM] = {.caption = "硬件平台"},
#else
        [REPORT_SCREEN] = {.caption = "机种类型"},
#endif
        [REPORT_BOOT] = {.caption = "启动方式"}, [REPORT_KERNEL] = {.caption = "内核版本"},
        [REPORT_MEMORY] = {.caption = "实际内存"},
        [REPORT_NAND] = {.caption = "NAND"}, [REPORT_SD] = {.caption = "SD 卡"}
    }};
    report_row_t *row = &r->rows[REPORT_MODEL];
    if(!sysinfo_read_model(row->value, sizeof(row->value))) {
#if EPASS_PLATFORM_F1C
        strcpy(row->value, "读取失败   WARNING");
#else
        strcpy(row->value, "读取失败");
#endif
        row->status = REPORT_WARN;
    }
#if !EPASS_PLATFORM_F1C
    (void)width;
    (void)height;
    row = &r->rows[REPORT_CHIP];
    if(!sysinfo_read_chip(row->value, sizeof(row->value))) {
        strcpy(row->value, "读取失败");
        row->status = REPORT_MUTED;
    }
    row = &r->rows[REPORT_SID];
    if(!sysinfo_read_sid(row->value, sizeof(row->value))) {
        strcpy(row->value, "读取失败");
        row->status = REPORT_WARN;
    }
    row = &r->rows[REPORT_PLATFORM];
    if(!sysinfo_read_platform(row->value, sizeof(row->value))) {
        strcpy(row->value, "读取失败");
        row->status = REPORT_WARN;
    }
#else
    row = &r->rows[REPORT_SCREEN];
    if((width == 360 && height == 640) || (width == 720 && height == 1280))
        snprintf(row->value, sizeof(row->value), "%dp (%dx%d)", width, width, height);
    else {
        snprintf(row->value, sizeof(row->value), "%dx%d   WARNING", width, height);
        row->status = REPORT_WARN;
    }
#endif
    row = &r->rows[REPORT_KERNEL];
    if(!sysinfo_read_kernel(row->value, sizeof(row->value))) {
        strcpy(row->value, "读取失败");
        row->status = REPORT_MUTED;
    }
    row = &r->rows[REPORT_BOOT];
    switch(sysinfo_read_boot_source()) {
    case SYSINFO_BOOT_NAND: strcpy(row->value, "NAND"); break;
    case SYSINFO_BOOT_SD: strcpy(row->value, "SD 卡"); break;
    default:
#if EPASS_PLATFORM_F1C
        strcpy(row->value, "未知   WARNING");
#else
        strcpy(row->value, "未知");
#endif
        row->status = REPORT_WARN;
        break;
    }
    row = &r->rows[REPORT_MEMORY];
    unsigned mb;
    if(sysinfo_read_memory_mb(&mb)) {
#if !EPASS_PLATFORM_F1C
        row->status = device_report_format_memory_d1s(
            mb, sysinfo_display_uses_iommu(), row->value, sizeof(row->value),
            &r->mem_iommu_warn);
#else
        unsigned cma_mb;
        bool ok = sysinfo_mem_is_expected(mb);
        if(sysinfo_read_cma_mb(&cma_mb)) {
            ok = ok && sysinfo_dma_is_expected(cma_mb, false);
            snprintf(row->value, sizeof(row->value), "%u MB / CMA %u MB   %s",
                     mb, cma_mb, ok ? "OK" : "WARNING");
        } else {
            snprintf(row->value, sizeof(row->value), "%u MB / CMA 读取失败   WARNING", mb);
            ok = false;
        }
        row->status = ok ? REPORT_OK : REPORT_WARN;
#endif
    } else {
#if EPASS_PLATFORM_F1C
        strcpy(row->value, "读取失败   WARNING");
#else
        strcpy(row->value, "读取失败");
#endif
        row->status = REPORT_WARN;
    }
    /* SD-only 也是支持的配置，存储状态单独展示。 */
    for(int i = REPORT_MODEL; i <= REPORT_MEMORY; ++i)
        r->warning |= r->rows[i].status == REPORT_WARN;

    storage_info_t st;
    storage_probe(&st);
    row = &r->rows[REPORT_NAND];
#if !EPASS_PLATFORM_F1C
    row->status = device_report_format_nand_d1s(
        st.nand_present, st.nand_name, st.ubi_ok, st.ubi_bad, st.ubi_reserved,
        row->value, sizeof(row->value));
#else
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
#endif
    row = &r->rows[REPORT_SD];
    if(st.sd_present) storage_format_size(st.sd_bytes, row->value, sizeof(row->value));
    else { strcpy(row->value, "未插入"); row->status = REPORT_MUTED; }
}
