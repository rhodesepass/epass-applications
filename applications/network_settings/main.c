#include "epnetwork.h"
#include "epnetwork_ui.h"
#include "hal_run.h"
#include "platform.h"
#include <signal.h>
#include <stdio.h>
#include <string.h>

struct app {
    ebook_platform_t platform;
    epnetwork_ui_t *view;
};

static volatile sig_atomic_t stop;

static void request_exit(int signal_number) { (void)signal_number; stop = 1; }

static bool tick(void *opaque)
{
    struct app *app = opaque;
    if (stop) return false;
    media_action_t action = epnetwork_ui_read_input(app->view, &app->platform.input);
    if (!epnetwork_ui_update(app->view, action)) return false;
    lv_timer_handler();
    hal_idle(12);
    return true;
}

static int http_get(const char *url)
{
    epnetwork_http_response_t response;
    int rc = epnetwork_http_get(url, &response);
    if (rc < 0) {
        fprintf(stderr, "HTTP 请求失败：%s\n", strerror(-rc));
        return 1;
    }
    fprintf(stderr, "HTTP %d, %zu bytes%s\n", response.status, response.length,
            response.truncated ? " (truncated)" : "");
    return fwrite(response.body, 1, response.length, stdout) != response.length;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--get")) return http_get(argv[2]);
    if (argc != 1) {
        fprintf(stderr, "用法：%s [--get http://地址]\n", argv[0]);
        return 2;
    }
    signal(SIGINT, request_exit);
    signal(SIGTERM, request_exit);
    struct app app = {0};
    if (!ebook_platform_init(&app.platform)) return 1;
    app.platform.input.suppress_scroll_after_hold = true;
    app.view = epnetwork_ui_create(lv_screen_active(), app.platform.width);
    if (app.view) hal_run(tick, &app);
    bool ready = app.view != NULL;
    epnetwork_ui_destroy(app.view);
    ebook_platform_destroy(&app.platform);
    return ready ? 0 : 1;
}
