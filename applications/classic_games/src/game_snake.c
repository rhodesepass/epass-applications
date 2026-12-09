#include "games.h"
#include "snake_logic.h"

#include <stdio.h>
#include <string.h>

#define BOARD_X 20
#define BOARD_Y 88
#define CELL_SIZE 20
#define BOARD_W (SNAKE_GRID_WIDTH * CELL_SIZE)
#define BOARD_H (SNAKE_GRID_HEIGHT * CELL_SIZE)

static struct {
    snake_game_t game;
    uint64_t next_step;
    bool turned_this_step;
} g;

static snake_direction_t snake_heading(const snake_game_t *game)
{
    if(game->length >= 2) {
        int dx = game->body[0].x - game->body[1].x;
        int dy = game->body[0].y - game->body[1].y;
        if(dx > 0) return SNAKE_DIRECTION_RIGHT;
        if(dx < 0) return SNAKE_DIRECTION_LEFT;
        if(dy > 0) return SNAKE_DIRECTION_DOWN;
        if(dy < 0) return SNAKE_DIRECTION_UP;
    }
    return game->direction;
}

static bool is_horizontal(snake_direction_t dir)
{
    return dir == SNAKE_DIRECTION_LEFT || dir == SNAKE_DIRECTION_RIGHT;
}

static void snake_enter(game_platform_t *platform)
{
    game_input_set_repeat(platform, 300, 120);
    game_input_set_slider_step(platform, 180);
    memset(&g, 0, sizeof(g));
    snake_game_init(&g.game, (uint32_t)game_monotonic_ms());
    g.next_step = game_monotonic_ms();
}

static bool snake_run_tick(game_platform_t *platform, bool has_slider,
                           const game_slider_state_t *slider,
                           int *best_score, bool *need_redraw)
{
    (void)slider;
    *need_redraw = true;
    if(game_key_pressed(platform, GAME_KEY_BACK)) return false;

    if(has_slider) {
        if(g.game.state == SNAKE_STATE_RUNNING && !g.turned_this_step) {
            bool horiz = is_horizontal(snake_heading(&g.game));
            if(game_key_pressed(platform, GAME_KEY_UP)) {
                g.game.direction = horiz ? SNAKE_DIRECTION_UP
                                         : SNAKE_DIRECTION_LEFT;
                g.turned_this_step = true;
            } else if(game_key_pressed(platform, GAME_KEY_DOWN)) {
                g.game.direction = horiz ? SNAKE_DIRECTION_DOWN
                                         : SNAKE_DIRECTION_RIGHT;
                g.turned_this_step = true;
            }
        }
    } else {
        if(game_key_pressed(platform, GAME_KEY_UP) ||
           game_key_repeated(platform, GAME_KEY_UP))
            snake_game_turn_left(&g.game);
        if(game_key_pressed(platform, GAME_KEY_DOWN) ||
           game_key_repeated(platform, GAME_KEY_DOWN))
            snake_game_turn_right(&g.game);
    }

    if(game_key_pressed(platform, GAME_KEY_OK)) {
        if(g.game.state == SNAKE_STATE_READY) {
            snake_game_start(&g.game);
            g.turned_this_step = false;
        } else if(g.game.state == SNAKE_STATE_GAME_OVER) {
            snake_game_init(&g.game, (uint32_t)game_monotonic_ms());
            snake_game_start(&g.game);
            g.turned_this_step = false;
        } else {
            snake_game_toggle_pause(&g.game);
        }
        g.next_step = game_monotonic_ms();
    }

    uint64_t now = game_monotonic_ms();
    unsigned step_ms = g.game.score < 240
                           ? 180u - (unsigned)g.game.score / 3u
                           : 100u;
    if(g.game.state == SNAKE_STATE_RUNNING && now >= g.next_step) {
        snake_game_step(&g.game);
        g.turned_this_step = false;
        g.next_step = now + step_ms;
    }

    if(g.game.score > *best_score) *best_score = g.game.score;
    return true;
}

