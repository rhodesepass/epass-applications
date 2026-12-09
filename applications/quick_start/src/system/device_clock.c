#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "device_clock.h"

#include <stdio.h>

bool device_clock_read(struct tm *local, int *automatic, int *offset)
{
    int valid = 0;
    *automatic = -1;
    *offset = 480;
    FILE *file = fopen("/run/epass-time", "r");
    if (file) {
        if (fscanf(file, "%d %d %d", &valid, automatic, offset) != 3) {
            valid = 0;
            *automatic = -1;
            *offset = 480;
        }
        fclose(file);
    }
    time_t now = time(NULL) + *offset * 60;
    return valid == 1 && gmtime_r(&now, local) && local->tm_year >= 120 && local->tm_year < 200;
}

static bool clock_control(const char *command)
{
    FILE *file = fopen("/sys/class/power_supply/epass-bmc/bmc_control", "w");
    if (!file) return false;
    bool sent = fputs(command, file) >= 0;
    return !fclose(file) && sent;
}

bool device_clock_set(const struct tm *local, int offset)
{
    char command[48];
    struct tm value = *local;
    value.tm_sec = 0;
    long long epoch = (long long)timegm(&value) - offset * 60LL;
    snprintf(command, sizeof(command), "date %lld %d", epoch, offset);
    return clock_control(command);
}

bool device_clock_toggle_auto(void)
{
    return clock_control("time-policy toggle");
}
