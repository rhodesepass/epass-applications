#include "hal_run.h"
#include <epass-ime/epass_ime_hal.h>
#include "media_ui.h"
#include "media_platform.h"
#include "session.h"
#include "epass/app.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vterm.h>

static char font_path[PATH_MAX];

enum page { EDIT, SIZES, SESSION, SCROLL, SERIAL_SETUP, SERIAL_VALUE };
enum { HISTORY = 128, MAX_COLS = 96 };
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
static const char *const edits[] = {
    "左移", "右移", "上一条", "下一条", "Ctrl-C", "Ctrl-D", "Esc"
};
static const VTermKey keys[] = {VTERM_KEY_LEFT, VTERM_KEY_RIGHT, VTERM_KEY_UP, VTERM_KEY_DOWN};
enum { MENU_INPUT, MENU_SERIAL, MENU_FONT, MENU_EDIT, MENU_SCROLL, MENU_EXIT };
static const char *const session_items[] = {"输入", "外接串口", "字号", "编辑", "查看输出", "退出终端"};
static const int sizes[] = {12, 14, 16, 18, 22};
static const struct {
    const char *label;
    const char *values[12];
} fields[] = {
    {"波特率", {"1200","2400","4800","9600","19200","38400","57600","115200","230400","460800","921600"}},
    {"数据位", {"7","8"}},
    {"校验", {"N","E","O"}},
    {"停止位", {"1","2"}},
    {"流控", {"off","RTS/CTS"}}
};
static int serial_values[] = {7,1,0,0,0}, field;
static const char *setting(int f) { return fields[f].values[serial_values[f]]; }
static const char *setting_label(int f, int v)
{
    static const char *const parity[] = {"无", "偶", "奇"};
    if (f == 2) return parity[v];
    if (f == 4 && !v) return "无";
    return fields[f].values[v];
}
static int value_count(int f)
{
    int n = 0;
    while (fields[f].values[n]) ++n;
    return n;
}
static void read_serial_settings(void)
{
    char buf[96], *save = NULL;
    if(!epass_get_string("serial", buf, sizeof(buf))) return;
    char *token = strtok_r(buf, " ", &save);
    for(int f = 0; f < COUNT(fields) && token; ++f, token = strtok_r(NULL, " ", &save))
        for(int v = 0; v < value_count(f); ++v)
            if(!strcmp(token, fields[f].values[v])) serial_values[f] = v;
}

static bool save_serial_settings(void)
{
    char buf[96];
    int n = snprintf(buf, sizeof(buf), "%s %s %s %s %s", setting(0), setting(1),
                     setting(2), setting(3), setting(4));
    return n > 0 && (size_t)n < sizeof(buf) && epass_set_string("serial", buf);
}

static media_platform_t platform;
static media_ui_t ui;
static VTerm *vt;
static VTermScreen *screen;
static lv_obj_t *grid, *status, *title;
static media_picker_t picker;
static lv_font_t *font, *fallback_font, *menu_font;
static int baseline;
static VTermScreenCell history[HISTORY][MAX_COLS];
static int head, lines, offset, rows, cols, cw, ch;
static int size_index = 2, index_in_page;
static enum page page = SCROLL;
static int dirty_first, dirty_end;
static bool cursor_visible = true;
static bool exit_after_serial;

static int px(int n) { return media_px(&ui, n); }

static int store_line(int count, const VTermScreenCell *cells, void *unused)
{
    (void)unused;
    memset(history[head], 0, sizeof(history[head]));
    if (count > MAX_COLS) count = MAX_COLS;
    memcpy(history[head], cells, count * sizeof(*cells));
    head = (head + 1) % HISTORY;
    if (lines < HISTORY) ++lines;
    if (offset && offset < lines) ++offset;
    else if (offset && grid) lv_obj_invalidate(grid);
    return 1;
}

static int clear_history(void *unused)
{
    (void)unused;
    lines = offset = head = 0;
    if (grid) lv_obj_invalidate(grid);
    return 1;
}

