#include <epass/app.h>
#include <lvgl.h>

static lv_obj_t *label;
static int count;

static void create(void)
{
    count = epass_get_int("count", 0);
    label = lv_label_create(lv_screen_active());
    lv_obj_set_style_text_font(label, epass_font(32), 0);
    lv_label_set_text_fmt(label, "你好，ePass！轻触计数 %d", count);
    lv_obj_center(label);
}

static void event(epass_event_t key)
{
    if(key == EPASS_CONFIRM) {
        count = count >= 9999 ? 0 : count + 1;
        lv_label_set_text_fmt(label, "你好，ePass！轻触计数 %d", count);
        lv_obj_center(label);
    } else if(key == EPASS_BACK) {
        epass_set_int("count", count);
        epass_exit();
    }
}

int main(int argc, char **argv)
{
    return epass_run(argc, argv, &(epass_app_t){ .on_create = create, .on_event = event });
}
