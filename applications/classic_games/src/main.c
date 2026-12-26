#include "cg_ui.h"
#include "epass_game.h"
#include "games.h"

#include "epass/app.h"
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>

typedef struct {
    game_platform_t platform;
    cg_ui_t *ui;
    const cg_game_ops_t *games[CG_GAME_COUNT];
    int best_scores[CG_GAME_COUNT];
    int selected;
    int active; /* -1 = launcher, 0..CG_GAME_COUNT-1 = running game */
    bool dirty;
    bool prev_slider_down;
    int prev_slider_pos;
    unsigned prev_hold_progress;
} classic_games_app_t;

static void load_scores(int scores[CG_GAME_COUNT])
{
    char path[PATH_MAX];
    if(!epass_data_path(path, sizeof(path), "scores")) return;
    FILE *f = fopen(path, "r");
    if(!f) return;
    for(int i = 0; i < CG_GAME_COUNT; i++) {
        int v = 0;
        if(fscanf(f, "%d", &v) == 1 && v >= 0) scores[i] = v;
    }
    fclose(f);
}

static void save_scores(const int scores[CG_GAME_COUNT])
{
    char path[PATH_MAX], temp[PATH_MAX + 16];
    if(!epass_data_path(path, sizeof(path), "scores")) return;
    snprintf(temp, sizeof(temp), "%s.XXXXXX", path);
    int fd = mkstemp(temp);
    if(fd < 0) { perror("scores"); return; }
    FILE *f = fdopen(fd, "w");
    bool ok = f != NULL;
    if(f) {
        for(int i = 0; ok && i < CG_GAME_COUNT; i++)
            ok = fprintf(f, "%d\n", scores[i]) > 0;
        ok = ok && !fflush(f) && !fsync(fd);
        if(fclose(f)) ok = false;
    } else close(fd);
    if(!ok || rename(temp, path)) {
        perror("save scores");
        unlink(temp);
    }
}

static void draw_game_icon(const cg_theme_t *t, game_framebuffer_t *fb,
                           int id, int x, int y, bool selected)
{
    uint32_t bg = selected ? t->board_bg : t->bg;
    uint32_t brd = selected ? t->accent : t->border;
    cg_draw_frame(fb, x, y, 56, 56, 1, bg, brd);

    if(id == CG_GAME_TETRIS) {
        /* 经典 T 块 + I 块缩略图 */
        game_draw_rect(fb, x + 10, y + 14, 11, 11, 0xffb388ffu);
        game_draw_rect(fb, x + 22, y + 14, 11, 11, 0xffb388ffu);
        game_draw_rect(fb, x + 34, y + 14, 11, 11, 0xffb388ffu);
        game_draw_rect(fb, x + 22, y + 26, 11, 11, 0xffb388ffu);
        game_draw_rect(fb, x + 10, y + 38, 35, 8, 0xff38bdf8u);
    } else if(id == CG_GAME_2048) {
        /* 2x2 方块矩阵 */
        game_draw_rect(fb, x + 9, y + 9, 17, 17,
                       t->light ? 0xffede0c8u : 0xff2b3648u);
        game_draw_rect(fb, x + 30, y + 9, 17, 17, 0xffc77b30u);
        game_draw_rect(fb, x + 9, y + 30, 17, 17, 0xffe65c44u);
        game_draw_rect(fb, x + 30, y + 30, 17, 17, t->accent);
    } else if(id == CG_GAME_SNAKE) {
        /* 折线蛇身 + 食物点 */
        game_draw_rect(fb, x + 10, y + 34, 24, 9, 0xff2ec274u);
        game_draw_rect(fb, x + 25, y + 14, 9, 29, 0xff2ec274u);
        game_draw_rect(fb, x + 25, y + 14, 9, 9, t->accent);
        game_draw_rect(fb, x + 12, y + 14, 8, 8, t->danger);
    } else {
        /* 管道 + 小鸟剪影 */
        game_draw_rect(fb, x + 34, y + 6, 11, 16, 0xff2ec274u);
        game_draw_rect(fb, x + 34, y + 34, 11, 16, 0xff2ec274u);
        game_draw_rect(fb, x + 12, y + 22, 14, 14, t->accent);
        game_draw_rect(fb, x + 21, y + 25, 3, 3, 0xffffffffu);
        game_draw_rect(fb, x + 26, y + 27, 4, 4, t->danger);
    }
}

