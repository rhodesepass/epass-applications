#include "game_2048_logic.h"
#include "games.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define HOLD_TO_RESTART_MS 1000u

static const char *const dir_labels_cn[GAME_2048_DIRECTION_COUNT] = {
    "上", "右", "下", "左"
};

static const uint32_t tile_colors_dark[] = {
    0xff19202du, 0xff2b3648u, 0xff3b4961u, 0xffc77b30u,
    0xffe07234u, 0xffe65c44u, 0xffde4338u, 0xffd9b041u,
    0xffe3b938u, 0xffedc02eu, 0xfff5c724u, 0xffffa11fu
};

static const uint32_t tile_colors_light[] = {
    0xffcdc1b4u, 0xffeee4dau, 0xffede0c8u, 0xfff2b179u,
    0xfff59563u, 0xfff67c5fu, 0xfff65e3bu, 0xffedcf72u,
    0xffedcc61u, 0xffedc850u, 0xffedc53fu, 0xffedc22eu
};

static struct {
    game_2048_t game;
    game_2048_direction_t direction;
    bool prev_slider_down;
    int prev_slider_pos;
    unsigned prev_hold_progress;
    bool ok_was_down;
    bool ok_consumed;
    uint64_t ok_started;
} g;

static unsigned tile_color_index(uint32_t value)
{
    unsigned idx = 0;
    while(value > 1 && idx + 1 < 12) {
        value >>= 1;
        idx++;
    }
    return idx;
}

static game_2048_direction_t slider_to_dir(int position)
{
    if(position < 0) position = 0;
    if(position > 1023) position = 1023;
    int zone = (position * GAME_2048_DIRECTION_COUNT) / 1024;
    if(zone >= GAME_2048_DIRECTION_COUNT) zone = GAME_2048_DIRECTION_COUNT - 1;
    return (game_2048_direction_t)zone;
}

static void g2048_enter(game_platform_t *platform)
{
    game_input_set_slider_step(platform, 0);
    memset(&g, 0, sizeof(g));
    g.direction = GAME_2048_UP;
    game_2048_reset(&g.game,
                    (uint32_t)(game_monotonic_ms() ^ (uint64_t)getpid()));
}

static bool g2048_tick(game_platform_t *platform, bool has_slider,
                       const game_slider_state_t *slider,
                       int *best_score, bool *need_redraw)
{
    if(game_key_pressed(platform, GAME_KEY_BACK)) return false;

    bool terminal = g.game.won || !game_2048_can_move(&g.game);
    bool moved_by_slider = false;

    if(has_slider) {
        if(slider->down != g.prev_slider_down ||
           slider->hold_progress != g.prev_hold_progress ||
           (slider->down && slider->position != g.prev_slider_pos)) {
            *need_redraw = true;
        }
        if(slider->down && !terminal) {
            game_2048_direction_t picked = slider_to_dir(slider->position);
            if(picked != g.direction) {
                g.direction = picked;
                *need_redraw = true;
            }
        }
        if(slider->released && !terminal) {
            g.direction = slider_to_dir(slider->position);
            game_2048_move(&g.game, g.direction);
            moved_by_slider = true;
            *need_redraw = true;
        }
        g.prev_slider_down = slider->down;
        g.prev_slider_pos = slider->position;
        g.prev_hold_progress = slider->hold_progress;
    } else {
        if(game_key_pressed(platform, GAME_KEY_UP)) {
            g.direction = (g.direction + GAME_2048_DIRECTION_COUNT - 1) %
                          GAME_2048_DIRECTION_COUNT;
            *need_redraw = true;
        }
        if(game_key_pressed(platform, GAME_KEY_DOWN)) {
            g.direction = (g.direction + 1) % GAME_2048_DIRECTION_COUNT;
            *need_redraw = true;
        }
    }

    bool ok_down = game_key_down(platform, GAME_KEY_OK);
    bool ok_pressed = game_key_pressed(platform, GAME_KEY_OK);
    if(moved_by_slider) {
        g.ok_consumed = true;
    } else {
        if(ok_pressed) {
            g.ok_started = game_monotonic_ms();
            g.ok_consumed = false;
            if(terminal) {
                game_2048_reset(&g.game, (uint32_t)g.ok_started);
                g.ok_consumed = true;
                *need_redraw = true;
            }
        }
        if(ok_down && !g.ok_consumed &&
           game_monotonic_ms() - g.ok_started >= HOLD_TO_RESTART_MS) {
            game_2048_reset(&g.game, (uint32_t)game_monotonic_ms());
            g.ok_consumed = true;
            *need_redraw = true;
        }
        if((g.ok_was_down || ok_pressed) && !ok_down && !g.ok_consumed) {
            if(game_2048_move(&g.game, g.direction)) *need_redraw = true;
            g.ok_consumed = true;
        }
    }
    g.ok_was_down = ok_down;

    if((int)g.game.score > *best_score) *best_score = (int)g.game.score;
    return true;
}

