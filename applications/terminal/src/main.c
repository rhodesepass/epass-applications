#include "hal_run.h"
#include "media_ui.h"
#include "platform.h"
#include "session.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vterm.h>

#ifndef TERMINAL_FONT_PATH
#define TERMINAL_FONT_PATH "/assets/DejaVuSansMono.ttf"
#endif

enum page { GROUPS, CHARS, EDIT, SIZES, SESSION, SCROLL, SERIAL_SETUP, SERIAL_VALUE };
enum { HISTORY = 128, MAX_COLS = 96, VISIBLE = 7 };
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
static const char *const sets[] = {
    "abcdef", "ghijkl", "mnopqr", "stuvwx", "yz",
    "012345", "6789",
    "/.-_~:", "|&;<>=", "*?$!@#", "()[]{}", "'\"\\%^\x60", ",+"
};
enum {
    ENTER_GROUP, SPACE_GROUP, BACKSPACE_GROUP, TAB_GROUP, CASE_ITEM, FIRST_SET,
    GROUP_COUNT = FIRST_SET + COUNT(sets)
};
static const char *const actions[] = {"执行", "空格", "退格", "Tab"};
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
#define SERIAL_PREFS "/root/.epass/.epass-terminal-serial"
static void read_serial_settings(void)
{
    FILE *fp = fopen(SERIAL_PREFS, "r");
    if (!fp) return;
    char token[16];
    for (int f = 0; f < COUNT(fields) && fscanf(fp,"%15s",token) == 1; ++f)
        for (int v = 0; v < value_count(f); ++v)
            if (!strcmp(token,fields[f].values[v])) serial_values[f] = v;
    fclose(fp);
}
static bool save_serial_settings(void)
{
    char path[] = SERIAL_PREFS ".XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) return false;
    int written = dprintf(fd, "%s %s %s %s %s\n", setting(0), setting(1),
                          setting(2), setting(3), setting(4));
    if (close(fd) == 0 && written > 0 && rename(path, SERIAL_PREFS) == 0) return true;
    unlink(path);
    return false;
}

static ebook_platform_t platform;
static media_ui_t ui;
static VTerm *vt;
static VTermScreen *screen;
static lv_obj_t *grid, *picker, *focus, *choices[VISIBLE], *status, *title;
static lv_font_t *font, *fallback_font, *menu_font;
static int baseline;
static VTermScreenCell history[HISTORY][MAX_COLS];
static int head, lines, offset, rows, cols, cw, ch;
static int size_index = 2, index_in_page, group = ENTER_GROUP, first_visible;
static enum page page = SCROLL;
static int dirty_first, dirty_end;
static bool uppercase, cursor_visible = true;
static volatile sig_atomic_t stopping;

static void stop(int sig) { (void)sig; stopping = 1; }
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
    lv_font_t *next = lv_freetype_font_create(TERMINAL_FONT_PATH,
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
    case CHARS: return (int)strlen(sets[group - FIRST_SET]);
    case EDIT: return COUNT(edits);
    case SIZES: return COUNT(sizes);
    case SESSION: return COUNT(session_items);
    case SERIAL_SETUP: return COUNT(fields) + 1;
    case SERIAL_VALUE: return value_count(field);
    default: return GROUP_COUNT;
    }
}

static char character(char c)
{
    return uppercase && c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}

static const char *option(int i, char *buf, size_t len)
{
    switch (page) {
    case CHARS: snprintf(buf, len, "%c", character(sets[group - FIRST_SET][i])); return buf;
    case SIZES: snprintf(buf, len, "%d px", sizes[i]); return buf;
    case EDIT: return edits[i];
    case SESSION: return i == MENU_SERIAL ? (session_is_serial() ? "关闭串口" : "打开串口") : session_items[i];
    case SERIAL_SETUP:
        if (i == COUNT(fields)) return "打开连接";
        snprintf(buf,len,"%s    %s",fields[i].label,setting_label(i,serial_values[i]));
        return buf;
    case SERIAL_VALUE: return setting_label(field,i);
    default:
        if (i == CASE_ITEM) return uppercase ? "切小写" : "切大写";
        if (i < CASE_ITEM) return actions[i];
        snprintf(buf, len, "%s", sets[i - FIRST_SET]);
        for (char *p = buf; *p; ++p) *p = character(*p);
        return buf;
    }
}

static void refresh(void)
{
    media_visible(picker, page != SCROLL);
    int n = count();
    bool setup = page == SERIAL_SETUP || page == SERIAL_VALUE;
    int width = setup ? 196 : 97;
    first_visible = LV_CLAMP(0, first_visible, LV_MAX(0,n - VISIBLE));
    if (index_in_page < first_visible) first_visible = index_in_page;
    if (index_in_page >= first_visible + VISIBLE) first_visible = index_in_page - VISIBLE + 1;
    lv_obj_set_pos(picker,px(346-width),px(112));
    lv_obj_set_size(picker,px(width),px(34 * LV_MIN(n,VISIBLE) + 4));
    lv_obj_set_pos(focus,px(2),px(2 + 34*(index_in_page-first_visible)));
    lv_obj_set_size(focus,px(width-6),px(33));
    for (int i = 0; i < VISIBLE && page != SCROLL; ++i) {
        char buf[48];
        int item = first_visible + i;
        lv_obj_set_width(choices[i],px(width-4));
        lv_obj_set_style_text_color(choices[i],item == index_in_page ? ui.on_accent : ui.text,0);
        lv_label_set_text(choices[i],item < n ? option(item,buf,sizeof(buf)) : "");
    }
    if (page == SCROLL) lv_label_set_text(status, offset ? "回看   ·   向下滑回到最新   ·   轻触会话" : "跟随输出   ·   上滑回看   ·   轻触会话");
    else if (setup) lv_label_set_text(status, page == SERIAL_SETUP ? "串口设置   ·   轻触选择" : fields[field].label);
    else lv_label_set_text_fmt(status, "%s   ·   %d px   ·   长按%s",
        page == CHARS ? "选字" : page == SIZES ? "字号" : page == EDIT ? "编辑" :
        page == SESSION ? "会话" : "输入", sizes[size_index], page == SESSION ? "看输出" : "返回");
}

