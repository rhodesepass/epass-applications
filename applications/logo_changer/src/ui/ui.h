#pragma once

#include "../port/platform.h"

#include <stdbool.h>

typedef struct logo_ui logo_ui_t;

logo_ui_t *logo_ui_create(logo_platform_t *platform);
void logo_ui_destroy(logo_ui_t *ui);
void logo_ui_handle_key(logo_ui_t *ui, logo_key_t key);
void logo_ui_tick(logo_ui_t *ui);
bool logo_ui_should_exit(const logo_ui_t *ui);
