#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { EPASS_UP, EPASS_DOWN, EPASS_CONFIRM, EPASS_BACK } epass_event_t;

typedef struct {
    bool pressed;
    int position;
    uint32_t duration;
} epass_touch_t;

typedef struct {
    uint16_t *pixels;
    int width, height;
    uint32_t stride;
} epass_surface_t;

typedef struct {
    void (*on_create)(void);
    void (*on_event)(epass_event_t event);
    void (*on_tick)(void);
    void (*on_frame)(const epass_surface_t *surface);
    void (*on_destroy)(void);
    bool slider_only;
    bool manual_input;
} epass_app_t;

int epass_run(int argc, char **argv, const epass_app_t *app);
bool epass_init(int argc, char **argv);
bool epass_running(void);
void epass_exit(void);
void epass_fail(void);
void epass_loop(bool (*tick)(void *), void *context);
void epass_lvgl_wait(void);
void epass_get_touch(epass_touch_t *touch);
struct _lv_font_t;
const struct _lv_font_t *epass_font(int px);

const char *epass_open_file(void);
const char *epass_app_dir(void);
const char *epass_data_dir(void);
const char *epass_cache_dir(void);
bool epass_resource(char *out, size_t size, const char *name);
bool epass_data_path(char *out, size_t size, const char *name);
int epass_get_int(const char *key, int fallback);
bool epass_set_int(const char *key, int value);
bool epass_get_string(const char *key, char *out, size_t size);
bool epass_set_string(const char *key, const char *value);
