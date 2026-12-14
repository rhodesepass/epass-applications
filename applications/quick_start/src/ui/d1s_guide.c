#include "d1s_guide.h"
#include "../system/device_ble.h"
#include "../system/device_clock.h"
#include "../system/device_report.h"
#include "media_ui.h"
#ifdef QUICK_START_INTRO_VIDEO
#include "port/intro_video.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    BASE = 0x0a0d13, PANEL = 0x0f131b, INK = 0xeef1f5, MUTED = 0xa3acb9,
    EDGE = 0x2f3a4e, STEEL = 0x68768a, GRID = 0x1b222e,
    AMBER = 0xffa11f, BLUE = 0x3f9dff, GREEN = 0x62c96a
};

typedef struct {
    const char *title, *section, *image, *text, *note;
} guide_page_t;

enum { PAGE_CONTROLS, PAGE_HARDWARE, PAGE_PAIR, PAGE_CLOCK, PAGE_PLAYBACK };

static const guide_page_t pages[] = {
    [PAGE_CONTROLS] = {"操作指引", "CONTROLS", NULL,
                       "通过机身右侧的触摸滑条移动、确认与返回，滑条上方为电源键。",
                       "下滑或轻触进入下一页；后续页面可上滑或长按返回。"},
    [PAGE_HARDWARE] = {"设备信息", "HARDWARE", NULL, "", "本项目是开源的自由硬件与软件\ngithub.com/rhodesepass"},
    [PAGE_PAIR] = {"配对手机", "MOBILE APP", NULL,
                   "扫码下载 ePass Next 管理器并配对手机，配对后自动校时。",
                   "也可跳过，之后在「设置 › 连接与设备 › 蓝牙与设备」配对。"},
    [PAGE_CLOCK] = {"日期和时间", "DATE & TIME", NULL,
                    "开启自动校时后，连接手机 App 或管理网页时会自动校时。", "滑动选择，轻触确认。"},
    [PAGE_PLAYBACK] = {"播放页", "PLAYBACK", "playback.jpg",
                       "循环播放干员动态立绘，并叠加对应主题的通行证信息层。",
                       "单击电源键打开主菜单，双击查看扩列图，长按关机。"},
    {"主菜单", "MAIN MENU", "menu.jpg",
     "沿滑条移动选框并轻触进入；左上角显示无线与电量状态。",
     "单击电源键或长按滑条返回播放页。"},
    {"干员", "OPERATORS", "operators.jpg",
     "切换展示干员；手机 App 可下载在线素材或裁剪视频上传。",
     "按住滑条约 1.2 秒可调整顺序或删除干员。"},
    {"扩列图", "PROFILE CARD", "profile.jpg",
     "展示个人扩列图，播放页双击电源键即可快速打开。",
     "上下滑动切换图片，可通过手机 App 制作并无线上传。"},
    {"擦身通信", "STREETPASS", "streetpass.jpg",
     "无需联网，与附近通行证离线交换像素徽章、昵称与签名。",
     "可在本机或手机 App 绘制徽章、翻阅名册，支持关机擦身。"},
    {"应用", "APPLICATIONS", "apps.jpg",
     "启动无线副屏、音乐、终端与游戏，也可由手机 App 安装应用。",
     "按住约 1.2 秒可排序、卸载或设自启；可从 App 发起手机投屏。"},
    {"文件", "FILES", "files.jpg",
     "浏览系统盘与数据盘目录，轻触媒体或文档调起对应应用。",
     "支持手机 App 无线传输，或电脑打开 epnext.iccmc.cc 经 USB 管理。"},
    {"设置", "SETTINGS", "settings.jpg",
     "调节亮度，管理外观、播放、Wi-Fi、蓝牙配对、USB 与更新。",
     "开启飞行模式会关闭所有无线与擦身广播；支持手机远程设置。"},
    {"设备", "DEVICE STATUS", "device.jpg",
     "查看系统盘与数据盘容量、预计续航、电源状态和系统版本。",
     "后续可在「应用」重看快速上手。轻触完成，进入主界面。"}
};

enum { PAGE_COUNT = sizeof(pages) / sizeof(pages[0]) };
enum { TITLE, BODY, NOTE, META, FONT_COUNT };
enum { CLOCK_AUTO, CLOCK_MANUAL, CLOCK_NEXT };
enum { CLOCK_YEAR, CLOCK_MONTH, CLOCK_DAY, CLOCK_HOUR, CLOCK_MINUTE, CLOCK_SAVE };

