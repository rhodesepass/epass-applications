#include "epass/app.h"
#include "media_platform.h"
#include "ui/ui.h"
#include "reader/reader.h"
#include <stdio.h>

static ebook_ui_t *ui;
static ebook_document_t document;
static ebook_state_t state;

static void create(void)
{
    ui = ebook_ui_create(epass_platform(), &document, &state);
    if(!ui) epass_fail();
}

static void tick(void)
{
    if(ebook_ui_should_exit(ui)) epass_exit();
    else ebook_ui_tick(ui);
}

static void destroy(void)
{
    if(!ui) return;
    if(!ebook_ui_should_exit(ui) && !ebook_ui_save_position(ui))
        fprintf(stderr, "ebook: failed to save progress on shutdown\n");
    ebook_ui_destroy(ui);
}

int main(int argc, char **argv)
{
    if(argc != 2) {
        fprintf(stderr, "usage: %s /path/to/file\n", argv[0]);
        return 2;
    }
    if(!ebook_load_document(&document, argv[1])) {
        fprintf(stderr, "failed to open: %s\n", argv[1]);
        return 1;
    }
    ebook_state_load(&document, &state);
    int result = epass_run(argc, argv, &(epass_app_t){
        .on_create = create, .on_tick = tick, .on_destroy = destroy,
        .manual_input = true, .slider_only = true
    });
    ebook_free_document(&document);
    return result;
}
