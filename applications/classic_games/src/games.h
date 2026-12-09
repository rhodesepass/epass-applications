#ifndef CLASSIC_GAMES_GAMES_H
#define CLASSIC_GAMES_GAMES_H

#include "cg_ui.h"
#include "epass_game.h"

#include <stdbool.h>

typedef enum {
    CG_GAME_TETRIS = 0,
    CG_GAME_2048,
    CG_GAME_SNAKE,
    CG_GAME_FLAPPY,
    CG_GAME_COUNT
} cg_game_id_t;

typedef struct {
    const char *name;
    const char *subtitle;
    const char *hint_slider;
    const char *hint_keys;
    void (*enter)(game_platform_t *platform);
    bool (*tick)(game_platform_t *platform, bool has_slider,
                 const game_slider_state_t *slider, int *best_score,
                 bool *need_redraw);
    void (*draw)(cg_ui_t *ui, game_framebuffer_t *fb, bool has_slider,
                 const game_slider_state_t *slider, int best_score);
    uint32_t idle_ms;
} cg_game_ops_t;

const cg_game_ops_t *cg_game_tetris(void);
const cg_game_ops_t *cg_game_2048(void);
const cg_game_ops_t *cg_game_snake(void);
const cg_game_ops_t *cg_game_flappy(void);

#endif
