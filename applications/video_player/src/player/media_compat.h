#pragma once

#include <stdbool.h>
#include <stddef.h>

/* stream 打不开时，从容器里读视频四字码，写成一句原因。
 * 不含「媒体不兼容」前缀。zh/en 至少各留 96 字节。 */
void media_incompatible_reason(const char *path, char *zh, size_t zh_len,
                               char *en, size_t en_len);

/* 整屏提示：媒体不兼容 + 原因，以及本构建支持的视频/音频编码。 */
void media_format_notice(const char *reason_zh, const char *reason_en,
                         bool cn, char *out, size_t out_len);
