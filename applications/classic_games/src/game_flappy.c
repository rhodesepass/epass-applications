#include "games.h"

#include <stdio.h>
#include <stdlib.h>

#define PLAY_TOP 57
#define PLAY_BOTTOM 604
#define GRAVITY 0.48f
#define JUMP_STRENGTH (-7.8f)
#define PIPE_SPEED 3.8f
#define PIPE_WIDTH 56
#define PIPE_GAP 168
#define BIRD_X 84
#define BIRD_SIZE 26
#define MAX_PIPES 3
#define GAME_OVER_COOLDOWN_MS 350u

typedef struct {
    float x;
    float gap_y;
    bool passed;
} flappy_pipe_t;

typedef enum {
    FLAPPY_START = 0,
    FLAPPY_PLAYING,
    FLAPPY_OVER
} flappy_state_t;

static struct {
    float bird_y;
    float velocity;
    flappy_pipe_t pipes[MAX_PIPES];
    int score;
    flappy_state_t state;
    uint64_t game_over_ms;
} g;

static float random_gap_y(void)
{
    int min_y = PLAY_TOP + 120;
    int max_y = PLAY_BOTTOM - 120;
    return (float)(min_y + rand() % (max_y - min_y));
}

static void reset_flappy(void)
{
    g.bird_y = (float)(PLAY_TOP + (PLAY_BOTTOM - PLAY_TOP) / 2);
    g.velocity = 0.0f;
    g.score = 0;
    g.state = FLAPPY_START;
    for(int i = 0; i < MAX_PIPES; i++) {
        g.pipes[i].x = (float)(GAME_LOGICAL_WIDTH +
                               i * (GAME_LOGICAL_WIDTH / 2 + PIPE_WIDTH));
        g.pipes[i].gap_y = random_gap_y();
        g.pipes[i].passed = false;
    }
}

static void flap(void)
{
    if(g.state == FLAPPY_OVER) {
        reset_flappy();
        return;
    }
    if(g.state == FLAPPY_START) g.state = FLAPPY_PLAYING;
    g.velocity = JUMP_STRENGTH;
}

static void flappy_enter(game_platform_t *platform)
{
    game_input_set_slider_step(platform, 0);
    srand((unsigned int)game_monotonic_ms());
    reset_flappy();
}

static bool flappy_tick(game_platform_t *platform, bool has_slider,
                        const game_slider_state_t *slider,
                        int *best_score, bool *need_redraw)
{
    *need_redraw = true;
    if(game_key_pressed(platform, GAME_KEY_BACK)) return false;

    if(g.state == FLAPPY_PLAYING) {
        if(has_slider) {
            if(slider->pressed) flap();
        } else if(game_key_pressed(platform, GAME_KEY_OK) ||
                  game_key_pressed(platform, GAME_KEY_UP)) {
            flap();
        }
    } else if(g.state == FLAPPY_START) {
        if(game_key_pressed(platform, GAME_KEY_OK) ||
           (!has_slider && game_key_pressed(platform, GAME_KEY_UP)))
            flap();
    } else {
        if(game_monotonic_ms() - g.game_over_ms >= GAME_OVER_COOLDOWN_MS &&
           (game_key_pressed(platform, GAME_KEY_OK) ||
            (!has_slider && game_key_pressed(platform, GAME_KEY_UP))))
            flap();
    }

    if(g.state == FLAPPY_PLAYING) {
        g.velocity += GRAVITY;
        g.bird_y += g.velocity;
        if(g.bird_y < (float)PLAY_TOP) {
            g.bird_y = (float)PLAY_TOP;
            g.velocity = 0.0f;
        }
        if(g.bird_y + BIRD_SIZE > (float)PLAY_BOTTOM) {
            g.state = FLAPPY_OVER;
            g.game_over_ms = game_monotonic_ms();
        }
        for(int i = 0; i < MAX_PIPES; i++) {
            g.pipes[i].x -= PIPE_SPEED;
            if(g.pipes[i].x + PIPE_WIDTH < 0.0f) {
                g.pipes[i].x += MAX_PIPES *
                                (GAME_LOGICAL_WIDTH / 2 + PIPE_WIDTH);
                g.pipes[i].gap_y = random_gap_y();
                g.pipes[i].passed = false;
            }
            if(BIRD_X + BIRD_SIZE > g.pipes[i].x &&
               BIRD_X < g.pipes[i].x + PIPE_WIDTH &&
               (g.bird_y < g.pipes[i].gap_y - PIPE_GAP / 2.0f ||
                g.bird_y + BIRD_SIZE > g.pipes[i].gap_y + PIPE_GAP / 2.0f)) {
                g.state = FLAPPY_OVER;
                g.game_over_ms = game_monotonic_ms();
            }
            if(!g.pipes[i].passed && g.pipes[i].x + PIPE_WIDTH < BIRD_X) {
                g.pipes[i].passed = true;
                g.score++;
            }
        }
    }

    if(g.score > *best_score) *best_score = g.score;
    return true;
}