static int property(VTermProp prop, VTermValue *value, void *unused)
{
    (void)unused;
    if (prop == VTERM_PROP_CURSORVISIBLE && cursor_visible != (bool)value->boolean) {
        cursor_visible = value->boolean;
        if (grid && !offset) lv_obj_invalidate(grid);
    }
    return 1;
}

static lv_color_t ink(VTermColor color, lv_color_t fallback)
{
    if (VTERM_COLOR_IS_DEFAULT_FG(&color) || VTERM_COLOR_IS_DEFAULT_BG(&color))
        return fallback;
    vterm_screen_convert_color_to_rgb(screen, &color);
    return lv_color_make(color.rgb.red, color.rgb.green, color.rgb.blue);
}

static int damage(VTermRect rect, void *unused)
{
    (void)unused;
    dirty_first = LV_MIN(dirty_first, rect.start_row + offset);
    dirty_end = LV_MAX(dirty_end, rect.end_row + offset);
    return 1;
}

static int cursor_moved(VTermPos pos, VTermPos old, int visible, void *unused)
{
    (void)visible;
    if (!offset) {
        damage((VTermRect){old.row,old.row+1,0,cols}, unused);
        damage((VTermRect){pos.row,pos.row+1,0,cols}, unused);
    }
    return 1;
}

static void set_ansi_palette(void)
{
    /* ls 使用基础蓝色标目录，标准 VGA 蓝在深色屏幕上对比度太低。 */
    static const uint32_t dark[] = {
        0x68768a, 0xf58a86, 0x76c99d, 0xf4c577, 0x70b7ff, 0xdca0eb, 0x67cfd0, 0xeef1f5
    };
    static const uint32_t light[] = {
        0x14130f, 0xa73532, 0x356e4e, 0x815600, 0x2e5f92, 0x814590, 0x256b6c, 0x625f57
    };
    const uint32_t *palette = lv_color_brightness(ui.bg) < 128 ? dark : light;
    for (int i = 0; i < 16; ++i) {
        uint32_t rgb = palette[i % 8];
        VTermColor color;
        vterm_color_rgb(&color, rgb >> 16, rgb >> 8, rgb);
        vterm_state_set_palette_color(vterm_obtain_state(vt), i, &color);
    }
}

