#include "epass/app.h"
#include "media_platform.h"
#include "ui/ui.h"
#include "viewer/gallery.h"
#include <stdio.h>

static iv_ui_t *ui;
static iv_gallery_t gallery;

static void create(void)
{
    ui = iv_ui_create(epass_platform(), &gallery);
    if(!ui) epass_fail();
}

static void tick(void)
{
    if(iv_ui_should_exit(ui)) epass_exit();
    else iv_ui_tick(ui);
}

static void destroy(void)
{
    if(!ui) return;
    iv_ui_destroy(ui);
}

int main(int argc, char **argv)
{
    if(argc != 2) {
        fprintf(stderr, "usage: %s /path/to/file\n", argv[0]);
        return 2;
    }
    if(!iv_gallery_load(&gallery, argv[1])) {
        fprintf(stderr, "failed to open: %s\n", argv[1]);
        return 1;
    }
    int result = epass_run(argc, argv, &(epass_app_t){
        .on_create = create, .on_tick = tick, .on_destroy = destroy,
        .manual_input = true, .slider_only = true
    });
    iv_gallery_free(&gallery);
    return result;
}
