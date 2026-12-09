#include "epnetwork_ui.h"
#include "epnetwork.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum page { MENU, NETWORKS, SSID, PASSWORD, CODE };
enum operation { REFRESH, SCAN, CREATE_AP, JOIN, STOP, ISSUE_PAIR };
enum code_mode { PAIR_CODE, WIFI_CODE, DEVICE_CODE };
enum menu_item { MENU_SCAN, MENU_MANUAL, MENU_AP, MENU_QR, MENU_STOP, MENU_EXIT };

struct epnetwork_ui {
    media_ui_t media;
    lv_obj_t *root, *title, *summary, *notice, *hint, *qr_frame, *qr;
    lv_font_t *font, *heading;
    media_picker_t picker;
    enum page page;
    int selected, group, count;
    bool uppercase, working, status_valid, password_required, pending_tap;
    bool setup, requested, pair_failed;
    enum code_mode code;
    char ssid[33], password[64], qr_payload[EPNETWORK_PAIR_QR_MAX];
    char pair_payload[EPNETWORK_PAIR_QR_MAX], next_pair[EPNETWORK_PAIR_QR_MAX];
    epnetwork_status_t status;
    epnetwork_ap_t aps[EPNETWORK_MAX_APS];
    pthread_t thread;
    atomic_bool finished;
    enum operation job;
    int result, status_result;
    epnetwork_status_t next_status;
    uint32_t refreshed, issued_at;
};

static const char *const menu[] = {
    "扫描局域网", "手动输入网络", "新建热点", "查看连接二维码", "断开 Wi-Fi", "退出",
};

static int px(const epnetwork_ui_t *view, int n) { return media_px(&view->media, n); }

static int menu_item(const epnetwork_ui_t *view, int index)
{
    return view->setup && index >= MENU_QR ? index + 1 : index;
}

static void *perform(void *opaque)
{
    epnetwork_ui_t *view = opaque;
    switch (view->job) {
    case REFRESH: view->result = 0; break;
    case SCAN: view->result = epnetwork_scan(view->aps, EPNETWORK_MAX_APS); break;
    case CREATE_AP: view->result = epnetwork_start_ap(); break;
    case JOIN: view->result = epnetwork_join(view->ssid, view->password); break;
    case STOP: view->result = epnetwork_stop(); break;
    case ISSUE_PAIR: view->result = epnetwork_pair_qr(view->next_pair, sizeof(view->next_pair)); break;
    }
    view->status_result = epnetwork_status(&view->next_status);
    atomic_store(&view->finished, true);
    return NULL;
}

static bool start(epnetwork_ui_t *view, enum operation job)
{
    view->job = job;
    view->refreshed = lv_tick_get();
    atomic_store(&view->finished, false);
    view->working = pthread_create(&view->thread, NULL, perform, view) == 0;
    if (!view->working) lv_label_set_text(view->notice, "无法启动网络操作");
    return view->working;
}

static void switch_page(epnetwork_ui_t *view, enum page page)
{
    view->page = page;
    view->selected = view->picker.first = 0;
    view->group = -1;
    if (page == CODE) {
        view->code = PAIR_CODE;
        view->pair_failed = false;
    }
    if (page == MENU) view->requested = false;
    lv_label_set_text(view->notice, "");
}

static int key_group(int i)
{
    if (i < MEDIA_KEYBOARD_TAB) return i;
    return i + 1;
}

static const char *item_label(void *opaque, int index, char *buffer, size_t size)
{
    epnetwork_ui_t *view = opaque;
    if (view->page == MENU) {
        int item = menu_item(view, index);
        return view->setup && item == MENU_EXIT ? "返回无线副屏" : menu[item];
    }
    if (view->page == NETWORKS) {
        if (index == view->count) return "手动输入网络";
        const epnetwork_ap_t *ap = &view->aps[index];
        snprintf(buffer, size, "%s  %d dBm", ap->ssid, ap->rssi);
        return buffer;
    }
    if (view->group >= 0) {
        snprintf(buffer, size, "%c", media_keyboard_char(view->group, index, view->uppercase));
        return buffer;
    }
    if (!index) return view->page == SSID ? "下一步" : "连接";
    return media_keyboard_group_label(key_group(index), view->uppercase, buffer, size);
}

static int items(const epnetwork_ui_t *view)
{
    switch (view->page) {
    case MENU: return MENU_EXIT + 1 - view->setup;
    case NETWORKS: return view->count + 1;
    case CODE: return 0;
    default: return view->group < 0 ? media_keyboard_group_count() - 1 :
                                    media_keyboard_char_count(view->group);
    }
}