static void draw_grid(lv_event_t *event)
{
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t area;
    lv_obj_get_coords(grid, &area);
    VTermPos cursor;
    vterm_state_get_cursorpos(vterm_obtain_state(vt), &cursor);
    lv_draw_label_dsc_t glyph;
    lv_draw_label_dsc_init(&glyph);
    glyph.font = font;
    lv_draw_rect_dsc_t block;
    lv_draw_rect_dsc_init(&block);
    for (int r = 0; r < rows; ++r) {
        int y = area.y1 + r * ch;
        if (y > layer->_clip_area.y2 || y + ch <= layer->_clip_area.y1) continue;
        int row = r - offset;
        VTermScreenCell cells[MAX_COLS];
        if (row < 0) memcpy(cells, history[(head + row + HISTORY) % HISTORY], cols * sizeof(*cells));
        else for (int c = 0; c < cols; ++c)
            vterm_screen_get_cell(screen, (VTermPos){row,c}, &cells[c]);
        for (int c = 0; c < cols; ++c) {
            VTermScreenCell cell = cells[c];
            if (cell.chars[0] == UINT32_MAX || (!cell.width && row < 0)) continue;
            bool cursor_here = !offset && cursor_visible && row == cursor.row && c == cursor.col;
            lv_color_t fg = ink(cell.fg, ui.text), bg = ink(cell.bg, ui.bg);
            if (cell.attrs.reverse) { lv_color_t t = fg; fg = bg; bg = t; }
            int x = area.x1 + c * cw;
            if (!cursor_here && !cell.attrs.reverse && !cell.attrs.conceal && lv_color_eq(bg,ui.bg) &&
                cell.chars[0] >= 32 && cell.chars[0] <= 126 && !cell.chars[1]) {
                char run[MAX_COLS+1];
                int n = 0;
                do {
                    run[n++] = cells[c].chars[0];
                    if (c+1 == cols || (!offset && cursor_visible && row == cursor.row && c+1 == cursor.col)) break;
                    const VTermScreenCell *next = &cells[c+1];
                    if (next->chars[0] < 32 || next->chars[0] > 126 || next->chars[1] ||
                        next->attrs.reverse || next->attrs.conceal ||
                        !vterm_color_is_equal(&cell.fg,&next->fg) || !vterm_color_is_equal(&cell.bg,&next->bg)) break;
                    ++c;
                } while (true);
                run[n] = 0;
                glyph.font = font;
                glyph.color = fg;
                glyph.text = run;
                glyph.text_local = 1;
                glyph.flag = LV_TEXT_FLAG_EXPAND;
                int top = y + baseline - (font->line_height - font->base_line);
                lv_area_t line = {x,top,x+n*cw-1,top+font->line_height-1};
                lv_draw_label(layer,&glyph,&line);
                continue;
            }
            if (cursor_here || !lv_color_eq(bg, ui.bg)) {
                block.bg_color = cursor_here ? ui.accent : bg;
                lv_area_t a = {x, y, x + cw * (cell.width == 2 ? 2 : 1) - 1, y + ch - 1};
                lv_draw_rect(layer, &block, &a);
            }
            if (!cell.chars[0] || cell.attrs.conceal) continue;
            glyph.color = cursor_here ? ui.on_accent : fg;
            lv_point_t pos = {x, y};
            for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell.chars[i]; ++i) {
                lv_font_glyph_dsc_t metrics;
                lv_font_get_glyph_dsc(font, &metrics, cell.chars[i], 0);
                glyph.font = metrics.resolved_font ? metrics.resolved_font : font;
                if (!i && cell.width == 2) pos.x = x + (2 * cw - metrics.adv_w) / 2;
                pos.y = y + baseline - (glyph.font->line_height - glyph.font->base_line);
                lv_draw_character(layer, &glyph, &pos, cell.chars[i]);
            }
        }
    }
}

static bool set_size(int i)
{
    int pixels = px(sizes[i]);
    lv_font_t *next = lv_freetype_font_create(font_path,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, pixels, LV_FREETYPE_FONT_STYLE_NORMAL);
    if (!next) return false;
    lv_font_t *next_fallback_font = media_font(pixels);
    if (!next_fallback_font) {
        lv_freetype_font_delete(next);
        return false;
    }
    lv_font_t *old = font;
    lv_font_t *old_fallback_font = fallback_font;
    font = next;
    fallback_font = next_fallback_font;
    font->fallback = fallback_font;
    size_index = i;
    baseline = LV_MAX(font->line_height - font->base_line, fallback_font->line_height - fallback_font->base_line);
    ch = baseline + LV_MAX(font->base_line, fallback_font->base_line);
    cw = lv_font_get_glyph_width(font, '0', 0);
    if (cw < 1) cw = 1;
    cols = (platform.width - px(12)) / cw;
    if (cols > MAX_COLS) cols = MAX_COLS;
    rows = (platform.height - px(52)) / ch;
    if (vt) {
        vterm_set_size(vt, rows, cols);
        session_resize(rows, cols);
        lv_obj_invalidate(grid);
    }
    if (old) lv_freetype_font_delete(old);
    if (old_fallback_font) lv_freetype_font_delete(old_fallback_font);
    return true;
}

static int count(void)
{
    switch (page) {
    case EDIT: return COUNT(edits);
    case SIZES: return COUNT(sizes);
    case SESSION: return COUNT(session_items);
    case SERIAL_SETUP: return COUNT(fields) + 1;
    case SERIAL_VALUE: return value_count(field);
    default: return 0;
    }
}

