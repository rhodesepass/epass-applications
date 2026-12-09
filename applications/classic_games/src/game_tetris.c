#include "games.h"
#include "tetris_logic.h"

#include <stdio.h>
#include <unistd.h>

#define BOARD_X 14
#define BOARD_Y 76
#define CELL_SIZE 22
#define DROP_ZONE_POS 800

static const uint32_t piece_colors[TETROMINO_COUNT] = {
    0xff38bdf8u, /* I cyan */
    0xff5c8affu, /* J blue */
    0xffffa11fu, /* L amber */
    0xfffacc15u, /* O gold */
    0xff34d399u, /* S emerald */
    0xffb388ffu, /* T violet */
    0xfff87171u  /* Z coral */
};

static struct {
    tetris_game_t game;
    uint64_t previous_ms;
    uint64_t key3_held_since;
    uint64_t next_soft_drop;
} g;

static void draw_cell(game_framebuffer_t *fb, int bx, int by, uint32_t color)
{
    int x = BOARD_X + bx * CELL_SIZE;
    int y = BOARD_Y + by * CELL_SIZE;
    game_draw_rect(fb, x + 1, y + 1, CELL_SIZE - 2, CELL_SIZE - 2, color);
    cg_draw_rect_alpha(fb, x + 2, y + 2, CELL_SIZE - 4, 3, 0x55ffffffu);
    cg_draw_rect_alpha(fb, x + 2, y + CELL_SIZE - 4, CELL_SIZE - 4, 2,
                       0x38000000u);
}

static void draw_ghost_cell(const cg_theme_t *t, game_framebuffer_t *fb,
                            int bx, int by)
{
    int x = BOARD_X + bx * CELL_SIZE;
    int y = BOARD_Y + by * CELL_SIZE;
    uint32_t col = t->light ? 0x55776e65u : 0x4464d8ffu;
    cg_draw_frame(fb, x + 2, y + 2, CELL_SIZE - 4, CELL_SIZE - 4, 1,
                  t->board_bg, col);
}

static void tetris_enter(game_platform_t *platform)
{
    game_input_set_repeat(platform, 260, 75);
    game_input_set_slider_step(platform, 96);
    g.previous_ms = game_monotonic_ms();
    g.key3_held_since = 0;
    g.next_soft_drop = 0;
    tetris_init(&g.game, (uint32_t)(g.previous_ms ^ (uint64_t)getpid()));
}

static bool tetris_run_tick(game_platform_t *platform, bool has_slider,
                            const game_slider_state_t *slider,
                            int *best_score, bool *need_redraw)
{
    *need_redraw = true;
    uint64_t now = game_monotonic_ms();
    uint32_t elapsed = (uint32_t)(now - g.previous_ms);
    g.previous_ms = now;
    if(elapsed > 100) elapsed = 100;

    if(game_key_pressed(platform, GAME_KEY_BACK)) return false;

    if(g.game.game_over) {
        if(game_key_pressed(platform, GAME_KEY_OK))
            tetris_init(&g.game, (uint32_t)(now ^ (uint64_t)getpid()));
    } else {
        int left_steps = game_key_press_count(platform, GAME_KEY_UP);
        int right_steps = game_key_press_count(platform, GAME_KEY_DOWN);
        for(int i = 0; i < left_steps; i++) tetris_move(&g.game, -1);
        for(int i = 0; i < right_steps; i++) tetris_move(&g.game, 1);
        if(game_key_repeated(platform, GAME_KEY_UP)) tetris_move(&g.game, -1);
        if(game_key_repeated(platform, GAME_KEY_DOWN)) tetris_move(&g.game, 1);

        if(game_key_pressed(platform, GAME_KEY_OK)) {
            if(has_slider && slider->position >= DROP_ZONE_POS) {
                tetris_hard_drop(&g.game);
            } else {
                tetris_rotate(&g.game);
                g.key3_held_since = now;
                g.next_soft_drop = now + 300;
            }
        }
        if(game_key_down(platform, GAME_KEY_OK) &&
           g.key3_held_since != 0 && now >= g.next_soft_drop) {
            tetris_soft_drop(&g.game);
            g.next_soft_drop = now + 55;
        }
        if(!game_key_down(platform, GAME_KEY_OK)) g.key3_held_since = 0;
        tetris_tick(&g.game, elapsed);
    }

    if(g.game.score > *best_score) *best_score = g.game.score;
    return true;
}