static void draw_launcher(classic_games_app_t *app, game_framebuffer_t *fb,
                          bool has_slider, const game_slider_state_t *slider)
{
    const cg_theme_t *t = cg_ui_theme(app->ui);
    game_draw_fill(fb, t->bg);

    /* 顶部标题栏：与系统其余应用保持一致的色块与字级。 */
    game_draw_rect(fb, 0, 0, GAME_LOGICAL_WIDTH, 76, t->surface);
    game_draw_rect(fb, 18, 22, 4, 30, t->accent);
    cg_draw_text(app->ui, fb, CG_FONT_BODY, 32, 18, 24, t->text, CG_ALIGN_LEFT,
                 "经典游戏");
    cg_draw_text(app->ui, fb, CG_FONT_DISPLAY, 32, 47, 13, t->muted,
                 CG_ALIGN_LEFT, "CLASSIC GAMES");
    cg_draw_text(app->ui, fb, CG_FONT_BODY, 342, 28, 12, t->muted,
                 CG_ALIGN_RIGHT, "4 款合集");
    game_draw_rect(fb, 0, 76, GAME_LOGICAL_WIDTH, 1, t->border);

    /* 四张游戏入口卡片。 */
    const int card_x = 18;
    const int card_w = 324;
    const int card_h = 104;
    const int card_gap = 14;
    const int start_y = 96;

    for(int i = 0; i < CG_GAME_COUNT; i++) {
        int cy = start_y + i * (card_h + card_gap);
        bool sel = (i == app->selected);
        uint32_t fill = sel ? t->surface_hi : t->surface;
        uint32_t brd = sel ? t->accent : t->border;

        cg_draw_frame(fb, card_x, cy, card_w, card_h, sel ? 2 : 1, fill, brd);
        if(sel) game_draw_rect(fb, card_x, cy, 5, card_h, t->accent);

        draw_game_icon(t, fb, i, card_x + 18, cy + 24, sel);

        const cg_game_ops_t *game = app->games[i];
        cg_draw_text(app->ui, fb, CG_FONT_BODY, card_x + 88, cy + 18, 19,
                     sel ? t->accent : t->text, CG_ALIGN_LEFT, game->name);
        cg_draw_text(app->ui, fb, CG_FONT_DISPLAY, card_x + 88, cy + 43, 13,
                     t->muted, CG_ALIGN_LEFT, game->subtitle);
        cg_draw_text(app->ui, fb, CG_FONT_BODY, card_x + 88, cy + 68, 12,
                     sel ? t->text : t->muted, CG_ALIGN_LEFT,
                     has_slider ? game->hint_slider : game->hint_keys);

        char best_buf[32];
        if(app->best_scores[i] > 0)
            snprintf(best_buf, sizeof(best_buf), "最高 %d", app->best_scores[i]);
        else
            snprintf(best_buf, sizeof(best_buf), "未记录");
        cg_draw_text(app->ui, fb, CG_FONT_BODY, card_x + card_w - 14, cy + 22,
                     12, app->best_scores[i] > 0 ? t->accent : t->muted,
                     CG_ALIGN_RIGHT, best_buf);
    }

    /* 底部操作提示栏。 */
    game_draw_rect(fb, 0, 582, GAME_LOGICAL_WIDTH, 1, t->border);
    game_draw_rect(fb, 0, 583, GAME_LOGICAL_WIDTH, 57, t->surface);
    cg_draw_text(app->ui, fb, CG_FONT_BODY, 180, 601, 13, t->muted,
                 CG_ALIGN_CENTER,
                 has_slider ? "滑动选择 · 轻触开始 · 长按退出"
                            : "1/2 选择 · 3 开始 · 4 退出");

    if(has_slider) cg_draw_touch_rail(app->ui, fb, slider);
}