static const char *option(void *context, int i, char *buf, size_t len)
{
    (void)context;
    switch (page) {
    case SIZES: snprintf(buf, len, "%d px", sizes[i]); return buf;
    case EDIT: return edits[i];
    case SESSION: return i == MENU_SERIAL ? (session_is_serial() ? "关闭串口" : "打开串口") : session_items[i];
    case SERIAL_SETUP:
        if (i == COUNT(fields)) return "打开连接";
        snprintf(buf,len,"%s    %s",fields[i].label,setting_label(i,serial_values[i]));
        return buf;
    case SERIAL_VALUE: return setting_label(field,i);
    default: return "";
    }
}

static void refresh(void)
{
    bool setup = page == SERIAL_SETUP || page == SERIAL_VALUE;
    media_picker_show(&picker, &ui, 346, 112, setup ? 196 : 97, page == SCROLL ? 0 : count(),
                      index_in_page, option, NULL);
    if (session_recovery_failed()) lv_label_set_text(status, "串口恢复失败，请重启通行证后再接电脑。");
    else if (page == SCROLL) lv_label_set_text(status, offset ? "回看   ·   向下滑回到最新   ·   轻触会话" : "跟随输出   ·   上滑回看   ·   轻触会话");
    else if (setup) lv_label_set_text(status, page == SERIAL_SETUP ? "串口设置   ·   轻触选择" : fields[field].label);
    else lv_label_set_text_fmt(status, "%s   ·   %d px   ·   长按%s",
        page == SIZES ? "字号" : page == EDIT ? "编辑" :
        page == SESSION ? "会话" : "输入", sizes[size_index], page == SESSION ? "看输出" : "返回");
}

static void go(enum page next, int i) { page = next; index_in_page = i; picker.first = 0; refresh(); }

static bool terminal_output(void *ctx, ime_event_t event, const char *text)
{
    (void)ctx;
    static const VTermKey map[] = {
        [IME_ENTER]=VTERM_KEY_ENTER, [IME_TAB]=VTERM_KEY_TAB, [IME_BACKSPACE]=VTERM_KEY_BACKSPACE,
        [IME_UP]=VTERM_KEY_UP, [IME_DOWN]=VTERM_KEY_DOWN, [IME_LEFT]=VTERM_KEY_LEFT,
        [IME_RIGHT]=VTERM_KEY_RIGHT, [IME_ESCAPE]=VTERM_KEY_ESCAPE
    };
    if (event == IME_CANCEL) go(SESSION, MENU_INPUT);
    else if (event == IME_TEXT) {
        const unsigned char *p = (const unsigned char *)text;
        while (*p) {
            uint32_t cp = *p++;
            if (cp >= 0xc0) {
                cp &= cp < 0xe0 ? 31 : cp < 0xf0 ? 15 : 7;
                while ((*p & 0xc0) == 0x80) cp = (cp << 6) | (*p++ & 63);
            }
            vterm_keyboard_unichar(vt, cp, VTERM_MOD_NONE);
        }
    } else if (event == IME_CTRL_C || event == IME_CTRL_D)
        vterm_keyboard_unichar(vt, event == IME_CTRL_C ? 'c' : 'd', VTERM_MOD_CTRL);
    else if (event >= IME_ENTER && event <= IME_ESCAPE)
        vterm_keyboard_key(vt, map[event], VTERM_MOD_NONE);
    else return false;
    return true;
}

