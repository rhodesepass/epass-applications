#pragma once

#include "platform.h"

typedef struct intro_video intro_video_t;

intro_video_t *intro_video_start(tutorial_platform_t *platform, const char *path);
/* elapsed_ms 从首帧提交后计时。0 继续，1 正常结束，负值为解码或显示失败。 */
int intro_video_step(intro_video_t *video, uint32_t elapsed_ms);
/* 只有教学帧已接管 VI 时才释放 video；失败时可重试。 */
bool intro_video_restore_page(intro_video_t *video);
void intro_video_destroy(intro_video_t *video);
