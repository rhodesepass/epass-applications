#include "device_ble.h"
#include "device_report.h"
#include "storage.h"
#include "sysinfo.h"
#include "ve_check.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_memory_reg_parse(void)
{
    /* F1C200s: base 0x80000000, size 0x04000000 (64MB) */
    const uint8_t reg64[] = { 0x80, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00 };
    unsigned mb = 0;
    assert(sysinfo_parse_memory_reg(reg64, sizeof(reg64), &mb));
    assert(mb == 64);
    assert(sysinfo_mem_is_expected(mb));

    /* F1C100s: 32MB, 应触发 WARNING */
    const uint8_t reg32[] = { 0x80, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00 };
    assert(sysinfo_parse_memory_reg(reg32, sizeof(reg32), &mb));
    assert(mb == 32);
    assert(!sysinfo_mem_is_expected(mb));

    /* 多 bank 求和: 32MB + 32MB */
    const uint8_t reg2bank[] = { 0x80, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
                                 0x82, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00 };
    assert(sysinfo_parse_memory_reg(reg2bank, sizeof(reg2bank), &mb));
    assert(mb == 64);

    /* 畸形输入 */
    assert(!sysinfo_parse_memory_reg(NULL, 8, &mb));
    assert(!sysinfo_parse_memory_reg(reg64, 0, &mb));
    assert(!sysinfo_parse_memory_reg(reg64, 7, &mb));
    const uint8_t zeros[8] = { 0 };
    assert(!sysinfo_parse_memory_reg(zeros, sizeof(zeros), &mb));
}

static void test_meminfo_round(void)
{
    /* 64MB 板 MemTotal 常见 ~55-60MB (内核保留后), 向上取整回 8MB 档 */
    assert(sysinfo_round_meminfo_mb(57340) == 56);  /* 55.99MB -> 56 */
    assert(sysinfo_round_meminfo_mb(65536) == 64);
    assert(sysinfo_round_meminfo_mb(63488) == 64);  /* 62MB -> 64 */
    assert(sysinfo_round_meminfo_mb(29000) == 32);  /* 32MB 板 ~28.3MB -> 32 */
}

static void test_cma_parse(void)
{
    const char *meminfo =
        "MemTotal:          57344 kB\n"
        "MemFree:           30000 kB\n"
        "CmaTotal:          32768 kB\n"
        "CmaFree:           32000 kB\n";
    unsigned mb = 0;
    assert(sysinfo_parse_cma_mb(meminfo, &mb));
    assert(mb == 32);
    assert(sysinfo_dma_is_expected(mb, false));

    assert(sysinfo_parse_cma_mb("CmaTotal:          16384 kB\n", &mb));
    assert(mb == 16);
    assert(sysinfo_dma_is_expected(mb, false) == !EPASS_PLATFORM_F1C);
    assert(sysinfo_parse_cma_mb("CmaTotal:              0 kB\n", &mb));
    assert(mb == 0);
    assert(!sysinfo_dma_is_expected(mb, false));
    assert(sysinfo_dma_is_expected(mb, true) == !EPASS_PLATFORM_F1C);

    /* CmaFree 不能被误当成 CmaTotal */
    assert(!sysinfo_parse_cma_mb("CmaFree:           32000 kB\n", &mb));
    /* 内核未开 CMA: /proc/meminfo 里根本没这两行 */
    assert(!sysinfo_parse_cma_mb("MemTotal:          57344 kB\n", &mb));
    assert(!sysinfo_parse_cma_mb("", &mb));
    assert(!sysinfo_parse_cma_mb(NULL, &mb));
}

