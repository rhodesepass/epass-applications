#include "d1s_guide.h"
#include "../system/device_report.h"
#include "media_ui.h"

#include <stdio.h>
#include <stdlib.h>

enum {
    BASE = 0x0a0d13, PANEL = 0x0f131b, INK = 0xeef1f5, MUTED = 0xa3acb9,
    EDGE = 0x2f3a4e, STEEL = 0x68768a, GRID = 0x1b222e,
    AMBER = 0xffa11f, BLUE = 0x3f9dff
};

typedef struct {
    const char *title, *section, *image, *text, *note;
} guide_page_t;

enum { PAGE_WELCOME, PAGE_HARDWARE, PAGE_CONTROLS };

static const guide_page_t pages[] = {
    [PAGE_WELCOME] = {"欢迎使用", "WELCOME", NULL, "沿右侧滑条下滑或轻触，开始快速上手。", NULL},
    [PAGE_HARDWARE] = {"设备信息", "HARDWARE", NULL, "", "本项目是开源的自由硬件与软件\ngithub.com/rhodesepass"},
    [PAGE_CONTROLS] = {"按键介绍", "CONTROLS", NULL, "单击右上角电源键打开主菜单。",
                       "上滑回到上一页，下滑进入下一页。轻触继续，长按返回上一页。"},
    {"播放页", "PLAYBACK", "playback.jpg", "播放当前选中的干员展示内容。", NULL},
    {"主菜单", "MAIN MENU", "menu.jpg", "沿滑条移动右侧选框，轻触进入所选页面。", NULL},
    {"干员", "OPERATORS", "operators.jpg", "从已安装的干员中选一名，确认后返回播放页。", NULL},
    {"扩列图", "PROFILE CARD", "profile.jpg", "显示个人扩列图，也可双击电源键直接打开。", NULL},
    {"应用", "APPLICATIONS", "apps.jpg", "浏览设备上已安装的应用，选中后轻触启动。", NULL},
    {"文件", "FILES", "files.jpg", "浏览设备存储中的目录和文件。", NULL},
    {"设置", "SETTINGS", "settings.jpg", "调整屏幕亮度、干员播放方式和界面主题。", NULL},
    {"设备", "DEVICE STATUS", "device.jpg", "查看通行证的存储、电源和系统信息。", NULL},
    {"社群二维码", "COMMUNITY", NULL, "扫码在线管理设备、下载 APP、提出功能建议或加入社群。",
     "轻触完成，退出快速上手。"}
};

enum { PAGE_COUNT = sizeof(pages) / sizeof(pages[0]) };
enum { TITLE, BODY, NOTE, META, FONT_COUNT };

struct d1s_guide {
    tutorial_platform_t *platform;
    const char *base_dir;
    media_ui_t feedback;
    lv_font_t *fonts[FONT_COUNT];
    lv_obj_t *root, *chrome, *scrim, *plate, *section, *title, *number, *text, *note;
    lv_obj_t *markers[PAGE_COUNT];
    int page, shown;
    enum { STILL, LEAVING, ENTERING } phase;
    uint32_t phase_start;
    int direction;
};

static int px(const d1s_guide_t *g, int base)
{
    return base * g->platform->width / 360;
}

static void place(d1s_guide_t *g, lv_obj_t *obj, int x, int y, int w, int h)
{
    lv_obj_set_pos(obj, px(g, x), px(g, y));
    lv_obj_set_size(obj, px(g, w), px(g, h));
}

static lv_obj_t *box(d1s_guide_t *g, lv_obj_t *parent, int x, int y, int w, int h, int color)
{
    lv_obj_t *obj = media_panel(parent, lv_color_hex(color));
    place(g, obj, x, y, w, h);
    return obj;
}

static lv_obj_t *label(d1s_guide_t *g, lv_obj_t *parent, const char *text,
                       int font, int color, int x, int y, int w, lv_text_align_t align)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_style_text_font(obj, g->fonts[font], 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(obj, align, 0);
    lv_obj_set_width(obj, px(g, w));
    lv_obj_set_pos(obj, px(g, x), px(g, y));
    lv_label_set_text(obj, text);
    return obj;
}

