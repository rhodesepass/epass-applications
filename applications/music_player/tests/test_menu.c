#include "../src/ui.c"

#include <assert.h>

static const char *track_name(void *context, size_t index)
{
    (void)context;
    (void)index;
    return "Short";
}

static void check_scrolling(music_ui_t *ui, bool paused)
{
    lv_obj_update_layout(ui->root);
    lv_anim_t *title = lv_anim_get(ui->title, NULL);
    lv_anim_t *artist = lv_anim_get(ui->artist, NULL);
    assert(title && lv_anim_is_paused(title) == paused);
    assert(artist && lv_anim_is_paused(artist) == paused);
}

int main(void)
{
    lv_init();
    lv_display_t *display = lv_display_create(360, 640);
    hal_input_t input = {0};
    music_ui_t *ui = music_ui_create(360, 640, &input, 2, track_name, NULL);
    assert(ui);
    char text[128];
    memset(text, 'W', sizeof(text) - 1);
    text[sizeof(text) - 1] = 0;
    music_metadata_t track = {.title = text, .artist = text};

    music_ui_set_track(ui, 0, NULL);
    open_menu(ui, MENU, MENU_NEXT);
    music_ui_set_track(ui, 1, &track);
    check_scrolling(ui, true);
    set_view(ui, NOW_PLAYING);
    check_scrolling(ui, false);
    open_menu(ui, QUEUE, 1);
    check_scrolling(ui, true);
    music_ui_set_track(ui, 0, &track);
    check_scrolling(ui, true);
    set_view(ui, NOW_PLAYING);
    check_scrolling(ui, false);

    music_ui_destroy(ui);
    lv_display_delete(display);
    lv_deinit();
    return 0;
}
