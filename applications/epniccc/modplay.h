#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Protracker 四声道。混音和走曲在调用线程里完成，不碰声卡。 */

typedef struct mod_player mod_player_t;

mod_player_t *mod_load(const char *path);
void mod_free(mod_player_t *player);

const char *mod_title(const mod_player_t *player);
int mod_song_length(const mod_player_t *player);
int mod_order(const mod_player_t *player);
int mod_pattern(const mod_player_t *player);
int mod_row(const mod_player_t *player);

/* 交错立体声 S16。曲子走到头自己回到开头，和外面的画面帧无关。 */
void mod_render(mod_player_t *player, int16_t *interleaved, int frames, int rate);