static void picture(d1s_guide_t *g, lv_obj_t *parent, const char *name,
                    int x, int y, int w, int h)
{
    char path[320];
    snprintf(path, sizeof(path), "A:%s/assets/d1s/%s", g->base_dir, name);
    lv_obj_t *image = lv_image_create(parent);
    lv_image_set_src(image, path);
    place(g, image, x, y, w, h);
    lv_image_set_inner_align(image, LV_IMAGE_ALIGN_CONTAIN);
}

static void controls(d1s_guide_t *g)
{
    lv_obj_t *plate = g->plate;
    box(g, plate, 20, 64, 152, 268, STEEL);
    box(g, plate, 21, 65, 150, 266, PANEL);
    picture(g, plate, "playback.jpg", 25, 70, 142, 256);
    box(g, plate, 172, 79, 4, 21, AMBER);
    box(g, plate, 172, 132, 4, 106, BLUE);
    box(g, plate, 179, 88, 15, 1, AMBER);
    box(g, plate, 179, 215, 15, 1, BLUE);
    label(g, plate, "电源键", BODY, AMBER, 196, 74, 110, LV_TEXT_ALIGN_LEFT);
    label(g, plate, "机身右上角", NOTE, MUTED, 196, 101, 110, LV_TEXT_ALIGN_LEFT);
    label(g, plate, "触摸滑条", BODY, BLUE, 196, 201, 110, LV_TEXT_ALIGN_LEFT);
    label(g, plate, "上滑 · 下滑", NOTE, MUTED, 196, 228, 110, LV_TEXT_ALIGN_LEFT);
}