static void input(media_action_t action)
{
    int dir = action == MEDIA_DOWN ? 1 : -1;
    if (page == SCROLL) {
        if (action == MEDIA_UP || action == MEDIA_DOWN) {
            offset -= dir;
            if (offset < 0) offset = 0;
            if (offset > lines) offset = lines;
            refresh();
        } else if (action == MEDIA_TAP) { offset = 0; go(SESSION, MENU_INPUT); }
        lv_obj_invalidate(grid);
        return;
    }
    if (action == MEDIA_UP || action == MEDIA_DOWN) {
        index_in_page = LV_CLAMP(0,index_in_page + dir,count()-1);
        refresh();
        return;
    }
    if (action == MEDIA_HOLD) {
        if (page == SESSION) go(SCROLL, 0);
        else if (page == SERIAL_SETUP) go(SESSION,MENU_SERIAL);
        else if (page == SERIAL_VALUE) go(SERIAL_SETUP,field);
        else if (page == SIZES) go(SESSION, MENU_FONT);
        else if (page == EDIT) go(SESSION, MENU_EDIT);
        return;
    }
    int i = index_in_page;
    switch (page) {
    case EDIT:
        if (i < 4) vterm_keyboard_key(vt, keys[i], VTERM_MOD_NONE);
        else if (i < 6) vterm_keyboard_unichar(vt, i == 4 ? 'c' : 'd', VTERM_MOD_CTRL);
        else vterm_keyboard_key(vt, VTERM_KEY_ESCAPE, VTERM_MOD_NONE);
        break;
    case SIZES:
        if (set_size(i)) {
            epass_set_int("font", sizes[i]);
            go(SESSION, MENU_FONT);
        }
        break;
    case SESSION:
        if (i == MENU_INPUT) {
            if (epass_ime_attach(&platform.input, &(ime_config_t){
                    .mode=IME_TERMINAL, .title="终端 · 直输", .output=terminal_output})) {
                media_visible(picker.panel,false);
                lv_label_set_text(status,"长按菜单 · 第 3 段下滑退出输入");
            } else lv_label_set_text(status,"无法打开输入法");
        }
        else if (i == MENU_SERIAL) {
            if (session_is_serial()) {
                session_stop_serial();
                go(SCROLL,0);
            } else if (!session_recovery_failed()) go(SERIAL_SETUP,0);
        }
        else if (i == MENU_FONT) go(SIZES, size_index);
        else if (i == MENU_EDIT) go(EDIT, 0);
        else if (i == MENU_SCROLL) go(SCROLL, 0);
        else if (i == MENU_EXIT) {
            if (session_is_serial()) {
                exit_after_serial = true;
                session_stop_serial();
                go(SCROLL,0);
            } else epass_exit();
        }
        break;
    case SERIAL_VALUE:
        serial_values[field] = i;
        go(SERIAL_SETUP,field);
        break;
    case SERIAL_SETUP:
        if (i < COUNT(fields)) { field=i; go(SERIAL_VALUE,serial_values[i]); break; }
        serial_params_t params = {setting(0),setting(1),setting(2),setting(3),setting(4)};
        if (!session_start_serial(rows,cols,&params)) {
            lv_label_set_text(status,"当前无法打开外接串口");
            break;
        }
        lv_label_set_text_fmt(title,"外接串口 · %s %s%s%s",setting(0),setting(1),setting(2),setting(3));
        const char enter[] = "\033[?1049h\033[2J\033[H";
        vterm_input_write(vt,enter,sizeof(enter)-1);
        lv_obj_invalidate(grid);
        go(SCROLL,0);
        if (!save_serial_settings()) lv_label_set_text(status,"串口参数未能保存");
        break;
    case SCROLL: break;
    }
}

static bool tick(void *unused)
{
    (void)unused;
    media_action_t a;
    static bool holding;
    static uint32_t held_at;
    while ((a = media_input(&ui, &platform.input)) != MEDIA_IDLE) {
        if (a == MEDIA_HOLD && page != SCROLL) { holding = true; held_at = lv_tick_get(); }
        input(a);
    }
    int position;
    unsigned progress;
    if (holding && !hal_input_slider_feedback(&platform.input,&position,&progress)) holding = false;
    if (holding && lv_tick_elaps(held_at) >= 450) {
        holding = false;
        offset = 0;
        go(SCROLL,0);
        lv_obj_invalidate(grid);
    }
    char bytes[4096];
    uint32_t started = lv_tick_get();
    bool busy = true;
    for (int i = 0; i < 32; ++i) {
        bool was_serial = session_is_serial();
        int n = session_read(bytes, sizeof(bytes));
        if (was_serial && !session_is_serial()) {
            if (exit_after_serial && !session_recovery_failed()) return false;
            exit_after_serial = false;
            epass_ime_close();
            lv_label_set_text(title, "终端");
            const char leave[] = "\033[?1049l";
            vterm_input_write(vt, leave, sizeof(leave) - 1);
            lv_obj_invalidate(grid);
            refresh();
        }
        if (n < 0) return false;
        if (!n) { busy = false; break; }
        vterm_input_write(vt, bytes, n);
        if (lv_tick_elaps(started) >= 8) break;
    }
    vterm_screen_flush_damage(screen);
    if (dirty_first < rows && dirty_end > dirty_first) {
        lv_area_t a;
        lv_obj_get_coords(grid,&a);
        a.y2 = a.y1 + LV_MIN(rows,dirty_end)*ch-1;
        a.y1 += dirty_first*ch;
        lv_obj_invalidate_area(grid,&a);
    }
    dirty_first = rows;
    dirty_end = 0;
    lv_timer_handler();
    hal_idle(busy ? 1 : 12);
    return !platform.display_failed;
}