static void test_ve_verdict(void)
{
    unsigned pct = 0;

    /* A 型: 绝对频率 <50MHz, 不论 enc/f2 */
    assert(ve_check_verdict(200, 200, VE_ENC_OLD, &pct) == VE_CHECK_DEFECTIVE);
    assert(ve_check_verdict(27000, 27500, VE_ENC_NONE, NULL) == VE_CHECK_DEFECTIVE);
    assert(ve_check_verdict(49999, 0, VE_ENC_NEW, NULL) == VE_CHECK_DEFECTIVE);
    /* f1=0 不除零, 仍按 A 型判 DEFECTIVE */
    assert(ve_check_verdict(0, 0, VE_ENC_OLD, &pct) == VE_CHECK_DEFECTIVE);

    /* B 型: PLL 看似正常但引擎窗口死 */
    assert(ve_check_verdict(297000, 0, VE_ENC_NONE, NULL) == VE_CHECK_DEFECTIVE);

    /* 新版 die: 窗口 sel=9 可写, 跳过整数跟随 → OK */
    assert(ve_check_verdict(297000, 0, VE_ENC_NEW, &pct) == VE_CHECK_OK);

    /* 老编码好片: 297→144 跟随 ~48% */
    assert(ve_check_verdict(297000, 144000, VE_ENC_OLD, &pct) == VE_CHECK_OK);
    assert(pct == 48);
    assert(ve_check_verdict(100000, 48000, VE_ENC_OLD, NULL) == VE_CHECK_OK);
    assert(ve_check_verdict(100000, 50000, VE_ENC_OLD, NULL) == VE_CHECK_OK); /* ~49% */
    /* 跟随比窗外 → UNKNOWN (分母 f1+1 的整数除法) */
    assert(ve_check_verdict(100000, 39000, VE_ENC_OLD, NULL) == VE_CHECK_UNKNOWN); /* 38% */
    assert(ve_check_verdict(100000, 62000, VE_ENC_OLD, NULL) == VE_CHECK_UNKNOWN); /* 61% */

    /* B 型: 整数模式杀死 VCO (f2=0) */
    assert(ve_check_verdict(297000, 0, VE_ENC_OLD, NULL) == VE_CHECK_DEFECTIVE);

    /* 非典型跟随比 → UNKNOWN (v1 只看绝对频率会误报 GOOD) */
    assert(ve_check_verdict(297000, 297000, VE_ENC_OLD, &pct) == VE_CHECK_UNKNOWN);
    assert(pct == 99);
    assert(ve_check_verdict(60000, 30000, VE_ENC_OLD, NULL) == VE_CHECK_OK); /* 50% */
}

static void test_boot_source(void)
{
    assert(sysinfo_parse_boot_source(
        "console=ttyS0,115200 root=/dev/mmcblk0p2 rootwait") == SYSINFO_BOOT_SD);
    assert(sysinfo_parse_boot_source(
        "console=ttyS0 ubi.mtd=3 root=ubi0:rootfs rootfstype=ubifs") == SYSINFO_BOOT_NAND);
    assert(sysinfo_parse_boot_source("root=/dev/mtdblock3") == SYSINFO_BOOT_NAND);
    assert(sysinfo_parse_boot_source("console=ttyS0") == SYSINFO_BOOT_UNKNOWN);
    assert(sysinfo_parse_boot_source(NULL) == SYSINFO_BOOT_UNKNOWN);
}

static void test_storage_parse(void)
{
    const char *mtd =
        "dev:    size   erasesize  name\n"
        "mtd0: 000e0000 00020000 \"u-boot\"\n"
        "mtd1: 00020000 00020000 \"bootenv\"\n"
        "mtd2: 00600000 00020000 \"boot\"\n"
        "mtd3: 01c00000 00020000 \"rootfs\"\n"
        "mtd4: 05d00000 00020000 \"data\"\n";
    int index = -1;
    assert(storage_parse_mtd_label(mtd, "rootfs", &index) && index == 3);
    assert(storage_parse_mtd_label(mtd, "data", &index) && index == 4);
    assert(storage_parse_mtd_label(mtd, "u-boot", &index) && index == 0);
    assert(storage_parse_mtd_label(mtd, "boot", &index) && index == 2);
    assert(storage_parse_mtd_label(mtd, "rootfs", NULL)); /* index_out 可为 NULL */
    assert(!storage_parse_mtd_label(mtd, "share", NULL));
    /* label 要整个匹配, 不能被前缀命中 */
    assert(!storage_parse_mtd_label(mtd, "root", NULL));
    assert(!storage_parse_mtd_label(mtd, "", NULL));
    assert(!storage_parse_mtd_label(NULL, "rootfs", NULL));
    assert(!storage_parse_mtd_label(mtd, NULL, NULL));

    unsigned long long bytes = 0;
    assert(storage_parse_block_sectors("31116288\n", &bytes));
    assert(bytes == 31116288ULL * 512);
    assert(!storage_parse_block_sectors("0\n", &bytes));
    assert(!storage_parse_block_sectors("", &bytes));
    assert(!storage_parse_block_sectors(NULL, &bytes));

    char buf[32];
    storage_format_size(31116288ULL * 512, buf, sizeof(buf)); /* ~15.9 GB */
    assert(strcmp(buf, "15.9 GB") == 0);
    storage_format_size(512ULL * 1000 * 1000, buf, sizeof(buf));
    assert(strcmp(buf, "512 MB") == 0);
    storage_format_size(2ULL * 1000 * 1000 * 1000, buf, sizeof(buf));
    assert(strcmp(buf, "2.0 GB") == 0);

    const char *dmesg =
        "[    0.221945] spi-nand spi0.0: Winbond SPI NAND was found.\n"
        "[    0.221978] spi-nand spi0.0: 128 MiB, block size: 128 KiB, "
        "page size: 2048, OOB size: 64\n";
    assert(storage_parse_nand_dmesg(dmesg, buf, sizeof(buf)));
    assert(strcmp(buf, "Winbond/128MB") == 0);
    assert(!storage_parse_nand_dmesg("no nand here", buf, sizeof(buf)));
    assert(!storage_parse_nand_dmesg(NULL, buf, sizeof(buf)));
}