static void flappy_draw(cg_ui_t *ui, game_framebuffer_t *fb, bool has_slider,
                        const game_slider_state_t *slider, int best_score)
{
    const cg_theme_t *t = cg_ui_theme(ui);

    /* 背景与天空分层色带（融合深/浅主题）。 */
    uint32_t sky_top = t->light ? 0xffe3ecefu : 0xff0d1624u;
    uint32_t sky_mid = t->light ? 0xffebeae0u : 0xff111d2eu;
    uint32_t pipe_body = t->light ? 0xff2d8a60u : 0xff227a57u;
    uint32_t pipe_hi = t->light ? 0xff42aa7au : 0xff34a876u;
    uint32_t pipe_cap = t->light ? 0xff226d4bu : 0xff1b6346u;

    game_draw_fill(fb, t->bg);
    game_draw_rect(fb, 0, PLAY_TOP, GAME_LOGICAL_WIDTH, 240, sky_top);
    game_draw_rect(fb, 0, PLAY_TOP + 240, GAME_LOGICAL_WIDTH,
                   PLAY_BOTTOM - PLAY_TOP - 240, sky_mid);

    /* 管道与管口帽檐。 */
    for(int i = 0; i < MAX_PIPES; i++) {
        int px = (int)g.pipes[i].x;
        int gy = (int)g.pipes[i].gap_y;
        int top_h = (gy - PIPE_GAP / 2) - PLAY_TOP;
        int bot_y = gy + PIPE_GAP / 2;
        int bot_h = PLAY_BOTTOM - bot_y;
        if(top_h > 0) {
            game_draw_rect(fb, px, PLAY_TOP, PIPE_WIDTH, top_h, pipe_body);
            game_draw_rect(fb, px + 6, PLAY_TOP, 8, top_h, pipe_hi);
            game_draw_rect(fb, px - 4, PLAY_TOP + top_h - 14,
                           PIPE_WIDTH + 8, 14, pipe_cap);
        }
        if(bot_h > 0) {
            game_draw_rect(fb, px, bot_y, PIPE_WIDTH, bot_h, pipe_body);
            game_draw_rect(fb, px + 6, bot_y, 8, bot_h, pipe_hi);
            game_draw_rect(fb, px - 4, bot_y, PIPE_WIDTH + 8, 14, pipe_cap);
        }
    }

    /* 地面条与底部提示栏。 */
    game_draw_rect(fb, 0, PLAY_BOTTOM, GAME_LOGICAL_WIDTH, 4, t->accent);
    game_draw_rect(fb, 0, PLAY_BOTTOM + 4, GAME_LOGICAL_WIDTH,
                   GAME_LOGICAL_HEIGHT - PLAY_BOTTOM - 4, t->surface);
    cg_draw_text(ui, fb, CG_FONT_BODY, 180, 614, 12, t->muted, CG_ALIGN_CENTER,
                 has_slider ? "轻触即跳 · 长按返回经典游戏"
                            : "按 3 / 1 跳跃 · 按 4 返回经典游戏");

    /* 小鸟（主体 + 翅膀 + 眼睛 + 鸟喙）。 */
    int by = (int)g.bird_y;
    game_draw_rect(fb, BIRD_X, by, BIRD_SIZE, BIRD_SIZE, t->accent);
    game_draw_rect(fb, BIRD_X + 3, by + 3, BIRD_SIZE - 6, 4, 0xffffd88au);
    game_draw_rect(fb, BIRD_X + 4, by + 13, 12, 7, 0xffe07b18u);
    game_draw_rect(fb, BIRD_X + 16, by + 6, 6, 6, 0xffffffffu);
    game_draw_rect(fb, BIRD_X + 19, by + 8, 3, 3, 0xff14130fu);
    game_draw_rect(fb, BIRD_X + BIRD_SIZE, by + 12, 6, 6, t->danger);

    /* 顶栏（最后画，遮住越界管道）。 */
    cg_draw_header(ui, fb, "Flappy Bird", g.score, best_score);

    if(g.state == FLAPPY_START) {
        cg_draw_modal(ui, fb, 232, 108, "准备起飞", t->accent,
                      has_slider ? "轻触开始 · 游戏中触摸即跳"
                                 : "按 3 或 1 开始跳跃",
                      has_slider ? "长按返回菜单" : "按 4 返回菜单");
    } else if(g.state == FLAPPY_OVER) {
        char info[48];
        snprintf(info, sizeof(info), "本局得分 %d  ·  最高 %d",
                 g.score, best_score);
        cg_draw_modal(ui, fb, 232, 112, "游戏结束", t->danger, info,
                      has_slider ? "轻触重新开始 · 长按返回菜单"
                                 : "按 3 重新开始 · 按 4 返回菜单");
    }
    if(has_slider) cg_draw_touch_rail(ui, fb, slider);
}

static const cg_game_ops_t ops = {
    .name = "Flappy Bird",
    .subtitle = "FLAPPY",
    .hint_slider = "触摸按下即跳 · 穿越管道",
    .hint_keys = "3/1 跳跃 · 4 返回",
    .enter = flappy_enter,
    .tick = flappy_tick,
    .draw = flappy_draw,
    .idle_ms = 0
};

const cg_game_ops_t *cg_game_flappy(void) { return &ops; }
