#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LOGO_WIDTH 512
#define LOGO_HEIGHT 320

enum { TITLE_WIDTH = 356, TITLE_HEIGHT = 200, TITLE_FIELDS = 375 };
void hud_particle_title(uint32_t *dst, int pitch, unsigned field);

/* 把横屏 logo 按和场景一样的 90° 逆时针铺进竖屏 UI 缓冲。 */
void hud_blit_logo(uint32_t *dst, int dst_w, int dst_h, int pitch,
                   const uint16_t *src, int src_w, int src_h);

void hud_clear(uint32_t *dst, int dst_w, int dst_h, int pitch, uint32_t argb);

/* 字是横过来的：竖屏左边 = 横屏画面的上沿。 */
void hud_draw(uint32_t *dst, int dst_w, int dst_h, int pitch,
              int frame, int time_ms, bool show_time, const char *audio_line);
