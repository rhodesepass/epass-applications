#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "hal_display.h"

enum { SCANOUT_WIDTH = 360, SCANOUT_HEIGHT = 200, CANVAS_WIDTH = 356 };

typedef struct {
    int x, y, w, h;
} scanout_rect_t;

bool scanout_open(hal_display_t *display, int screen_w, int screen_h);
void scanout_close(void);

/* 旋转源。一行 pitch 字节，尺寸 SCANOUT_WIDTH x SCANOUT_HEIGHT。 */
uint32_t *scanout_source(int *pitch);

/* 横屏源图写在左上角，旋转后的裁窗与目标位置在同一次提交中更新。 */
bool scanout_present(const scanout_rect_t *video, uint32_t ui_fb);