static void render(epnetwork_ui_t *view)
{
    const epnetwork_status_t *status = &view->status;
    const char *title = "无线网络";
    const char *hint = "滑动选择 · 轻触确认 · 长按返回";
    char summary[176] = "";
    bool qr_ready = false;
    if (view->page == SSID) {
        title = "输入网络名称";
        snprintf(summary, sizeof(summary), "%s", *view->ssid ? view->ssid : "使用字符菜单输入 SSID");
    } else if (view->page == PASSWORD) {
        title = "输入 Wi-Fi 密码";
        snprintf(summary, sizeof(summary), "%s\n密码  %s", view->ssid,
                 *view->password ? view->password : view->password_required ? "请选择字符" : "开放网络留空");
    } else if (view->page == NETWORKS) {
        title = "选择 2.4 GHz 网络";
        if (!view->count) strcpy(summary, "未发现附近网络，可手动输入。");
    } else if (view->page == CODE) {
        title = "连接信息";
        if (view->status_valid && status->state == EPNETWORK_READY) {
            char payload[EPNETWORK_PAIR_QR_MAX];
            if (view->setup) {
                snprintf(summary, sizeof(summary), "%s\n%s", status->ssid, status->url);
            } else if (view->code == PAIR_CODE) {
                strcpy(payload, view->pair_payload);
                qr_ready = *payload != 0;
                snprintf(summary, sizeof(summary), "%s\n%s", status->ssid, status->url);
                hint = "滑动刷新配对码 · 轻触切换二维码";
            } else if (view->code == WIFI_CODE) {
                qr_ready = epnetwork_wifi_qr(status, payload, sizeof(payload)) >= 0;
                snprintf(summary, sizeof(summary), "%s\n密码  %s", status->ssid, status->ap_password);
                hint = "扫码加入热点 · 轻触切换到设备链接";
            } else {
                snprintf(payload, sizeof(payload), "%s", status->url);
                qr_ready = *payload != 0;
                snprintf(summary, sizeof(summary), "%s\n%s", status->ssid, status->url);
                hint = "打开设备链接 · 轻触返回配对码";
            }
            if (qr_ready && strcmp(view->qr_payload, payload)) {
                qr_ready = lv_qrcode_update(view->qr, payload, strlen(payload)) == LV_RESULT_OK;
                if (qr_ready) strcpy(view->qr_payload, payload);
            }
        } else {
            const char *message = "等待 Wi-Fi 就绪…";
            if (view->status_valid && status->state == EPNETWORK_DOWN) message = "Wi-Fi 已关闭。";
            if (view->status_valid && status->state == EPNETWORK_FAILED) message = "连接失败，请检查密码和信号。";
            snprintf(summary, sizeof(summary), "%s", message);
        }
    } else if (!view->status_valid) {
        strcpy(summary, "正在读取无线状态…");
    } else {
        static const char *const state[] = {"Wi-Fi 已关闭", "正在连接", "已连接", "连接失败"};
        snprintf(summary, sizeof(summary), "%s%s%s", state[status->state],
                 *status->ssid ? "  ·  " : "", status->ssid);
    }
    lv_label_set_text(view->title, title);
    lv_label_set_text(view->summary, summary);
    lv_label_set_text(view->hint, hint);
    lv_obj_set_y(view->notice, px(view, view->page == PASSWORD ? 472 : 413));
    media_visible(view->qr_frame, qr_ready);
    media_picker_show(&view->picker, &view->media, 338, view->page == PASSWORD ? 216 : 158,
                      316, items(view), view->selected, item_label, view);
}

static void complete(epnetwork_ui_t *view)
{
    pthread_join(view->thread, NULL);
    view->working = false;
    view->refreshed = lv_tick_get();
    const epnetwork_status_t *next = &view->next_status;
    bool same_network = view->status_valid && view->status_result == 0 &&
                        next->state == EPNETWORK_READY && view->status.mode == next->mode &&
                        !strcmp(view->status.url, next->url) && !strcmp(view->status.token, next->token);
    if (!same_network) {
        view->pair_payload[0] = 0;
        view->pair_failed = false;
    }
    view->status_valid = view->status_result == 0;
    if (view->status_valid) view->status = *next;
    if (view->result < 0) {
        if (view->job == ISSUE_PAIR) {
            view->pair_failed = true;
            lv_label_set_text_fmt(view->notice, "无法生成配对码（%d）", -view->result);
        } else if (view->result == -EBUSY && view->job == SCAN)
            lv_label_set_text(view->notice, "请先断开热点或退出无线副屏，再扫描。");
        else if (view->result == -EINVAL && view->job == JOIN)
            lv_label_set_text(view->notice, "密码须为 8–63 字节，开放网络留空。");
        else lv_label_set_text_fmt(view->notice, "操作失败（%d）", -view->result);
    } else if (view->job == SCAN) {
        view->count = view->result;
        switch_page(view, NETWORKS);
    } else if (view->job == CREATE_AP || view->job == JOIN) {
        memset(view->password, 0, sizeof(view->password));
        switch_page(view, CODE);
        view->requested = true;
    } else if (view->job == ISSUE_PAIR && same_network) {
        strcpy(view->pair_payload, view->next_pair);
        view->issued_at = lv_tick_get();
        lv_label_set_text(view->notice, "");
    } else if (view->job == STOP) {
        switch_page(view, MENU);
    } else if (view->status_result < 0 && !view->status_valid) {
        lv_label_set_text_fmt(view->notice, "无法读取无线状态（%d）", -view->status_result);
    }
    render(view);
}

