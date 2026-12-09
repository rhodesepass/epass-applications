#pragma once

#include <stdbool.h>
#include <time.h>

bool device_clock_read(struct tm *local, int *automatic, int *offset);
bool device_clock_set(const struct tm *local, int offset);
bool device_clock_toggle_auto(void);