struct d1s_guide {
    tutorial_platform_t *platform;
    const char *base_dir;
    media_ui_t feedback;
    lv_font_t *fonts[FONT_COUNT];
    lv_obj_t *root, *chrome, *scrim, *plate, *section, *title, *number, *text, *note;
    lv_obj_t *markers[PAGE_COUNT];
    lv_obj_t *intro, *pass_view, *intro_title, *intro_logo;
    char pass_path[320];
    int intro_ms;
    uint32_t intro_start, reveal_start;
#ifdef QUICK_START_INTRO_VIDEO
    intro_video_t *video;
    bool video_tail_ready;
#endif
    bool intro_started, exit_requested;
    lv_obj_t *exit_cover;
    uint32_t exit_start;
    bool exit_started;
    enum { REVEAL_IDLE, REVEAL_SOFTWARE, REVEAL_PLANE, REVEAL_CHROME } reveal;
    int intro_ink;
    int page, shown;
    enum { STILL, LEAVING, ENTERING } phase;
    uint32_t phase_start;
    int direction;
    device_ble_pair_open_t pair_info;
    lv_obj_t *pair_qr;
    uint32_t pair_session_id, pair_polled, pair_sync_since;
    int pair_confirm_focus, pair_bonds;
    bool pair_open, pair_confirming;
    bool pair_sync_waiting, phone_paired, clock_skipped;
    char pair_code[8], pair_peer[48];
    const char *pair_feedback;
    lv_obj_t *clock_value;
    int clock_focus, clock_field, clock_offset, clock_automatic;
    uint32_t clock_checked;
    bool clock_editing;
    const char *clock_feedback;
    struct tm clock_draft;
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

static lv_obj_t *picture(d1s_guide_t *g, lv_obj_t *parent, const char *name,
                         int x, int y, int w, int h)
{
    char path[320];
    snprintf(path, sizeof(path), "A:%s/assets/d1s/%s", g->base_dir, name);
    lv_obj_t *image = lv_image_create(parent);
    lv_image_set_src(image, path);
    place(g, image, x, y, w, h);
    lv_image_set_inner_align(image, LV_IMAGE_ALIGN_CONTAIN);
    return image;
}

static void controls(d1s_guide_t *g)
{
    lv_obj_t *plate = g->plate;
    picture(g, plate, "pass-terminal.png", 22, 88, 112, 220);
    box(g, plate, 132, 116, 4, 14, AMBER);
    box(g, plate, 132, 140, 4, 65, BLUE);
    box(g, plate, 139, 123, 19, 1, AMBER);
    box(g, plate, 139, 196, 19, 1, BLUE);
    label(g, plate, "电源键", BODY, AMBER, 163, 112, 150, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *power = label(g, plate, "机身右侧上方\n单击菜单 · 长按关机", NOTE, MUTED,
                            163, 137, 150, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_style_text_line_space(power, px(g, 4), 0);
    label(g, plate, "触摸滑条", BODY, BLUE, 163, 185, 150, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *gestures = label(g, plate,
                               "上下滑动：移动 / 翻页\n轻触：确认 / 进入\n长按：返回 / 取消",
                               NOTE, MUTED, 163, 210, 150, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_style_text_line_space(gestures, px(g, 4), 0);
}

static void specs(d1s_guide_t *g)
{
    static const int colors[] = {INK, GREEN, AMBER, MUTED};
    device_report_t report;
    device_report_read(&report, g->platform->width, g->platform->height);
    lv_obj_t *table = box(g, g->plate, 8, 0, 308, 396, PANEL);
    int y = 0;
    for(int i = 0; i < REPORT_ROWS; ++i) {
        const report_row_t *row = &report.rows[i];
        bool is_sid = (i == REPORT_SID);
        box(g, table, 0, y, 308, 1, i == 0 ? STEEL : EDGE);
        label(g, table, row->caption, NOTE, MUTED, 9, y+8, is_sid ? 32 : 65, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *value;
        const char *slash = (i == REPORT_MEMORY && report.mem_iommu_warn)
            ? strchr(row->value, '/') : NULL;
        if(slash) {
            char markup[112];
            int prefix = (int)(slash - row->value + 1);
            snprintf(markup, sizeof(markup), "%.*s#ffa11f %s#",
                     prefix, row->value, slash + 1);
            value = label(g, table, markup, BODY, INK,
                          80, y+6, 219, LV_TEXT_ALIGN_RIGHT);
            lv_label_set_recolor(value, true);
        } else if(is_sid) {
            value = label(g, table, row->value, NOTE, colors[row->status],
                          42, y+8, 257, LV_TEXT_ALIGN_RIGHT);
        } else {
            value = label(g, table, row->value, BODY, colors[row->status],
                          80, y+6, 219, LV_TEXT_ALIGN_RIGHT);
        }
        lv_obj_update_layout(value);
        int row_h = (is_sid ? 16 : 14) + lv_obj_get_height(value) * 360 / g->platform->width;
        y += LV_MAX(34, row_h);
    }
    box(g, table, 0, y, 308, 1, STEEL);
    place(g, table, 8, (396-y-1)/2, 308, y+1);
    lv_label_set_text(g->text, report.warning ? REPORT_WARNING : REPORT_PASSED);
    lv_obj_set_style_text_color(g->text, lv_color_hex(report.warning ? AMBER : colors[REPORT_OK]), 0);
}

static bool is_clock_valid(void)
{
    int automatic, offset;
    struct tm local;
    return device_clock_read(&local, &automatic, &offset);
}

static void close_pair_window(d1s_guide_t *g)
{
    if (g->pair_open) {
        (void)device_ble_pair_close();
        g->pair_open = false;
    }
    g->pair_confirming = false;
}

static void open_pair_window(d1s_guide_t *g)
{
    close_pair_window(g);
    g->pair_polled = lv_tick_get();
    if (device_ble_pair_open(&g->pair_info))
        g->pair_open = true;
}

static const char *pair_device_name(const d1s_guide_t *g)
{
    if (g->pair_info.name[0]) return g->pair_info.name;
    if (g->pair_info.default_name[0]) return g->pair_info.default_name;
    return "ePass Next";
}

static void draw_pair(d1s_guide_t *g)
{
    g->pair_qr = NULL;
    lv_obj_clean(g->plate);

    if (g->pair_confirming) {
        char pretty[16], peer[80];
        if (strlen(g->pair_code) == 6)
            snprintf(pretty, sizeof(pretty), "%.3s %.3s", g->pair_code, g->pair_code + 3);
        else
            snprintf(pretty, sizeof(pretty), "%s", g->pair_code);
        snprintf(peer, sizeof(peer), "请求设备：%s", g->pair_peer[0] ? g->pair_peer : "手机");
        label(g, g->plate, "核对蓝牙配对码", BODY, MUTED, 8, 42, 308, LV_TEXT_ALIGN_CENTER);
        label(g, g->plate, pretty, TITLE, AMBER, 8, 82, 308, LV_TEXT_ALIGN_CENTER);
        label(g, g->plate, peer, BODY, INK, 8, 144, 308, LV_TEXT_ALIGN_CENTER);
        label(g, g->plate, "确认手机显示相同 6 位数字", NOTE, MUTED, 8, 178, 308, LV_TEXT_ALIGN_CENTER);
        const char *const choices[] = {"拒绝", "确认配对"};
        for (int i = 0; i < 2; ++i) {
            int y = 236 + 56 * i;
            box(g, g->plate, 17, y, 290, 44, PANEL);
            if (i == g->pair_confirm_focus) box(g, g->plate, 17, y, 3, 44, AMBER);
            label(g, g->plate, choices[i], BODY, i == g->pair_confirm_focus ? AMBER : INK,
                  31, y + 10, 259, LV_TEXT_ALIGN_LEFT);
        }
        return;
    }

    char qr_url[160];
    bool has_qr = g->pair_open && device_ble_format_pair_url(&g->pair_info, qr_url, sizeof(qr_url));
    bool synced = (g->phone_paired || g->pair_bonds > 0) && is_clock_valid();
    const char *skip_text = synced ? "继续（已完成校时）" : "跳过，稍后在设置中配对";

    if (has_qr) {
        lv_obj_t *panel = box(g, g->plate, 60, 18, 204, 204, 0xffffff);
        g->pair_qr = lv_qrcode_create(panel);
        lv_qrcode_set_size(g->pair_qr, px(g, 180));
        lv_qrcode_set_dark_color(g->pair_qr, lv_color_black());
        lv_qrcode_set_light_color(g->pair_qr, lv_color_white());
        lv_qrcode_update(g->pair_qr, qr_url, (uint32_t)strlen(qr_url));
        lv_obj_center(g->pair_qr);

        char line1[96];
        snprintf(line1, sizeof(line1), "%s · 等待扫码配对", pair_device_name(g));
        label(g, g->plate, line1, BODY, INK, 8, 236, 308, LV_TEXT_ALIGN_CENTER);
        label(g, g->plate, g->pair_feedback ? g->pair_feedback : "未安装管理器时，扫码会自动打开下载页面",
              NOTE, g->pair_feedback ? AMBER : MUTED, 8, 264, 308, LV_TEXT_ALIGN_CENTER);
    } else if (g->pair_sync_waiting || g->phone_paired) {
        char peer[96];
        snprintf(peer, sizeof(peer), "已配对：%s", g->pair_peer[0] ? g->pair_peer : "手机");
        label(g, g->plate, peer, TITLE, GREEN, 8, 96, 308, LV_TEXT_ALIGN_CENTER);
        label(g, g->plate, g->pair_sync_waiting ? "正在同步手机时间…" : "蓝牙配对已完成",
              BODY, g->pair_sync_waiting ? AMBER : MUTED, 8, 154, 308, LV_TEXT_ALIGN_CENTER);
    } else {
        label(g, g->plate, "获取蓝牙配对码…", TITLE, INK, 8, 96, 308, LV_TEXT_ALIGN_CENTER);
        label(g, g->plate, g->pair_feedback ? g->pair_feedback : "请确认未开启飞行模式，将自动重试获取",
              NOTE, g->pair_feedback ? AMBER : MUTED, 8, 154, 308, LV_TEXT_ALIGN_CENTER);
    }

    box(g, g->plate, 17, 312, 290, 45, PANEL);
    box(g, g->plate, 17, 312, 3, 45, AMBER);
    label(g, g->plate, skip_text, BODY, AMBER, 31, 322, 259, LV_TEXT_ALIGN_LEFT);
}

static bool pair_key(d1s_guide_t *g, tutorial_key_t key)
{
    if (g->pair_sync_waiting) {
        if (key == TUTORIAL_KEY_ENTER || key == TUTORIAL_KEY_NEXT) {
            g->pair_sync_waiting = false;
            g->clock_skipped = is_clock_valid();
            g->page = g->clock_skipped ? PAGE_PLAYBACK : PAGE_CLOCK;
        } else if (key == TUTORIAL_KEY_BACK) {
            g->pair_sync_waiting = false;
            g->page = PAGE_HARDWARE;
        }
        return true;
    }
    if (g->pair_confirming) {
        if (key == TUTORIAL_KEY_PREV || key == TUTORIAL_KEY_NEXT) {
            g->pair_confirm_focus = g->pair_confirm_focus ? 0 : 1;
        } else if (key == TUTORIAL_KEY_BACK) {
            (void)device_ble_pair_confirm(g->pair_session_id, false);
            g->pair_confirming = false;
            g->pair_feedback = "已拒绝配对请求";
        } else if (key == TUTORIAL_KEY_ENTER) {
            bool accept = g->pair_confirm_focus == 1;
            bool ok = device_ble_pair_confirm(g->pair_session_id, accept);
            g->pair_confirming = false;
            if (accept && ok) {
                g->pair_open = false;
                g->phone_paired = true;
                g->pair_sync_waiting = true;
                g->pair_sync_since = lv_tick_get();
                g->pair_polled = g->pair_sync_since;
            } else {
                g->pair_feedback = accept ? "配对确认已过期，正在重新获取" : "已拒绝配对请求";
            }
        }
        draw_pair(g);
        return true;
    }

    g->pair_feedback = NULL;
    if (key == TUTORIAL_KEY_PREV || key == TUTORIAL_KEY_BACK) {
        close_pair_window(g);
        return false;
    }
    if (key == TUTORIAL_KEY_ENTER || key == TUTORIAL_KEY_NEXT) {
        close_pair_window(g);
        if ((g->phone_paired || g->pair_bonds > 0) && is_clock_valid()) {
            g->clock_skipped = true;
            g->page = PAGE_PLAYBACK;
            return true;
        }
        g->clock_skipped = false;
        return false;
    }
    return true;
}

static void pair_tick(d1s_guide_t *g)
{
    if (g->pair_sync_waiting) {
        if (lv_tick_elaps(g->pair_polled) < 150) return;
        g->pair_polled = lv_tick_get();
        if (is_clock_valid() && lv_tick_elaps(g->pair_sync_since) >= 350) {
            g->pair_sync_waiting = false;
            g->clock_skipped = true;
            g->page = PAGE_PLAYBACK;
        } else if (lv_tick_elaps(g->pair_sync_since) >= 3500) {
            g->pair_sync_waiting = false;
            g->clock_skipped = false;
            g->page = PAGE_CLOCK;
        }
        return;
    }

    if (g->phone_paired) return;

    if (!g->pair_open) {
        if (lv_tick_elaps(g->pair_polled) < 1500) return;
        open_pair_window(g);
        if (g->pair_open) {
            g->pair_feedback = NULL;
            draw_pair(g);
        }
        return;
    }

    if (lv_tick_elaps(g->pair_polled) < 350) return;
    g->pair_polled = lv_tick_get();

    device_ble_pair_status_t st;
    if (!device_ble_pair_status(&st)) return;

    if (st.state == DEVICE_BLE_CONFIRM) {
        if (!g->pair_confirming || g->pair_session_id != st.session_id) {
            g->pair_confirming = true;
            g->pair_session_id = st.session_id;
            snprintf(g->pair_code, sizeof(g->pair_code), "%s", st.code);
            snprintf(g->pair_peer, sizeof(g->pair_peer), "%s",
                     st.client_name[0] ? st.client_name : "手机");
            g->pair_confirm_focus = 1;
            draw_pair(g);
        }
    } else if (st.state == DEVICE_BLE_PAIRED) {
        g->pair_open = false;
        g->pair_confirming = false;
        g->phone_paired = true;
        snprintf(g->pair_peer, sizeof(g->pair_peer), "%s",
                 st.client_name[0] ? st.client_name : "手机");
        g->pair_sync_waiting = true;
        g->pair_sync_since = lv_tick_get();
        g->pair_polled = g->pair_sync_since;
        draw_pair(g);
    } else if (st.state == DEVICE_BLE_IDLE) {
        g->pair_open = false;
        bool was_confirming = g->pair_confirming;
        g->pair_confirming = false;
        open_pair_window(g);
        char qr_url[160];
        if (g->pair_open && !was_confirming && g->pair_qr &&
            device_ble_format_pair_url(&g->pair_info, qr_url, sizeof(qr_url))) {
            lv_qrcode_update(g->pair_qr, qr_url, (uint32_t)strlen(qr_url));
        } else {
            draw_pair(g);
        }
    } else if (g->pair_confirming) {
        g->pair_confirming = false;
        draw_pair(g);
    }
}

static void draw_clock(d1s_guide_t *g)
{
    lv_obj_clean(g->plate);
    char text[38] = "--:--";
    if (g->clock_editing) {
        const struct tm *draft = &g->clock_draft;
        const char *const fields[] = {"年", "月", "日", "时", "分", "保存"};
        snprintf(text, sizeof(text), "%04d-%02d-%02d  %02d:%02d", draft->tm_year + 1900,
                 draft->tm_mon + 1, draft->tm_mday, draft->tm_hour, draft->tm_min);
        label(g, g->plate, text, TITLE, INK, 8, 76, 308, LV_TEXT_ALIGN_CENTER);
        label(g, g->plate, fields[g->clock_field], TITLE, AMBER, 8, 164, 308, LV_TEXT_ALIGN_CENTER);
        label(g, g->plate, g->clock_field == CLOCK_SAVE ? "轻触保存，长按取消" : "滑动调整，轻触下一项，长按取消",
              NOTE, MUTED, 8, 219, 308, LV_TEXT_ALIGN_CENTER);
        int offset = abs(g->clock_offset);
        snprintf(text, sizeof(text), "UTC%c%02d:%02d", g->clock_offset < 0 ? '-' : '+', offset / 60, offset % 60);
        label(g, g->plate, text, NOTE, MUTED, 8, 255, 308, LV_TEXT_ALIGN_CENTER);
    } else {
        struct tm local;
        if (device_clock_read(&local, &g->clock_automatic, &g->clock_offset))
            strftime(text, sizeof(text), "%Y-%m-%d  %H:%M", &local);
        g->clock_value = label(g, g->plate, text, TITLE, INK, 8, 42, 308, LV_TEXT_ALIGN_CENTER);
        const char *choices[] = {g->clock_automatic < 0 ? "自动校时  —" : g->clock_automatic ? "自动校时  开" : "自动校时  关",
                                "手动设置", "继续"};
        for (int i = 0; i <= CLOCK_NEXT; ++i) {
            int y = 112 + 58 * i;
            box(g, g->plate, 17, y, 290, 45, PANEL);
            if (i == g->clock_focus) box(g, g->plate, 17, y, 3, 45, AMBER);
            label(g, g->plate, choices[i], BODY, i == g->clock_focus ? AMBER : INK,
                  31, y + 10, 259, LV_TEXT_ALIGN_LEFT);
        }
    }
    if (g->clock_feedback)
        label(g, g->plate, g->clock_feedback, NOTE, INK, 12, 313, 300, LV_TEXT_ALIGN_CENTER);
    g->clock_checked = lv_tick_get();
}

static bool clock_key(d1s_guide_t *g, tutorial_key_t key)
{
    g->clock_feedback = NULL;
    if (!g->clock_editing) {
        if (key == TUTORIAL_KEY_BACK || (key == TUTORIAL_KEY_ENTER && g->clock_focus == CLOCK_NEXT))
            return false;
        if (key == TUTORIAL_KEY_PREV || key == TUTORIAL_KEY_NEXT) {
            int step = key == TUTORIAL_KEY_PREV ? -1 : 1;
            g->clock_focus = LV_CLAMP(CLOCK_AUTO, g->clock_focus + step, CLOCK_NEXT);
        } else if (key == TUTORIAL_KEY_ENTER && g->clock_focus == CLOCK_AUTO) {
            if (!device_clock_toggle_auto()) g->clock_feedback = "无法修改自动校时，请重试。";
        } else if (key == TUTORIAL_KEY_ENTER) {
            if (!device_clock_read(&g->clock_draft, &g->clock_automatic, &g->clock_offset))
                g->clock_draft = (struct tm){.tm_year = atoi(&__DATE__[7]) - 1900, .tm_mday = 1};
            g->clock_field = CLOCK_YEAR;
            g->clock_editing = true;
        }
    } else if (key == TUTORIAL_KEY_BACK) {
        g->clock_editing = false;
    } else if (key == TUTORIAL_KEY_ENTER) {
        if (g->clock_field != CLOCK_SAVE) ++g->clock_field;
        else if (device_clock_set(&g->clock_draft, g->clock_offset)) {
            g->clock_editing = false;
            g->clock_feedback = "日期和时间已保存。";
        } else g->clock_feedback = "无法保存时间，请重试。";
    } else if (key == TUTORIAL_KEY_PREV || key == TUTORIAL_KEY_NEXT) {
        struct tm *draft = &g->clock_draft;
        int step = key == TUTORIAL_KEY_PREV ? -1 : 1;
        switch (g->clock_field) {
        case CLOCK_YEAR: draft->tm_year = LV_CLAMP(120, draft->tm_year + step, 199); break;
        case CLOCK_MONTH: draft->tm_mon = LV_CLAMP(0, draft->tm_mon + step, 11); break;
        case CLOCK_DAY: draft->tm_mday = LV_CLAMP(1, draft->tm_mday + step, 31); break;
        case CLOCK_HOUR: draft->tm_hour = (draft->tm_hour + step + 24) % 24; break;
        case CLOCK_MINUTE: draft->tm_min = (draft->tm_min + step + 60) % 60; break;
        case CLOCK_SAVE: g->clock_field = CLOCK_MINUTE; break;
        }
        static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        int max_day = days[draft->tm_mon] + (draft->tm_mon == 1 && draft->tm_year % 4 == 0);
        draft->tm_mday = LV_MIN(draft->tm_mday, max_day);
    }
    draw_clock(g);
    return true;
}

static void show(d1s_guide_t *g)
{
    const guide_page_t *page = &pages[g->page];
    if(g->page != PAGE_PAIR) {
        close_pair_window(g);
        g->pair_sync_waiting = false;
    }
    g->pair_qr = NULL;
    lv_obj_clean(g->plate);
    lv_label_set_text(g->text, page->text);
    lv_obj_set_style_text_color(g->text, lv_color_hex(INK), 0);
    if(page->image) picture(g, g->plate, page->image, 54, 6, 216, 384);
    else if(g->page == PAGE_CONTROLS) controls(g);
    else if(g->page == PAGE_HARDWARE) specs(g);
    else if(g->page == PAGE_PAIR) {
        g->pair_confirming = false;
        g->pair_confirm_focus = 1;
        g->pair_sync_waiting = false;
        g->pair_feedback = NULL;
        g->pair_bonds = device_ble_bond_count();
        open_pair_window(g);
        draw_pair(g);
    }
    else if(g->page == PAGE_CLOCK) {
        g->clock_focus = CLOCK_NEXT;
        g->clock_editing = false;
        g->clock_feedback = NULL;
        draw_clock(g);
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

static int intro_ease(int elapsed, int start, int duration)
{
    int t = LV_CLAMP(0, (elapsed - start) * 255 / duration, 255);
    return t * t * (765 - 2*t) / (255*255);
}

typedef struct {
    d1s_guide_t *guide;
    lv_layer_t *layer;
    lv_area_t bounds;
} intro_graphics_t;

static lv_point_precise_t intro_point(const intro_graphics_t *gfx, int x, int y)
{
    return (lv_point_precise_t){gfx->bounds.x1 + px(gfx->guide, x),
                                gfx->bounds.y1 + px(gfx->guide, y)};
}

static void intro_line(const intro_graphics_t *gfx, int x, int y, int ex, int ey,
                       int width, int color, int opacity)
{
    opacity = opacity * gfx->guide->intro_ink / 255;
    if(!opacity) return;
    const lv_point_precise_t a = intro_point(gfx, x, y), b = intro_point(gfx, ex, ey);
    int margin = px(gfx->guide, width);
    const lv_area_t *clip = &gfx->layer->_clip_area;
    if(LV_MAX(a.x, b.x) + margin < clip->x1 || LV_MIN(a.x, b.x) - margin > clip->x2 ||
       LV_MAX(a.y, b.y) + margin < clip->y1 || LV_MIN(a.y, b.y) - margin > clip->y2) return;
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.p1 = a;
    line.p2 = b;
    line.width = px(gfx->guide, width);
    line.color = lv_color_hex(color);
    line.opa = opacity;
    lv_draw_line(gfx->layer, &line);
}

typedef struct { int16_t x, y; } pass_point_t;
static const pass_point_t left_edge[] = {{56,0},{0,0},{0,219},{56,219}};
static const pass_point_t right_edge[] = {{56,0},{111,0},{111,19},{108,22},
    {108,118},{111,121},{111,215},{107,219},{56,219}};

// 两束描边从挂绳孔上方分开，在底边相遇。按距离取样，让长边与小切角的笔速一致。
static void trace_edge(const intro_graphics_t *gfx, const pass_point_t *points,
                       size_t count, int distance, int opacity)
{
    for(size_t i = 1; i < count && distance > 0; ++i) {
        pass_point_t a = points[i-1], b = points[i];
        int dx = b.x - a.x, dy = b.y - a.y;
        int length = LV_MAX(abs(dx), abs(dy));
        int end = LV_MIN(distance, length);
        int tail = LV_CLAMP(0, distance - 19, length);
        int x = a.x + dx * end / length, y = a.y + dy * end / length;
        intro_line(gfx, 6+a.x, 2+a.y, 6+x, 2+y, 1, 0x508a9c, opacity);
        if(tail < end)
            intro_line(gfx, 6+a.x+dx*tail/length, 2+a.y+dy*tail/length,
                       6+x, 2+y, 2, 0xb7fcff, opacity);
        distance -= length;
    }
}

static int scan_rows(int ms)
{
    return 220 * intro_ease(ms, 550, 1150) / 255;
}

static void draw_pass_reader(lv_event_t *event)
{
    d1s_guide_t *g = lv_event_get_user_data(event);
    intro_graphics_t gfx = {.guide = g, .layer = lv_event_get_layer(event)};
    lv_obj_get_coords(g->pass_view, &gfx.bounds);
    int ms = g->intro_ms;
    int rows = scan_rows(ms);
    int x = gfx.bounds.x1 + px(g, 6), y = gfx.bounds.y1 + px(g, 2);
    const lv_area_t *clip = &gfx.layer->_clip_area;
    if(rows && x <= clip->x2 && x + px(g,112) > clip->x1 &&
       y <= clip->y2 && y + px(g,rows) > clip->y1) {
        lv_draw_image_dsc_t card;
        lv_draw_image_dsc_init(&card);
        lv_obj_init_draw_image_dsc(g->pass_view, LV_PART_MAIN, &card);
        card.src = g->pass_path;
        card.pivot = (lv_point_t){0, 0};
        card.scale_x = card.scale_y = g->platform->width * LV_SCALE_NONE / 720;
        lv_area_t portion = {x, y, x + 223, y + rows*2 - 1};
        lv_draw_image(gfx.layer, &card, &portion);
    }
    int distance = 332 * intro_ease(ms, 0, 980) / 255;
    int opacity = 255 - intro_ease(ms, 1080, 600);
    trace_edge(&gfx, left_edge, sizeof(left_edge)/sizeof(*left_edge), distance, opacity);
    trace_edge(&gfx, right_edge, sizeof(right_edge)/sizeof(*right_edge), distance, opacity);

    if(rows > 0 && rows < 220) {
        int y = 2 + rows;
        int light = intro_ease(ms, 550, 180) * (255 - intro_ease(ms, 1490, 210)) / 255;
        intro_line(&gfx, 6, y-2, 117, y-2, 4, 0x53cce0, light/4);
        intro_line(&gfx, 3, y, 120, y, 1, 0xc3ffff, light);
        intro_line(&gfx, 0, y, 4, y, 2, 0xefffff, light);
        intro_line(&gfx, 119, y, 123, y, 2, 0xefffff, light);
    }
}

static void invalidate_pass(d1s_guide_t *g, int x, int y, int w, int h)
{
    lv_area_t area;
    lv_obj_get_coords(g->pass_view, &area);
    area.x1 += px(g, x);
    area.y1 += px(g, y);
    area.x2 = area.x1 + px(g, w) - 1;
    area.y2 = area.y1 + px(g, h) - 1;
    lv_obj_invalidate_area(g->pass_view, &area);
}

static void intro_draw(d1s_guide_t *g, uint32_t elapsed)
{
    int ms = (int)LV_MIN(elapsed, 2400U);
    if(ms == g->intro_ms) return;
    int old_ms = g->intro_ms;
    g->intro_ms = ms;
    int old_head = 332 * intro_ease(old_ms, 0, 980) / 255;
    int head = 332 * intro_ease(ms, 0, 980) / 255;
    if(old_head != head) {
        const pass_point_t *edges[] = {left_edge, right_edge};
        const size_t counts[] = {sizeof(left_edge)/sizeof(*left_edge),
                                 sizeof(right_edge)/sizeof(*right_edge)};
        for(size_t edge = 0; edge < sizeof(edges)/sizeof(*edges); ++edge) {
            int offset = 0;
            for(size_t i = 1; i < counts[edge] && offset < head; ++i) {
                pass_point_t a = edges[edge][i-1], b = edges[edge][i];
                int dx = b.x-a.x, dy = b.y-a.y;
                int length = LV_MAX(abs(dx), abs(dy));
                int begin = LV_CLAMP(0, old_head-19-offset, length);
                int end = LV_CLAMP(0, head-offset, length);
                if(begin < end) {
                    int x1 = 6+a.x+dx*begin/length, x2 = 6+a.x+dx*end/length;
                    int y1 = 2+a.y+dy*begin/length, y2 = 2+a.y+dy*end/length;
                    invalidate_pass(g, LV_MIN(x1,x2)-2, LV_MIN(y1,y2)-2,
                                    abs(x2-x1)+5, abs(y2-y1)+5);
                }
                offset += length;
            }
        }
    }
    if(intro_ease(ms, 1080, 600) != intro_ease(old_ms, 1080, 600)) {
        invalidate_pass(g, 4, 0, 116, 5);
        invalidate_pass(g, 4, 5, 6, 213);
        invalidate_pass(g, 107, 5, 13, 213);
        invalidate_pass(g, 4, 218, 116, 7);
    }
    int old_rows = scan_rows(old_ms), rows = scan_rows(ms);
    if(rows != old_rows || (rows > 0 && rows < 220 &&
       (ms < 750 || ms > 1480))) {
        int top = LV_MAX(0, old_rows-4);
        invalidate_pass(g, 0, top, 124, rows+5-top);
    }
    int title = intro_ease(ms, 1390, 530);
    int brand = intro_ease(ms, 1160, 490);
    if(old_ms < 0 || title != intro_ease(old_ms, 1390, 530)) {
        lv_obj_set_style_text_opa(g->intro_title, title, 0);
        lv_obj_set_y(g->intro_title, px(g, 410 + 10*(255-title)/255));
    }
    if(old_ms < 0 || brand != intro_ease(old_ms, 1160, 490))
        lv_obj_set_style_image_opa(g->intro_logo, brand, 0);
}

static void start_intro(d1s_guide_t *g)
{
    g->intro = box(g, g->chrome, 0, 0, 360, 640, 0x000000);
    g->pass_view = box(g, g->intro, 118, 98, 124, 226, 0x000000);
    lv_obj_set_style_bg_opa(g->pass_view, LV_OPA_TRANSP, 0);
    snprintf(g->pass_path, sizeof(g->pass_path), "A:%s/assets/d1s/pass-terminal.png", g->base_dir);
    lv_obj_add_event_cb(g->pass_view, draw_pass_reader, LV_EVENT_DRAW_POST, g);
    g->intro_logo = picture(g, g->intro, "epass-next.png", 115, 331, 130, 65);
    g->intro_title = label(g, g->intro, "欢迎使用", TITLE, 0xf3fafc,
                           0, 410, 360, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_style_text_letter_space(g->intro_title, px(g, 2), 0);
    g->intro_ms = -1;
    intro_draw(g, 0);
}

#ifdef QUICK_START_INTRO_VIDEO
static void start_video(d1s_guide_t *g)
{
    tutorial_platform_t *p = g->platform;
    if(!tutorial_platform_chrome_alpha(p, 255)) return;
    char path[320];
    snprintf(path, sizeof(path), "%s/assets/d1s/welcome.mp4", g->base_dir);
    g->video = intro_video_start(p, path);
    if(!g->video) return;
    if(!tutorial_platform_chrome_alpha(p, 0)) {
        if(intro_video_restore_page(g->video)) g->video = NULL;
        else p->display_failed = true;
        return;
    }
}

static void return_video_plane(d1s_guide_t *g)
{
    if(!g->video) return;
    tutorial_platform_t *p = g->platform;
    uint32_t elapsed = lv_tick_elaps(g->intro_start);
    if(!g->video_tail_ready) {
        // 中途轻触时，用当前位置的画面承接渐变。
        g->intro_ms = -1;
        intro_draw(g, elapsed);
        lv_obj_invalidate(g->intro);
        lv_refr_now(p->chrome_display);
    }
    if(!tutorial_platform_chrome_alpha(p, 255)) lv_refr_now(p->chrome_display);
    if(intro_video_restore_page(g->video)) g->video = NULL;
    else p->display_failed = true;
}
#endif

static void reveal_lesson(d1s_guide_t *g)
{
    if(g->reveal != REVEAL_IDLE) return;
#ifdef QUICK_START_INTRO_VIDEO
    return_video_plane(g);
#endif
    bool plane = tutorial_platform_chrome_alpha(g->platform, 255);
    g->reveal = plane ? REVEAL_PLANE : REVEAL_SOFTWARE;
    g->platform->transitioning = plane;
    g->reveal_start = lv_tick_get();
}

static void finish_reveal(d1s_guide_t *g)
{
    g->reveal = REVEAL_IDLE;
    g->platform->transitioning = false;
    if(g->platform->chrome_display)
        lv_timer_set_period(lv_display_get_refr_timer(g->platform->chrome_display), LV_DEF_REFR_PERIOD);
    tutorial_platform_enable_page_shade(g->platform);
}

static void reveal_tick(d1s_guide_t *g)
{
    uint32_t elapsed = lv_tick_elaps(g->reveal_start);
    if(g->reveal == REVEAL_CHROME) {
        int alpha = intro_ease((int)LV_MIN(elapsed, 160U), 0, 160);
        if(!tutorial_platform_chrome_alpha(g->platform, alpha) || elapsed >= 160)
            finish_reveal(g);
        return;
    }
    if(g->reveal == REVEAL_PLANE) {
        int alpha = 255 - intro_ease((int)LV_MIN(elapsed, 560U), 0, 560);
        if(tutorial_platform_chrome_alpha(g->platform, alpha)) {
            if(alpha == 0) {
                // VI 层已显示第一课，趁前景透明换上教学页眉和触控条。
                lv_obj_delete(g->intro);
                g->intro = NULL;
                lv_refr_now(g->platform->chrome_display);
                g->reveal = REVEAL_CHROME;
                g->reveal_start = lv_tick_get();
            }
            return;
        }
        g->reveal = REVEAL_SOFTWARE;
        g->platform->transitioning = false;
    }
    if(elapsed >= 680) {
        lv_obj_delete(g->intro);
        g->intro = NULL;
        finish_reveal(g);
        return;
    }
    int t = (int)elapsed;
    int ink = 255 - intro_ease(t, 0, 420);
    if(ink != g->intro_ink) {
        g->intro_ink = ink;
        lv_obj_invalidate(g->pass_view);
    }
    lv_obj_set_style_opa(g->intro, 255 - intro_ease(t, 0, 680), 0);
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
    g->intro_ink = 255;
    start_intro(g);
    if(platform->chrome_display) {
        lv_timer_set_period(lv_display_get_refr_timer(platform->chrome_display), 16);
        platform->transitioning = true;
    }
    // 先提交全屏黑场，避免两个显示面的首次刷新露出底下的教学。
    lv_refr_now(platform->chrome_display ? platform->chrome_display : platform->display);
    if(platform->chrome_display) lv_refr_now(platform->display);
    return g;
}

bool d1s_guide_handle_key(d1s_guide_t *g, tutorial_key_t key)
{
    if(g->intro || g->reveal != REVEAL_IDLE) {
        if(key == TUTORIAL_KEY_ENTER || key == TUTORIAL_KEY_NEXT) reveal_lesson(g);
        return false;
    }
    if(key == TUTORIAL_KEY_NONE && !g->exit_requested) return false;
    if(key == TUTORIAL_KEY_ENTER && g->page == PAGE_COUNT-1) g->exit_requested = true;
    if(g->exit_requested) {
        if(g->phase != STILL || g->shown != g->page) return false;
        if(!g->exit_started) {
            g->exit_started = true;
            g->platform->transitioning = true;
            if(!tutorial_platform_exit_alpha(g->platform, 255))
                g->exit_cover = box(g, g->chrome, 0, 0, 360, 640, 0);
            g->exit_start = lv_tick_get();
        }
        uint32_t ms = LV_MIN(lv_tick_elaps(g->exit_start), 400U);
        int cover = intro_ease((int)ms, 0, 400);
        if(!g->exit_cover && tutorial_platform_exit_alpha(g->platform, 255-cover))
            return ms == 400;
        if(!g->exit_cover) g->exit_cover = box(g, g->chrome, 0, 0, 360, 640, 0);
        lv_obj_set_style_bg_opa(g->exit_cover, cover, 0);
        if(ms == 400) lv_refr_now(g->platform->chrome_display ?
                                  g->platform->chrome_display : g->platform->display);
        return ms == 400;
    }
    if(g->page == PAGE_PAIR && g->shown == PAGE_PAIR && pair_key(g, key)) return false;
    if(g->page == PAGE_CLOCK && g->shown == PAGE_CLOCK && clock_key(g, key)) return false;
    if((key == TUTORIAL_KEY_NEXT || key == TUTORIAL_KEY_ENTER) && g->page < PAGE_COUNT-1)
        ++g->page;
    if((key == TUTORIAL_KEY_PREV || key == TUTORIAL_KEY_BACK) && g->page > 0) {
        if(g->page == PAGE_PLAYBACK && g->clock_skipped) g->page = PAGE_PAIR;
        else --g->page;
    }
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
    const int travel = g->direction * px(g, 18);
    const uint32_t duration = g->phase == LEAVING ? 175 : 225;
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
            position_page(g, g->direction * px(g, 18), 0);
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
    if(g->exit_started) return;
    if(g->reveal != REVEAL_IDLE) {
        reveal_tick(g);
        return;
    }
    if(g->intro) {
        if(!g->intro_started) {
#ifdef QUICK_START_INTRO_VIDEO
            start_video(g);
#endif
            g->intro_start = lv_tick_get();
            g->intro_started = true;
        }
        uint32_t ms = lv_tick_elaps(g->intro_start);
#ifdef QUICK_START_INTRO_VIDEO
        if(g->video) {
            if(ms >= 2400) reveal_lesson(g);
            else if(!g->video_tail_ready) {
                if(intro_video_step(g->video, ms) != 0) reveal_lesson(g);
                else if(ms >= 1970) {
                    // Logo 和文字已落定；在这段静止停留里备好接替 VI 的前景。
                    intro_draw(g, 2400);
                    lv_refr_now(g->platform->chrome_display);
                    g->video_tail_ready = true;
                }
            }
            return;
        }
#endif
        if(ms >= 2400) reveal_lesson(g);
        else intro_draw(g, ms);
        return;
    }
    media_touch_update(&g->feedback, &g->platform->input);
    transition_tick(g);
    if(g->page == PAGE_PAIR && g->shown == PAGE_PAIR && g->phase == STILL)
        pair_tick(g);
    if(g->page == PAGE_CLOCK && g->shown == PAGE_CLOCK && !g->clock_editing &&
       lv_tick_elaps(g->clock_checked) >= 500) {
        int automatic, offset;
        struct tm local;
        bool valid = device_clock_read(&local, &automatic, &offset);
        char text[38] = "--:--";
        if (valid) strftime(text, sizeof(text), "%Y-%m-%d  %H:%M", &local);
        if (g->clock_automatic != automatic) draw_clock(g);
        else if (strcmp(lv_label_get_text(g->clock_value), text)) lv_label_set_text(g->clock_value, text);
        g->clock_checked = lv_tick_get();
    }
}

void d1s_guide_destroy(d1s_guide_t *g)
{
    close_pair_window(g);
#ifdef QUICK_START_INTRO_VIDEO
    if(g->video) intro_video_destroy(g->video);
#endif
    if(g->chrome) lv_obj_delete(g->chrome);
    if(g->root) lv_obj_delete(g->root);
    for(int i = 0; i < FONT_COUNT; ++i)
        if(g->fonts[i]) lv_freetype_font_delete(g->fonts[i]);
    free(g);
}