static void test_ble_parse(void)
{
    device_ble_pair_open_t open_info;
    assert(device_ble_parse_pair_open(
        "{\"id\":\"001122334455\",\"name\":\"莫斯提马的通行证\","
        "\"default_name\":\"EPASS-4455\",\"ticket\":\"AAECAwQFBgcICQoLDA0ODw\",\"expires_in\":120}",
        &open_info));
    assert(strcmp(open_info.id, "001122334455") == 0);
    assert(strcmp(open_info.name, "莫斯提马的通行证") == 0);
    assert(strcmp(open_info.default_name, "EPASS-4455") == 0);
    assert(strcmp(open_info.ticket, "AAECAwQFBgcICQoLDA0ODw") == 0);
    assert(open_info.expires_in == 120);

    char url[160];
    assert(device_ble_format_pair_url(&open_info, url, sizeof(url)));
    assert(strcmp(url, "https://epnext.iccmc.cc/pair#v=1&mode=ble&id=001122334455&ticket=AAECAwQFBgcICQoLDA0ODw") == 0);
    assert(!device_ble_format_pair_url(&open_info, url, 20));

    /* 转义引号与类似字段名的别名不应干扰后续字段提取 */
    assert(device_ble_parse_pair_open(
        "{\"id\":\"abcdef012345\",\"name\":\"test \\\"ticket\\\":\\\"bad\\\"\","
        "\"default_name\":\"EPASS-2345\",\"ticket\":\"EBESExQVFhcYGRobHB0eHw\",\"expires_in\":95}",
        &open_info));
    assert(strcmp(open_info.name, "test \"ticket\":\"bad\"") == 0);
    assert(strcmp(open_info.ticket, "EBESExQVFhcYGRobHB0eHw") == 0);
    assert(open_info.expires_in == 95);

    assert(!device_ble_parse_pair_open("{\"id\":\"\",\"ticket\":\"abc\"}", &open_info));
    assert(!device_ble_parse_pair_open("local SPI only", &open_info));

    device_ble_pair_status_t st;
    assert(device_ble_parse_pair_status("{\"state\":\"waiting\",\"expires_in\":118}", &st));
    assert(st.state == DEVICE_BLE_WAITING && st.expires_in == 118);

    assert(device_ble_parse_pair_status(
        "{\"state\":\"confirm\",\"session_id\":42,\"code\":\"048291\","
        "\"client_name\":\"Pixel \\\"Pro\\\"\",\"expires_in\":27}",
        &st));
    assert(st.state == DEVICE_BLE_CONFIRM);
    assert(st.session_id == 42);
    assert(strcmp(st.code, "048291") == 0);
    assert(strcmp(st.client_name, "Pixel \"Pro\"") == 0);
    assert(st.expires_in == 27);

    assert(device_ble_parse_pair_status(
        "{\"state\":\"paired\",\"bond_id\":\"0102030405060708\",\"client_name\":\"MyPhone\"}",
        &st));
    assert(st.state == DEVICE_BLE_PAIRED);
    assert(strcmp(st.bond_id, "0102030405060708") == 0);
    assert(strcmp(st.client_name, "MyPhone") == 0);

    assert(device_ble_parse_pair_status("{\"state\":\"idle\"}", &st));
    assert(st.state == DEVICE_BLE_IDLE);
    assert(!device_ble_parse_pair_status("{\"state\":\"unknown\"}", &st));

    assert(device_ble_parse_bond_count("{\"bonds\":[]}") == 0);
    assert(device_ble_parse_bond_count(
        "{\"bonds\":[{\"slot\":0,\"bond_id\":\"0102030405060708\",\"client_name\":\"Phone\",\"created_s\":1,\"active\":true},"
        "{\"slot\":1,\"bond_id\":\"1112131415161718\",\"client_name\":\" \\\"bond_id\\\":\\\"fake\\\" \",\"created_s\":2,\"active\":false}]}") == 2);
    assert(device_ble_parse_bond_count("bad json") == -1);
}

