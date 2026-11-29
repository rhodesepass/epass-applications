#pragma once

#include <stdbool.h>
#include <stdint.h>

/* STNICCC 2000 场景的原始几何。上屏的缩放和旋转不在这里做。 */
#define NICCC_WIDTH 256
#define NICCC_HEIGHT 200

bool niccc_init(const char *scene_path);
int niccc_frame_count(void);
void niccc_tween_layer(uint32_t *dst, int frame, int faces, const uint8_t *desc,
                       const float *xy);
/* pixels 一行 pitch 字节，宽高必须是 NICCC_WIDTH x NICCC_HEIGHT。
 * 帧之间是累加的：frame_idx 回头时从头重放。 */
void niccc_draw_frame(uint32_t *pixels, int pitch, int frame_idx);
void niccc_destroy(void);
