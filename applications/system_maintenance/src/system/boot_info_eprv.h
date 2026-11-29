#ifndef SYSTEM_MAINTENANCE_BOOT_INFO_EPRV_H
#define SYSTEM_MAINTENANCE_BOOT_INFO_EPRV_H

typedef struct {
    char model[128];
    char cmdline[4096];
} boot_info_eprv_t;

void boot_info_eprv_load(boot_info_eprv_t *info);

#endif