static void go(enum page next, int i) { page = next; index_in_page = i; first_visible = 0; refresh(); }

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
        if (page == GROUPS) { group = index_in_page; go(SESSION, MENU_INPUT); }
        else if (page == SESSION) go(SCROLL, 0);
        else if (page == SERIAL_SETUP) go(SESSION,MENU_SERIAL);
        else if (page == SERIAL_VALUE) go(SERIAL_SETUP,field);
        else if (page == SIZES) go(SESSION, MENU_FONT);
        else if (page == EDIT) go(SESSION, MENU_EDIT);
        else go(GROUPS, group);
        return;
    }
    int i = index_in_page;
    switch (page) {
    case GROUPS:
        group = i;
        if (i == CASE_ITEM) { uppercase = !uppercase; group = FIRST_SET; go(GROUPS,group); break; }
        if (i >= FIRST_SET) go(CHARS, 0);
        else if (i == SPACE_GROUP) vterm_keyboard_unichar(vt, ' ', VTERM_MOD_NONE);
        else vterm_keyboard_key(vt, i == ENTER_GROUP ? VTERM_KEY_ENTER : i == BACKSPACE_GROUP ? VTERM_KEY_BACKSPACE : VTERM_KEY_TAB, VTERM_MOD_NONE);
        break;
    case CHARS: vterm_keyboard_unichar(vt, character(sets[group-FIRST_SET][i]), VTERM_MOD_NONE); break;
    case EDIT:
        if (i < 4) vterm_keyboard_key(vt, keys[i], VTERM_MOD_NONE);
        else if (i < 6) vterm_keyboard_unichar(vt, i == 4 ? 'c' : 'd', VTERM_MOD_CTRL);
        else vterm_keyboard_key(vt, VTERM_KEY_ESCAPE, VTERM_MOD_NONE);
        break;
    case SIZES:
        if (set_size(i)) {
            FILE *settings = fopen("/root/.epass/.epass-terminal-font", "w");
            if (settings) { fprintf(settings, "%d\n", sizes[i]); fclose(settings); }
            go(SESSION, MENU_FONT);
        }
        break;
    case SESSION:
        if (i == MENU_INPUT) go(GROUPS, group);
        else if (i == MENU_SERIAL) {
            if (session_is_serial()) {
                session_stop_serial();
                go(SCROLL,0);
            } else go(SERIAL_SETUP,0);
        }
        else if (i == MENU_FONT) go(SIZES, size_index);
        else if (i == MENU_EDIT) go(EDIT, 0);
        else if (i == MENU_SCROLL) go(SCROLL, 0);
        else if (i == MENU_EXIT) stopping = 1;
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
    return !stopping;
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
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    if (!ebook_platform_init(&platform)) return 1;
    platform.input.suppress_scroll_after_hold = true;
    media_ui_init(&ui, platform.width);
    menu_font = media_font(px(15));
    read_serial_settings();
    FILE *settings = fopen("/root/.epass/.epass-terminal-font", "r");
    if (settings) {
        int saved;
        if (fscanf(settings, "%d", &saved) == 1)
            for (int i = 0; i < COUNT(sizes); ++i)
                if (sizes[i] == saved) size_index = i;
        fclose(settings);
    }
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
    picker = media_panel(root, ui.surface);
    lv_obj_set_style_text_font(picker, menu_font, 0);
    lv_obj_set_pos(picker, px(249), px(142));
    lv_obj_set_size(picker, px(97), px(180));
    lv_obj_set_style_border_width(picker, px(1), 0);
    lv_obj_set_style_border_color(picker, ui.neutral, 0);
    focus = media_panel(picker, ui.accent);
    lv_obj_set_pos(focus, px(2), px(72));
    lv_obj_set_size(focus, px(91), px(35));
    for (int i = 0; i < VISIBLE; ++i) {
        choices[i] = label(picker, 0, i * 34 + 6, ui.text);
        lv_obj_set_width(choices[i], px(94));
        lv_obj_set_style_text_align(choices[i], LV_TEXT_ALIGN_CENTER, 0);
    }
    refresh();
    hal_run(tick, NULL);
    result = 0;
done:
    session_close();
    if (vt) vterm_free(vt);
    ebook_platform_destroy(&platform);
    if (font) lv_freetype_font_delete(font);
    if (fallback_font) lv_freetype_font_delete(fallback_font);
    if (menu_font) lv_freetype_font_delete(menu_font);
    return result;
}