static void manual_network(epnetwork_ui_t *view)
{
    view->ssid[0] = view->password[0] = 0;
    view->uppercase = false;
    view->password_required = false;
    switch_page(view, SSID);
}

static void connect_network(epnetwork_ui_t *view)
{
    if (view->password_required && strlen(view->password) < 8) {
        lv_label_set_text(view->notice, "此网络需要至少 8 字节的密码。");
        return;
    }
    if (start(view, JOIN)) lv_label_set_text(view->notice, "正在提交连接请求…");
}

static void edit(epnetwork_ui_t *view)
{
    char *value = view->page == SSID ? view->ssid : view->password;
    size_t limit = view->page == SSID ? sizeof(view->ssid) - 1 : sizeof(view->password) - 1;
    size_t length = strlen(value);
    int index = view->selected;
    if (view->group >= 0) {
        if (length < limit) {
            value[length] = media_keyboard_char(view->group, index, view->uppercase);
            value[length + 1] = 0;
        }
        view->selected = view->group - 1;
        view->group = -1;
        return;
    }
    int group = key_group(index);
    if (group == MEDIA_KEYBOARD_ENTER) {
        if (view->page == PASSWORD) connect_network(view);
        else if (*value) switch_page(view, PASSWORD);
        else lv_label_set_text(view->notice, "请输入网络名称。");
    } else if (group == MEDIA_KEYBOARD_BACKSPACE) {
        if (length) value[length - 1] = 0;
    } else if (group == MEDIA_KEYBOARD_SPACE) {
        if (length < limit) { value[length] = ' '; value[length + 1] = 0; }
    } else if (group == MEDIA_KEYBOARD_CASE) {
        view->uppercase = !view->uppercase;
    } else {
        view->group = group;
        view->selected = view->picker.first = 0;
    }
}

bool epnetwork_ui_update(epnetwork_ui_t *view, media_action_t action)
{
    if (view->working && atomic_load(&view->finished)) complete(view);
    if (view->setup && view->requested && view->status_valid && view->status.state == EPNETWORK_READY)
        return false;
    if (view->working && view->job != REFRESH) return true;
    if (view->working && action == MEDIA_TAP) {
        view->pending_tap = true;
        return true;
    }
    if (!view->working && action == MEDIA_IDLE && view->pending_tap) action = MEDIA_TAP;
    if (action != MEDIA_IDLE) view->pending_tap = false;
    if (action == MEDIA_IDLE) {
        if (!view->working && (view->page == MENU || view->page == CODE)) {
            bool show_pair = !view->setup && view->page == CODE && view->code == PAIR_CODE &&
                             view->status_valid && view->status.state == EPNETWORK_READY;
            if (show_pair && *view->pair_payload &&
                lv_tick_elaps(view->issued_at) >= 1000u * EPNETWORK_PAIR_TICKET_SECONDS) {
                view->pair_payload[0] = 0;
                render(view);
            }
            if (show_pair && !*view->pair_payload && !view->pair_failed) start(view, ISSUE_PAIR);
            else if (lv_tick_elaps(view->refreshed) >= 1000) start(view, REFRESH);
        }
        return true;
    }
    if (action == MEDIA_HOLD) {
        if (view->page == MENU) return false;
        if (view->group >= 0) {
            view->selected = view->group - 1;
            view->group = -1;
        } else switch_page(view, MENU);
    } else if ((action == MEDIA_UP || action == MEDIA_DOWN) && view->page == CODE &&
               !view->setup && view->code == PAIR_CODE) {
        view->pair_payload[0] = 0;
        view->pair_failed = false;
        lv_label_set_text(view->notice, "");
    } else if (action == MEDIA_UP && view->selected > 0) {
        view->selected--;
    } else if (action == MEDIA_DOWN && view->selected + 1 < items(view)) {
        view->selected++;
    } else if (action == MEDIA_TAP && !view->working) {
        switch (view->page) {
        case MENU:
            switch (menu_item(view, view->selected)) {
            case MENU_SCAN: if (start(view, SCAN)) lv_label_set_text(view->notice, "正在扫描附近网络…"); break;
            case MENU_MANUAL: manual_network(view); break;
            case MENU_AP:
                if (view->status_valid && view->status.mode == EPNETWORK_AP) {
                    switch_page(view, CODE);
                    view->requested = true;
                } else if (start(view, CREATE_AP)) lv_label_set_text(view->notice, "正在创建热点…");
                break;
            case MENU_QR: switch_page(view, CODE); break;
            case MENU_STOP: if (start(view, STOP)) lv_label_set_text(view->notice, "正在断开连接…"); break;
            default: return false;
            }
            break;
        case NETWORKS:
            if (view->selected == view->count) manual_network(view);
            else {
                const epnetwork_ap_t *ap = &view->aps[view->selected];
                strcpy(view->ssid, ap->ssid);
                view->password[0] = 0;
                view->password_required = ap->secured;
                view->uppercase = false;
                if (ap->secured) switch_page(view, PASSWORD);
                else connect_network(view);
            }
            break;
        case CODE:
            if (view->setup) break;
            if (view->code == PAIR_CODE) view->code = view->status.mode == EPNETWORK_AP ? WIFI_CODE : DEVICE_CODE;
            else if (view->code == WIFI_CODE) view->code = DEVICE_CODE;
            else view->code = PAIR_CODE;
            lv_label_set_text(view->notice, "");
            view->pair_failed = false;
            break;
        default: edit(view); break;
        }
    }
    render(view);
    return true;
}