static lv_obj_t *label(lv_obj_t *parent, int x, int y, lv_color_t color)
{
    lv_obj_t *o = lv_label_create(parent);
    lv_obj_set_pos(o, px(x), px(y));
    lv_obj_set_style_text_font(o, menu_font, 0);
    lv_obj_set_style_text_color(o, color, 0);
    return o;
}

int main(int argc, char **argv)
{
    if (argc > 2) {
        fprintf(stderr, "用法：%s [脚本路径]\n", argv[0]);
        return 2;
    }
    if(!epass_init(argc, argv) ||
       !epass_resource(font_path, sizeof(font_path), "assets/DejaVuSansMono.ttf") ||
       !media_platform_init(&platform, hal_input_init_slider)) return 1;
    platform.input.suppress_scroll_after_hold = true;
    media_ui_init(&ui, platform.width);
    menu_font = media_font(px(15));
    read_serial_settings();
    int saved = epass_get_int("font", -1);
    for(int i = 0; i < COUNT(sizes); ++i)
        if(sizes[i] == saved) size_index = i;
    int result = 1;
    if (!menu_font || !set_size(size_index)) goto done;
    vt = vterm_new(rows, cols);
    if (!vt || !session_open(rows, cols, argc == 2 ? argv[1] : NULL)) goto done;
    vterm_set_utf8(vt, 1);
    vterm_output_set_callback(vt, session_send, NULL);
    screen = vterm_obtain_screen(vt);
    static const VTermScreenCallbacks callbacks = {
        .sb_pushline = store_line, .sb_clear = clear_history, .settermprop = property,
        .damage = damage, .movecursor = cursor_moved
    };
    vterm_screen_set_callbacks(screen, &callbacks, NULL);
    vterm_screen_set_damage_merge(screen,VTERM_DAMAGE_SCREEN);
    vterm_screen_enable_altscreen(screen, 1);
    vterm_screen_enable_reflow(screen, true);
    vterm_screen_reset(screen, 1);
    set_ansi_palette();
    lv_obj_t *root = lv_screen_active();
    lv_obj_set_style_text_font(root, menu_font, 0);
    title = label(root, 6, 2, ui.accent);
    lv_label_set_text(title, "终端");
    grid = media_panel(root, ui.bg);
    lv_obj_set_pos(grid, px(6), px(25));
    lv_obj_set_size(grid, platform.width - px(12), platform.height - px(52));
    lv_obj_add_event_cb(grid, draw_grid, LV_EVENT_DRAW_MAIN, NULL);
    status = label(root, 6, 0, ui.text);
    lv_obj_align(status, LV_ALIGN_BOTTOM_LEFT, px(6), -px(3));
    media_picker_init(&picker, &ui, root, menu_font);
    refresh();
    epass_loop(tick, NULL);
    result = platform.display_failed ? 1 : 0;
done:
    epass_ime_close();
    session_close();
    if (vt) vterm_free(vt);
    media_platform_destroy(&platform);
    if (font) lv_freetype_font_delete(font);
    if (fallback_font) lv_freetype_font_delete(fallback_font);
    if (menu_font) lv_freetype_font_delete(menu_font);
    return result;
}
