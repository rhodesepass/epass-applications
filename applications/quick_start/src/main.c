#include "port/platform.h"
#include "ui/ui.h"

#include "hal_run.h"
#include <lvgl.h>
#include <errno.h>
#include <fcntl.h>
#include "epass/app.h"
#include <stdio.h>
#include <unistd.h>

/* 与 rootfs S01app 约定: 首次开机教程完成后 touch 此文件, 之后跳过自动启动 */
#if EPASS_PLATFORM_F1C
#define QUICK_START_DONE "/etc/.quick_start_done"
#else
#define QUICK_START_DONE "/root/.epass/.quick_start_done"
#endif
#if !EPASS_PLATFORM_F1C
#define QUICK_START_ACTIVE "/run/epass-quick-start"
#define BMC_BOOT_READY "/sys/class/power_supply/epass-bmc/boot_ready"
#define BOOT_READY_RETRY_MS 1000U
#endif

typedef struct {
    tutorial_platform_t platform;
    tutorial_ui_t *ui;
#if !EPASS_PLATFORM_F1C
    bool boot_ready_pending;
    uint32_t boot_ready_last_attempt;
#endif
} tutorial_app_t;

#if !EPASS_PLATFORM_F1C
static void poll_boot_ready(tutorial_app_t *app)
{
    if(!app->boot_ready_pending || app->platform.display_failed ||
       !app->platform.page_presented ||
       (app->platform.chrome_display && !app->platform.chrome_presented) ||
       lv_tick_elaps(app->boot_ready_last_attempt) < BOOT_READY_RETRY_MS) return;

    app->boot_ready_last_attempt = lv_tick_get();
    int fd = open(BMC_BOOT_READY, O_WRONLY);
    if(fd < 0) return;
    ssize_t written = write(fd, "1\n", 2);
    close(fd);
    app->boot_ready_pending = written != 2;
}
#endif

static bool tick(void *userdata)
{
    tutorial_app_t *app = userdata;

    if(app->platform.display_failed || tutorial_ui_should_exit(app->ui)) return false;
    tutorial_key_t key;
    do {
        key = tutorial_platform_read_key(&app->platform);
        tutorial_ui_handle_key(app->ui, key);
        if(tutorial_ui_should_exit(app->ui)) return false;
    } while(app->platform.slider_guide && key != TUTORIAL_KEY_NONE);
    tutorial_ui_tick(app->ui);
    uint32_t wait = lv_timer_handler();
#if !EPASS_PLATFORM_F1C
    poll_boot_ready(app);
#endif
    /* 动画的同步 DRM commit 已等过 vblank。 */
    if(app->platform.transitioning) wait = 2;
    if(wait < 2U) wait = 2U;
    if(wait > 20U) wait = 20U;
    hal_idle(wait);
    return true;
}

int main(int argc, char **argv)
{
    static tutorial_app_t app;
    int result = 1;

    if(!epass_init(argc, argv)) return 1;
    if(!tutorial_platform_init(&app.platform)) {
        fprintf(stderr, "failed to initialize DRM/LVGL/input\n");
        return 1;
    }
    /* FreeType 由 lv_init() 内部初始化（LV_USE_FREETYPE），无需手动调用 */
    app.ui = tutorial_ui_create(&app.platform);
    if(!app.ui) {
        fprintf(stderr, "failed to create tutorial UI\n");
        goto cleanup;
    }

#if !EPASS_PLATFORM_F1C
    app.boot_ready_pending = access(QUICK_START_ACTIVE, F_OK) == 0;
    app.boot_ready_last_attempt = lv_tick_get() - BOOT_READY_RETRY_MS;
#endif
    bool had_done_marker = unlink(QUICK_START_DONE) == 0;
    if(had_done_marker) sync();
    else if(errno != ENOENT) perror("quick_start: remove " QUICK_START_DONE);
    epass_loop(tick, &app);

    result = app.platform.display_failed ? 1 : 0;
    /* 手动重看时只有读完才恢复标记；首次开机由 S01app 写回。 */
    if(had_done_marker && app.platform.slider_guide && tutorial_ui_should_exit(app.ui) && !result) {
        FILE *done = fopen(QUICK_START_DONE, "a");
        if(!done || fclose(done) != 0) {
            perror("quick_start: restore " QUICK_START_DONE);
            result = 1;
        } else {
            sync();
        }
    }
    tutorial_ui_destroy(app.ui);

cleanup:
    tutorial_platform_destroy(&app.platform);
    return result;
}