static lv_obj_t *label(epnetwork_ui_t *view, lv_font_t *font, lv_color_t color, int top)
{
    lv_obj_t *obj = lv_label_create(view->root);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, color, 0);
    lv_obj_set_width(obj, px(view, 316));
    lv_obj_set_pos(obj, px(view, 22), px(view, top));
    return obj;
}

lv_obj_t *epnetwork_ui_qr_create(lv_obj_t *parent, int size, int margin)
{
    lv_obj_t *frame = media_panel(parent, lv_color_white());
    lv_obj_set_size(frame, size + 2 * margin, size + 2 * margin);
    lv_obj_t *qr = lv_qrcode_create(frame);
    lv_qrcode_set_size(qr, size);
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_white());
    lv_obj_center(qr);
    return qr;
}

static epnetwork_ui_t *create(lv_obj_t *parent, int width, bool setup)
{
    epnetwork_ui_t *view = calloc(1, sizeof(*view));
    if (!view) return NULL;
    view->setup = setup;
    atomic_init(&view->finished, false);
    media_ui_init(&view->media, width);
    view->font = media_font(px(view, 16));
    view->heading = media_font(px(view, 27));
    if (!view->font || !view->heading) { epnetwork_ui_destroy(view); return NULL; }
    view->root = media_panel(parent, view->media.bg);
    lv_obj_set_size(view->root, lv_pct(100), lv_pct(100));
    view->title = label(view, view->heading, view->media.accent, 46);
    view->summary = label(view, view->font, view->media.text, 94);
    view->notice = label(view, view->font, view->media.accent, 413);
    view->hint = label(view, view->font, view->media.muted, 525);
    view->qr = epnetwork_ui_qr_create(view->root, px(view, 200), px(view, 18));
    view->qr_frame = lv_obj_get_parent(view->qr);
    lv_obj_align(view->qr_frame, LV_ALIGN_TOP_MID, 0, px(view, 158));
    media_picker_init(&view->picker, &view->media, view->root, view->font);
    for (int i = 0; i < MEDIA_PICKER_ROWS; ++i)
        lv_label_set_long_mode(view->picker.rows[i], LV_LABEL_LONG_DOT);
    switch_page(view, MENU);
    render(view);
    start(view, REFRESH);
    return view;
}

epnetwork_ui_t *epnetwork_ui_create(lv_obj_t *parent, int width)
{
    return create(parent, width, false);
}

epnetwork_ui_t *epnetwork_ui_create_setup(lv_obj_t *parent, int width)
{
    return create(parent, width, true);
}

void epnetwork_ui_destroy(epnetwork_ui_t *view)
{
    if (!view) return;
    if (view->working) pthread_join(view->thread, NULL);
    if (view->media.track) lv_obj_delete(view->media.track);
    if (view->root) lv_obj_delete(view->root);
    if (view->font) lv_freetype_font_delete(view->font);
    if (view->heading) lv_freetype_font_delete(view->heading);
    memset(view->password, 0, sizeof(view->password));
    free(view);
}

media_action_t epnetwork_ui_read_input(epnetwork_ui_t *view, hal_input_t *input)
{
    return media_input(&view->media, input);
}