static void test_sid_and_platform(void)
{
    const uint8_t raw[16] = {
        0x00, 0x5e, 0x34, 0x12,
        0x78, 0x56, 0xbc, 0x9a,
        0xef, 0xcd, 0x01, 0x23,
        0x45, 0x67, 0x89, 0xab,
    };
    char sid[40];
    assert(sysinfo_format_sid(raw, sizeof(sid), sid, sizeof(sid)));
    assert(strcmp(sid, "12345e009abc56782301cdefab896745") == 0);
    assert(!sysinfo_format_sid(raw, 15, sid, sizeof(sid)));
    assert(!sysinfo_format_sid(raw, 16, sid, 32));

    const uint8_t zeros[16] = {0};
    const uint8_t ones[16] = {
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    };
    assert(!sysinfo_format_sid(zeros, sizeof(zeros), sid, sizeof(sid)));
    assert(!sysinfo_format_sid(ones, sizeof(ones), sid, sizeof(sid)));

    const char bootinfo[] =
        "platform_hint=wrong\n"
        "platform=srgncity\r\n"
        "model=ArkEPassNext R0.6\n"
        "empty=\n";
    char val[32];
    assert(sysinfo_parse_bootinfo_key(bootinfo, sizeof(bootinfo), "platform", val, sizeof(val)));
    assert(strcmp(val, "srgncity") == 0);
    assert(sysinfo_parse_bootinfo_key(bootinfo, sizeof(bootinfo), "model", val, sizeof(val)));
    assert(strcmp(val, "ArkEPassNext R0.6") == 0);
    assert(!sysinfo_parse_bootinfo_key(bootinfo, sizeof(bootinfo), "empty", val, sizeof(val)));
    assert(!sysinfo_parse_bootinfo_key(bootinfo, sizeof(bootinfo), "missing", val, sizeof(val)));

    bool iommu_warn = true;
    char mem[48];
    assert(device_report_format_memory_d1s(64, true, mem, sizeof(mem), &iommu_warn) == REPORT_NORMAL);
    assert(strcmp(mem, "64MB/IOMMU ON") == 0 && !iommu_warn);
    assert(device_report_format_memory_d1s(64, false, mem, sizeof(mem), &iommu_warn) == REPORT_WARN);
    assert(strcmp(mem, "64MB/IOMMU OFF") == 0 && iommu_warn);
    assert(device_report_format_memory_d1s(32, true, mem, sizeof(mem), &iommu_warn) == REPORT_WARN);
    assert(strcmp(mem, "32MB/IOMMU ON") == 0 && !iommu_warn);
    assert(device_report_format_memory_d1s(32, false, mem, sizeof(mem), &iommu_warn) == REPORT_WARN);
    assert(strcmp(mem, "32MB/IOMMU OFF") == 0 && !iommu_warn);

    char nand[64];
    assert(device_report_format_nand_d1s(true, "Winbond/128MB", true, 0, 40, nand, sizeof(nand)) == REPORT_NORMAL);
    assert(strcmp(nand, "Winbond/128MB BB:0/40") == 0);
    assert(device_report_format_nand_d1s(true, "Winbond/128MB", true, 2, 38, nand, sizeof(nand)) == REPORT_NORMAL);
    assert(strcmp(nand, "Winbond/128MB BB:2/40") == 0);
    assert(device_report_format_nand_d1s(true, "Winbond/128MB", true, 40, 0, nand, sizeof(nand)) == REPORT_WARN);
    assert(strcmp(nand, "Winbond/128MB BB:40/40") == 0);
    assert(device_report_format_nand_d1s(true, "Winbond/128MB", false, 0, 0, nand, sizeof(nand)) == REPORT_WARN);
    assert(strcmp(nand, "Winbond/128MB BB:--") == 0);
    assert(device_report_format_nand_d1s(false, "", false, 0, 0, nand, sizeof(nand)) == REPORT_WARN);
    assert(strcmp(nand, "未检出") == 0);

    char kernel[64];
    assert(sysinfo_read_kernel(kernel, sizeof(kernel)));
    assert(kernel[0] != '\0');
    assert(!sysinfo_read_kernel(NULL, sizeof(kernel)));
    assert(!sysinfo_read_kernel(kernel, 1));
}

int main(void)
{
    test_memory_reg_parse();
    test_meminfo_round();
    test_cma_parse();
    test_ve_verdict();
    test_boot_source();
    test_storage_parse();
    test_ble_parse();
    test_sid_and_platform();
    printf("quick_start logic tests passed\n");
    return 0;
}