static void specs(d1s_guide_t *g)
{
    static const int colors[] = {INK, 0x62c96a, AMBER, MUTED};
    device_report_t report;
    device_report_read(&report, g->platform->width, g->platform->height);
    lv_obj_t *table = box(g, g->plate, 8, 0, 308, 396, PANEL);
    int y = 0;
    for(int i = 0; i < REPORT_ROWS; ++i) {
        const report_row_t *row = &report.rows[i];
        box(g, table, 0, y, 308, 1, i == 0 ? STEEL : EDGE);
        label(g, table, row->caption, NOTE, MUTED, 9, y+8, 65, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *value = label(g, table, row->value, BODY, colors[row->status],
                                80, y+6, 219, LV_TEXT_ALIGN_RIGHT);
        lv_obj_update_layout(value);
        y += 14 + lv_obj_get_height(value) * 360 / g->platform->width;
        if(i == REPORT_NAND && report.nand_detail[0]) {
            label(g, table, report.nand_detail, NOTE, report.nand_warning ? AMBER : MUTED,
                  9, y, 290, LV_TEXT_ALIGN_LEFT);
            lv_obj_t *note = label(g, table, NAND_BAD_BLOCK_NOTE, NOTE, MUTED,
                                   9, y+23, 290, LV_TEXT_ALIGN_LEFT);
            lv_obj_update_layout(note);
            y += 30 + lv_obj_get_height(note) * 360 / g->platform->width;
        }
    }
    box(g, table, 0, y, 308, 1, STEEL);
    place(g, table, 8, (396-y-1)/2, 308, y+1);
    lv_label_set_text(g->text, report.warning ? REPORT_WARNING : REPORT_PASSED);
    lv_obj_set_style_text_color(g->text, lv_color_hex(report.warning ? AMBER : colors[REPORT_OK]), 0);
}

static void show(d1s_guide_t *g)
{
    const guide_page_t *page = &pages[g->page];
    lv_obj_clean(g->plate);
    lv_label_set_text(g->text, page->text);
    lv_obj_set_style_text_color(g->text, lv_color_hex(INK), 0);
    if(page->image) picture(g, g->plate, page->image, 54, 6, 216, 384);
    else if(g->page == PAGE_WELCOME) {
        box(g, g->plate, 0, 113, 324, 170, BASE);
        picture(g, g->plate, "epass-welcome.jpg", 72, 127, 180, 90);
        label(g, g->plate, "电子通行证 Next", TITLE, INK, 0, 223, 324, LV_TEXT_ALIGN_CENTER);
    }
    else if(g->page == PAGE_CONTROLS) controls(g);
    else if(g->page == PAGE_HARDWARE) specs(g);
    else {
        picture(g, g->plate, "community.jpg", 46, 66, 231, 231);
        label(g, g->plate, "https://epm.iccmc.cc", BODY, INK, 0, 305, 324, LV_TEXT_ALIGN_CENTER);
    }
    lv_label_set_text(g->section, page->section);
    lv_label_set_text(g->title, page->title);
    lv_label_set_text_fmt(g->number, "%02d", g->page + 1);
    lv_label_set_text(g->note, page->note ? page->note : "");
    lv_obj_align_to(g->note, g->text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, px(g, 5));
    if(g->shown >= 0) lv_obj_set_style_bg_color(g->markers[g->shown], lv_color_hex(EDGE), 0);
    lv_obj_set_style_bg_color(g->markers[g->page], lv_color_hex(AMBER), 0);
    g->shown = g->page;
}

d1s_guide_t *d1s_guide_create(tutorial_platform_t *platform, const char *base_dir)
{
    static const int sizes[FONT_COUNT] = {31, 16, 13, 10};
    d1s_guide_t *g = calloc(1, sizeof(*g));
    if(!g) return NULL;
    g->platform = platform;
    g->base_dir = base_dir;
    g->shown = -1;
    for(int i = 0; i < FONT_COUNT; ++i) {
        g->fonts[i] = tutorial_body_font(px(g, sizes[i]));
        if(!g->fonts[i]) { d1s_guide_destroy(g); return NULL; }
    }
    g->root = box(g, lv_screen_active(), 0, platform->chrome_display ? 0 : TUTORIAL_BODY_Y,
                  360, TUTORIAL_BODY_HEIGHT, PANEL);
    lv_obj_t *chrome_screen = lv_display_get_screen_active(platform->chrome_display);
    g->chrome = box(g, chrome_screen, 0, 0, 360, 640, BASE);
    lv_obj_set_style_bg_opa(g->chrome, LV_OPA_TRANSP, 0);
    g->scrim = box(g, g->chrome, 0, TUTORIAL_BODY_Y, TUTORIAL_SHADE_WIDTH, TUTORIAL_BODY_HEIGHT, PANEL);
    lv_obj_set_style_bg_opa(g->scrim, LV_OPA_TRANSP, 0);
    box(g, g->chrome, TUTORIAL_SHADE_WIDTH, TUTORIAL_BODY_Y, 360-TUTORIAL_SHADE_WIDTH, TUTORIAL_BODY_HEIGHT, PANEL);
    box(g, g->chrome, 0, 0, 360, 40, BASE);
    box(g, g->chrome, 0, 39, 360, 1, EDGE);
    picture(g, g->chrome, "epass.jpg", 18, 0, 80, 39);
    label(g, g->chrome, "快速上手", NOTE, MUTED, 230, 9, 112, LV_TEXT_ALIGN_RIGHT);
    box(g, g->root, 18, 21, 15, 3, AMBER);
    g->section = label(g, g->root, "", META, AMBER, 39, 14, 220, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_style_text_letter_space(g->section, px(g, 2), 0);
    g->title = label(g, g->root, "", TITLE, INK, 18, 27, 240, LV_TEXT_ALIGN_LEFT);
    g->number = label(g, g->root, "", BODY, INK, 267, 45, 49, LV_TEXT_ALIGN_RIGHT);
    lv_obj_t *total = label(g, g->root, "", META, MUTED, 316, 51, 26, LV_TEXT_ALIGN_RIGHT);
    lv_label_set_text_fmt(total, "/ %02d", PAGE_COUNT);

    lv_obj_t *frame = box(g, g->root, 18, 80, 324, 398, EDGE);
    box(g, frame, 1, 1, 322, 396, BASE);
    for(int x = 20; x < 323; x += 20) box(g, frame, x, 1, 1, 396, GRID);
    for(int y = 20; y < 397; y += 20) box(g, frame, 1, y, 322, 1, GRID);
    box(g, frame, 0, 0, 11, 2, STEEL);
    box(g, frame, 0, 0, 2, 11, STEEL);
    box(g, frame, 313, 396, 11, 2, STEEL);
    box(g, frame, 322, 387, 2, 11, STEEL);
    g->plate = box(g, frame, 0, 1, 324, 396, BASE);
    lv_obj_set_style_bg_opa(g->plate, LV_OPA_TRANSP, 0);
    g->text = label(g, g->root, "", BODY, INK, 18, 488, 324, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_style_text_line_space(g->text, px(g, 3), 0);
    g->note = label(g, g->root, "", NOTE, MUTED, 18, 518, 324, LV_TEXT_ALIGN_LEFT);
    box(g, g->chrome, 355, 112, 2, 240, EDGE);
    box(g, g->chrome, 0, 633, 360, 7, BASE);
    for(int i = 0; i < PAGE_COUNT; ++i) {
        int x = 327*i / PAGE_COUNT;
        int end = 327*(i+1) / PAGE_COUNT - 3;
        g->markers[i] = box(g, g->chrome, 18+x, 633, end-x, 3, EDGE);
    }
    media_touch_init(&g->feedback, g->chrome, platform->width, lv_color_hex(BLUE));
    show(g);
    return g;
}

bool d1s_guide_handle_key(d1s_guide_t *g, tutorial_key_t key)
{
    if(key == TUTORIAL_KEY_ENTER && g->page == PAGE_COUNT-1) return true;
    if((key == TUTORIAL_KEY_NEXT || key == TUTORIAL_KEY_ENTER) && g->page < PAGE_COUNT-1)
        ++g->page;
    if((key == TUTORIAL_KEY_PREV || key == TUTORIAL_KEY_BACK) && g->page > 0)
        --g->page;
    return false;
}

static void position_page(d1s_guide_t *g, int x, int alpha)
{
    tutorial_platform_t *p = g->platform;
    uint8_t cover = (uint8_t)(255-alpha);
    tutorial_platform_shade(p, cover);
    if(!p->palette_shade) lv_obj_set_style_bg_opa(g->scrim, cover, 0);
    if(!p->chrome_display || p->motion_failed || !tutorial_platform_position_page(p, x))
        lv_obj_set_x(g->root, x);
}

static void transition_tick(d1s_guide_t *g)
{
    if(g->phase == STILL) {
        if(g->shown == g->page) return;
        if(!g->platform->display) { show(g); return; } /* 离屏页预览 */
        g->direction = g->page > g->shown ? 1 : -1;
        g->phase = LEAVING;
        g->platform->transitioning = true;
        g->phase_start = lv_tick_get();
    }
    const int travel = g->direction * px(g, 24);
    const uint32_t duration = g->phase == LEAVING ? 110 : 140;
    uint32_t elapsed = lv_tick_elaps(g->phase_start);
    int t = elapsed >= duration ? 255 : (int)(255 * elapsed / duration);
    int eased = t*t*(765 - 2*t) / (255*255);
    if(g->phase == LEAVING) {
        position_page(g, -travel*eased/255, 255-eased);
        if(t == 255) {
            /* 先盖实遮罩，再解 JPEG 和栅格化新字形。 */
            if(!g->platform->palette_shade)
                lv_refr_now(g->platform->chrome_display ? g->platform->chrome_display : g->platform->display);
            if(g->page != g->shown) {
                g->direction = g->page > g->shown ? 1 : -1;
                show(g);
            }
            position_page(g, g->direction * px(g, 24), 0);
            lv_refr_now(g->platform->display);
            if(g->platform->chrome_display) lv_refr_now(g->platform->chrome_display);
            g->phase = ENTERING;
            g->phase_start = lv_tick_get();
        }
    } else {
        position_page(g, travel*(255-eased)/255, eased);
        if(t == 255) {
            g->phase = STILL;
            g->platform->transitioning = false;
        }
    }
}

void d1s_guide_tick(d1s_guide_t *g)
{
    media_touch_update(&g->feedback, &g->platform->input);
    transition_tick(g);
}

void d1s_guide_destroy(d1s_guide_t *g)
{
    if(g->chrome) lv_obj_delete(g->chrome);
    if(g->root) lv_obj_delete(g->root);
    for(int i = 0; i < FONT_COUNT; ++i)
        if(g->fonts[i]) lv_freetype_font_delete(g->fonts[i]);
    free(g);
}