static void snake_draw(cg_ui_t *ui, game_framebuffer_t *fb, bool has_slider,
                       const game_slider_state_t *slider, int best_score)
{
    const cg_theme_t *t = cg_ui_theme(ui);

    game_draw_fill(fb, t->bg);
    cg_draw_header(ui, fb, "贪吃蛇", g.game.score, best_score);

    cg_draw_frame(fb, BOARD_X - 2, BOARD_Y - 2, BOARD_W + 4, BOARD_H + 4, 2,
                  t->board_bg, t->border);

    /* 棋盘细微点阵网格。 */
    uint32_t dot_col = t->light ? 0x20000000u : 0x18ffffffu;
    for(int y = 0; y < SNAKE_GRID_HEIGHT; y++) {
        for(int x = 0; x < SNAKE_GRID_WIDTH; x++) {
            cg_draw_rect_alpha(fb, BOARD_X + x * CELL_SIZE + CELL_SIZE / 2,
                               BOARD_Y + y * CELL_SIZE + CELL_SIZE / 2,
                               2, 2, dot_col);
        }
    }

    /* 食物：外圈柔光 + 中心亮块。 */
    int fx = BOARD_X + g.game.food.x * CELL_SIZE;
    int fy = BOARD_Y + g.game.food.y * CELL_SIZE;
    cg_draw_rect_alpha(fb, fx + 1, fy + 1, CELL_SIZE - 2, CELL_SIZE - 2,
                       0x44ff6b6bu);
    game_draw_rect(fb, fx + 4, fy + 4, CELL_SIZE - 8, CELL_SIZE - 8,
                   t->danger);

    /* 蛇身与蛇头。 */
    uint32_t body_col = t->light ? 0xff229a59u : 0xff2ec274u;
    uint32_t head_col = t->accent;
    for(size_t i = g.game.length; i-- > 0;) {
        const snake_point_t p = g.game.body[i];
        int sx = BOARD_X + p.x * CELL_SIZE;
        int sy = BOARD_Y + p.y * CELL_SIZE;
        if(i == 0) {
            game_draw_rect(fb, sx + 1, sy + 1, CELL_SIZE - 2, CELL_SIZE - 2,
                           head_col);
            cg_draw_rect_alpha(fb, sx + 3, sy + 3, CELL_SIZE - 6, 3,
                               0x66ffffffu);
        } else {
            game_draw_rect(fb, sx + 2, sy + 2, CELL_SIZE - 4, CELL_SIZE - 4,
                           body_col);
        }
    }

    /* 底部实时方向提示卡。 */
    cg_draw_frame(fb, 20, 506, 320, 96, 1, t->surface, t->border);
    bool horiz = is_horizontal(snake_heading(&g.game));
    cg_draw_text(ui, fb, CG_FONT_BODY, 180, 522, 14, t->text, CG_ALIGN_CENTER,
                 has_slider
                     ? (horiz ? "上滑 向上   ·   下滑 向下"
                              : "上滑 向左   ·   下滑 向右")
                     : "1 左转   ·   2 右转");
    cg_draw_text(ui, fb, CG_FONT_BODY, 180, 550, 13, t->accent, CG_ALIGN_CENTER,
                 has_slider ? "轻触开始 / 暂停" : "按 3 开始 / 暂停");
    cg_draw_text(ui, fb, CG_FONT_BODY, 180, 574, 12, t->muted, CG_ALIGN_CENTER,
                 has_slider ? "长按返回经典游戏" : "按 4 返回经典游戏");

    if(g.game.state != SNAKE_STATE_RUNNING) {
        if(g.game.state == SNAKE_STATE_READY) {
            cg_draw_modal(ui, fb, 232, 108, "准备开始", t->accent,
                          has_slider ? "轻触触摸条出发" : "按 3 开始游戏",
                          has_slider ? "长按返回菜单" : "按 4 返回菜单");
        } else if(g.game.state == SNAKE_STATE_PAUSED) {
            cg_draw_modal(ui, fb, 232, 108, "已暂停", t->accent,
                          has_slider ? "轻触继续游戏" : "按 3 继续游戏",
                          has_slider ? "长按返回菜单" : "按 4 返回菜单");
        } else {
            char info[48];
            snprintf(info, sizeof(info), "本局得分 %d  ·  长度 %zu",
                     g.game.score, g.game.length);
            cg_draw_modal(ui, fb, 232, 112,
                          g.game.won ? "通关成功" : "游戏结束",
                          g.game.won ? t->success : t->danger, info,
                          has_slider ? "轻触重新开始 · 长按返回菜单"
                                     : "按 3 重新开始 · 按 4 返回菜单");
        }
    }
    if(has_slider) cg_draw_touch_rail(ui, fb, slider);
}

static const cg_game_ops_t ops = {
    .name = "贪吃蛇",
    .subtitle = "SNAKE",
    .hint_slider = "滑动按屏幕转向 · 轻触暂停",
    .hint_keys = "1/2 转向 · 3 暂停 · 4 返回",
    .enter = snake_enter,
    .tick = snake_run_tick,
    .draw = snake_draw,
    .idle_ms = 12
};

const cg_game_ops_t *cg_game_snake(void) { return &ops; }