static void g2048_draw(cg_ui_t *ui, game_framebuffer_t *fb, bool has_slider,
                       const game_slider_state_t *slider, int best_score)
{
    const cg_theme_t *t = cg_ui_theme(ui);
    const uint32_t *palette = t->light ? tile_colors_light : tile_colors_dark;

    const int board_x = has_slider ? 10 : 18;
    const int board_y = 112;
    const int gap = 6;
    const int tile_size = has_slider ? 71 : 75;
    const int board_size = gap + GAME_2048_SIZE * (tile_size + gap);

    game_draw_fill(fb, t->bg);
    cg_draw_header(ui, fb, "2048", (int)g.game.score, best_score);

    char dir_text[48];
    snprintf(dir_text, sizeof(dir_text), "当前方向 · %s",
             dir_labels_cn[g.direction]);
    cg_draw_text(ui, fb, CG_FONT_BODY, board_x + board_size / 2, 76, 14,
                 t->muted, CG_ALIGN_CENTER, dir_text);

    cg_draw_frame(fb, board_x - 2, board_y - 2, board_size + 4, board_size + 4,
                  2, t->surface, t->border);

    for(int r = 0; r < GAME_2048_SIZE; r++) {
        for(int c = 0; c < GAME_2048_SIZE; c++) {
            int tx = board_x + gap + c * (tile_size + gap);
            int ty = board_y + gap + r * (tile_size + gap);
            uint32_t val = g.game.cells[r][c];
            uint32_t bg = val ? palette[tile_color_index(val)] : palette[0];
            game_draw_rect(fb, tx, ty, tile_size, tile_size, bg);
            if(val == 0) continue;
            char num[16];
            snprintf(num, sizeof(num), "%" PRIu32, val);
            int digits = (int)strlen(num);
            int fsz = digits <= 2 ? 32 : digits == 3 ? 28 : 22;
            uint32_t fg;
            if(t->light) fg = val <= 4 ? 0xff776e65u : 0xfff9f6f2u;
            else fg = val >= 128 ? 0xff14130fu : 0xffeef1f5u;
            cg_draw_text(ui, fb, CG_FONT_DISPLAY, tx + tile_size / 2,
                         ty + (tile_size - fsz) / 2, fsz, fg,
                         CG_ALIGN_CENTER, num);
        }
    }

    /* 棋盘对应边高亮提示将要滑动的方向。 */
    uint32_t edge_col = (has_slider && slider->down) ? t->accent : t->touch;
    if(g.direction == GAME_2048_UP)
        game_draw_rect(fb, board_x, board_y - 4, board_size, 4, edge_col);
    else if(g.direction == GAME_2048_DOWN)
        game_draw_rect(fb, board_x, board_y + board_size, board_size, 4, edge_col);
    else if(g.direction == GAME_2048_LEFT)
        game_draw_rect(fb, board_x - 4, board_y, 4, board_size, edge_col);
    else
        game_draw_rect(fb, board_x + board_size, board_y, 4, board_size, edge_col);

    /* 触摸条 4 分区直选条（右侧对齐棋盘）。 */
    if(has_slider) {
        const int bx = board_x + board_size + 8;
        const int bw = 28;
        const int zh = board_size / GAME_2048_DIRECTION_COUNT;
        for(int i = 0; i < GAME_2048_DIRECTION_COUNT; i++) {
            int zy = board_y + i * zh;
            int h = (i == GAME_2048_DIRECTION_COUNT - 1)
                        ? (board_y + board_size - zy) : (zh - 4);
            bool active = ((int)g.direction == i);
            uint32_t bg = active ? (slider->down ? t->accent : t->surface_hi)
                                 : t->surface;
            uint32_t brd = active ? t->accent : t->border;
            uint32_t fg = (active && slider->down) ? t->on_accent
                          : active ? t->accent : t->muted;
            cg_draw_frame(fb, bx, zy, bw, h, 1, bg, brd);
            cg_draw_text(ui, fb, CG_FONT_BODY, bx + bw / 2,
                         zy + (h - 16) / 2, 14, fg, CG_ALIGN_CENTER,
                         dir_labels_cn[i]);
        }
    }

    /* 底部操作提示卡片 */
    cg_draw_frame(fb, 18, 468, 324, 96, 1, t->surface, t->border);
    cg_draw_text(ui, fb, CG_FONT_BODY, 180, 486, 14, t->text, CG_ALIGN_CENTER,
                 has_slider ? "触碰或滑动右侧分区选择方向"
                            : "按 1/2 切换方向 · 按 3 移动");
    cg_draw_text(ui, fb, CG_FONT_BODY, 180, 514, 13, t->accent, CG_ALIGN_CENTER,
                 has_slider ? "抬手即向该方向移动" : "长按 3 开始新局");
    cg_draw_text(ui, fb, CG_FONT_BODY, 180, 538, 12, t->muted, CG_ALIGN_CENTER,
                 has_slider ? "静止长按返回经典游戏" : "按 4 返回经典游戏");

    if(g.game.won || !game_2048_can_move(&g.game)) {
        char info[48];
        snprintf(info, sizeof(info), "最终得分 %" PRIu32, g.game.score);
        cg_draw_modal(ui, fb, 232, 112,
                      g.game.won ? "达成 2048" : "无路可走",
                      g.game.won ? t->success : t->danger, info,
                      has_slider ? "轻触开始新局 · 长按返回菜单"
                                 : "按 3 开始新局 · 按 4 返回菜单");
    }
    if(has_slider) cg_draw_touch_rail(ui, fb, slider);
}

static const cg_game_ops_t ops = {
    .name = "2048",
    .subtitle = "2048",
    .hint_slider = "右侧分区滑选 · 抬手即移动",
    .hint_keys = "1/2 选向 · 3 移动 · 4 返回",
    .enter = g2048_enter,
    .tick = g2048_tick,
    .draw = g2048_draw,
    .idle_ms = 10
};

const cg_game_ops_t *cg_game_2048(void) { return &ops; }
