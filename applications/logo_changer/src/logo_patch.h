#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LOGO_PATCH_IMAGE_W 360
#define LOGO_PATCH_IMAGE_H 640
#define LOGO_PATCH_RAW_SIZE (LOGO_PATCH_IMAGE_W * LOGO_PATCH_IMAGE_H * 2)

/* 将 image_path 转换为 360x640 RGB565(gzip)，等长写入 boot 分区 logo 槽位。
 * 成功返回 0；失败返回 -1 并填充 error。 */
int logo_patch_apply(const char *image_path, char *error, size_t error_size);