static bool tick(void *userdata)
{
    classic_games_app_t *app = userdata;
    game_slider_state_t slider = {0};

    game_input_update(&app->platform);
    bool has_slider = game_input_slider_state(&app->platform, &slider);

    if(app->active < 0) {
        if(game_key_pressed(&app->platform, GAME_KEY_BACK)) return false;

        int up = game_key_press_count(&app->platform, GAME_KEY_UP);
        int down = game_key_press_count(&app->platform, GAME_KEY_DOWN);
        if(game_key_repeated(&app->platform, GAME_KEY_UP)) up++;
        if(game_key_repeated(&app->platform, GAME_KEY_DOWN)) down++;
        if(up > 0) {
            app->selected = (app->selected + CG_GAME_COUNT - (up % CG_GAME_COUNT)) %
                            CG_GAME_COUNT;
            app->dirty = true;
        }
        if(down > 0) {
            app->selected = (app->selected + down) % CG_GAME_COUNT;
            app->dirty = true;
        }
        if(has_slider &&
           (slider.down != app->prev_slider_down ||
            slider.hold_progress != app->prev_hold_progress ||
            (slider.down && slider.position != app->prev_slider_pos))) {
            app->dirty = true;
        }
        app->prev_slider_down = slider.down;
        app->prev_slider_pos = slider.position;
        app->prev_hold_progress = slider.hold_progress;

        if(game_key_pressed(&app->platform, GAME_KEY_OK)) {
            app->active = app->selected;
            app->games[app->active]->enter(&app->platform);
            app->dirty = true;
            return true;
        }

        if(app->dirty) {
            game_framebuffer_t fb;
            if(!game_platform_acquire_frame(&app->platform, &fb)) return false;
            draw_launcher(app, &fb, has_slider, &slider);
            if(!game_platform_present(&app->platform)) return false;
            app->dirty = false;
        }
        game_platform_idle(&app->platform, 12);
        return true;
    }

    const cg_game_ops_t *game = app->games[app->active];
    int prev_best = app->best_scores[app->active];
    bool need_redraw = app->dirty;
    bool keep_playing = game->tick(&app->platform, has_slider, &slider,
                                   &app->best_scores[app->active],
                                   &need_redraw);
    if(app->best_scores[app->active] != prev_best)
        save_scores(app->best_scores);

    if(!keep_playing) {
        app->active = -1;
        game_input_set_slider_step(&app->platform, 0);
        game_input_set_repeat(&app->platform, 350, 120);
        app->dirty = true;
        return true;
    }

    if(need_redraw) {
        game_framebuffer_t fb;
        if(!game_platform_acquire_frame(&app->platform, &fb)) return false;
        game->draw(app->ui, &fb, has_slider, &slider,
                   app->best_scores[app->active]);
        if(!game_platform_present(&app->platform)) return false;
        app->dirty = false;
    } else {
        /* 画面没变就让出 CPU。Flappy 对局中每帧都画，由显示线程的 vblank 节拍卡住。 */
        uint32_t idle = game->idle_ms ? game->idle_ms : 8;
        game_platform_idle(&app->platform, idle);
    }
    return true;
}

int main(int argc, char **argv)
{
    static classic_games_app_t app;

    if(!epass_init(argc, argv)) return 1;
    if(!game_platform_init(&app.platform)) {
        fprintf(stderr, "classic_games: platform initialization failed\n");
        return 1;
    }

    app.ui = cg_ui_create();
    if(!app.ui) {
        game_platform_destroy(&app.platform);
        return 1;
    }

    app.games[CG_GAME_TETRIS] = cg_game_tetris();
    app.games[CG_GAME_2048] = cg_game_2048();
    app.games[CG_GAME_SNAKE] = cg_game_snake();
    app.games[CG_GAME_FLAPPY] = cg_game_flappy();
    app.selected = 0;
    app.active = -1;
    app.dirty = true;
    load_scores(app.best_scores);

    game_run(&app.platform, tick, &app);

    save_scores(app.best_scores);
    cg_ui_destroy(app.ui);
    game_platform_destroy(&app.platform);
    return 0;
}
