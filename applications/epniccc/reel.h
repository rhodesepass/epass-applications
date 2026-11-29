#pragma once

#include <stdint.h>
#include <zlib.h>

enum { REEL_WIDTH = 320, REEL_HEIGHT = 200 };

typedef struct {
    gzFile file;
    unsigned next_field;
    uint16_t pixels[REEL_WIDTH * REEL_HEIGHT];
} reel_t;

int reel_begin(reel_t *reel);
/* 返回 1 表示当前画面有效，0 表示播放结束，-1 表示资源损坏。 */
int reel_advance(reel_t *reel, unsigned field);
