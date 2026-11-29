#pragma once

#include <stdbool.h>

/* 模组自己的线程里循环播放。失败时画面照常走，状态里 playing 为 false。 */

typedef struct {
    bool playing;
    int order;
    int pattern;
    int row;
    int song_length;
    char title[24];
} audio_status_t;

bool audio_out_start(const char *mod_path);
void audio_out_stop(void);
void audio_out_status(audio_status_t *status);