static void tetris_draw(cg_ui_t *ui, game_framebuffer_t *fb, bool has_slider,
                        const game_slider_state_t *slider, int best_score)
{
    const cg_theme_t *t = cg_ui_theme(ui);
    const int bw = TETRIS_BOARD_WIDTH * CELL_SIZE;
    const int bh = TETRIS_BOARD_HEIGHT * CELL_SIZE;

    game_draw_fill(fb, t->bg);
    cg_draw_header(ui, fb, "俄罗斯方块", g.game.score, best_score);

    /* 棋盘容器与微弱辅助网格。 */
    cg_draw_frame(fb, BOARD_X - 2, BOARD_Y - 2, bw + 4, bh + 4, 2,
                  t->board_bg, t->border);
    uint32_t grid_col = t->light ? 0x18000000u : 0x16ffffffu;
    for(int x = 1; x < TETRIS_BOARD_WIDTH; x++)
        cg_draw_rect_alpha(fb, BOARD_X + x * CELL_SIZE, BOARD_Y, 1, bh, grid_col);
    for(int y = 1; y < TETRIS_BOARD_HEIGHT; y++)
        cg_draw_rect_alpha(fb, BOARD_X, BOARD_Y + y * CELL_SIZE, bw, 1, grid_col);

    int ghost_y = g.game.game_over ? g.game.active.y : tetris_ghost_y(&g.game);
    if(!g.game.game_over && ghost_y != g.game.active.y) {
        for(int py = 0; py < 4; py++) {
            for(int px = 0; px < 4; px++) {
                if(!tetris_piece_has_cell(g.game.active.type,
                                          g.game.active.rotation, px, py))
                    continue;
                int gx = g.game.active.x + px;
                int gy = ghost_y + py;
                if(gx >= 0 && gx < TETRIS_BOARD_WIDTH &&
                   gy >= 0 && gy < TETRIS_BOARD_HEIGHT &&
                   g.game.board[gy][gx] == 0)
                    draw_ghost_cell(t, fb, gx, gy);
            }
        }
    }

    for(int y = 0; y < TETRIS_BOARD_HEIGHT; y++) {
        for(int x = 0; x < TETRIS_BOARD_WIDTH; x++) {
            uint8_t cell = g.game.board[y][x];
            if(cell > 0) draw_cell(fb, x, y, piece_colors[cell - 1]);
            else if(tetris_active_has_cell(&g.game, x, y))
                draw_cell(fb, x, y, piece_colors[g.game.active.type]);
        }
    }

    /* 右侧信息卡：下一个 / 消行 / 等级。 */
    const int sx = 246;
    const int sw = 100;
    cg_draw_frame(fb, sx, BOARD_Y, sw, 108, 1, t->surface, t->border);
    cg_draw_text(ui, fb, CG_FONT_BODY, sx + 10, BOARD_Y + 8, 12, t->muted,
                 CG_ALIGN_LEFT, "下一个");
    for(int y = 0; y < 4; y++) {
        for(int x = 0; x < 4; x++) {
            if(tetris_piece_has_cell(g.game.next, 0, x, y))
                game_draw_rect(fb, sx + 18 + x * 16, BOARD_Y + 34 + y * 16,
                               14, 14, piece_colors[g.game.next]);
        }
    }

    char buf[32];
    cg_draw_frame(fb, sx, BOARD_Y + 120, sw, 58, 1, t->surface, t->border);
    cg_draw_text(ui, fb, CG_FONT_BODY, sx + 10, BOARD_Y + 128, 11, t->muted,
                 CG_ALIGN_LEFT, "消行");
    snprintf(buf, sizeof(buf), "%d", g.game.lines);
    cg_draw_text(ui, fb, CG_FONT_DISPLAY, sx + 10, BOARD_Y + 144, 24, t->text,
                 CG_ALIGN_LEFT, buf);

    cg_draw_frame(fb, sx, BOARD_Y + 188, sw, 58, 1, t->surface, t->border);
    cg_draw_text(ui, fb, CG_FONT_BODY, sx + 10, BOARD_Y + 196, 11, t->muted,
                 CG_ALIGN_LEFT, "等级");
    snprintf(buf, sizeof(buf), "%d", g.game.level);
    cg_draw_text(ui, fb, CG_FONT_DISPLAY, sx + 10, BOARD_Y + 212, 24, t->accent,
                 CG_ALIGN_LEFT, buf);

    /* 操作提示 */
    cg_draw_text(ui, fb, CG_FONT_BODY, sx + 4, BOARD_Y + 266, 11, t->muted,
                 CG_ALIGN_LEFT, has_slider ? "滑动  左右移" : "1/2  左右移");
    cg_draw_text(ui, fb, CG_FONT_BODY, sx + 4, BOARD_Y + 286, 11, t->muted,
                 CG_ALIGN_LEFT, has_slider ? "轻触  旋转" : "3  旋转/快落");
    cg_draw_text(ui, fb, CG_FONT_BODY, sx + 4, BOARD_Y + 306, 11, t->muted,
                 CG_ALIGN_LEFT, has_slider ? "长按  返回" : "4  返回");

    /* 底部落底触控区（对应滑条 800..1023）。 */
    if(has_slider) {
        bool in_drop = slider->down && slider->position >= DROP_ZONE_POS;
        uint32_t fill = in_drop ? t->accent : t->surface;
        uint32_t brd = in_drop ? t->accent : t->border;
        uint32_t fg = in_drop ? t->on_accent : t->text;
        uint32_t sub = in_drop ? t->on_accent : t->accent;
        cg_draw_frame(fb, sx, 496, sw, 114, 1, fill, brd);
        if(!in_drop) game_draw_rect(fb, sx, 496, sw, 3, t->accent);
        cg_draw_text(ui, fb, CG_FONT_BODY, sx + sw / 2, 526, 16, fg,
                     CG_ALIGN_CENTER, "轻触落底");
        cg_draw_text(ui, fb, CG_FONT_DISPLAY, sx + sw / 2, 554, 20, sub,
                     CG_ALIGN_CENTER, "DROP");
    }

    /* 底部状态条 */
    cg_draw_text(ui, fb, CG_FONT_BODY, 180, 616, 11, t->muted, CG_ALIGN_CENTER,
                 has_slider ? "滑动左右 · 轻触旋转 · 底部区直接落底 · 长按返回"
                            : "1/2 左右 · 3 旋转/按住快落 · 4 返回");

    if(g.game.game_over) {
        char score_line[48];
        snprintf(score_line, sizeof(score_line), "本局得分 %d  ·  消行 %d",
                 g.game.score, g.game.lines);
        cg_draw_modal(ui, fb, 250, 112, "游戏结束", t->danger, score_line,
                      has_slider ? "轻触重新开始 · 长按返回菜单"
                                 : "按 3 重新开始 · 按 4 返回菜单");
    }
    if(has_slider) cg_draw_touch_rail(ui, fb, slider);
}

static const cg_game_ops_t ops = {
    .name = "俄罗斯方块",
    .subtitle = "TETRIS",
    .hint_slider = "滑动左右 · 轻触旋转 · 底部落底",
    .hint_keys = "1/2 移动 · 3 旋转 · 4 返回",
    .enter = tetris_enter,
    .tick = tetris_run_tick,
    .draw = tetris_draw,
    .idle_ms = 8
};

const cg_game_ops_t *cg_game_tetris(void) { return &ops; }
