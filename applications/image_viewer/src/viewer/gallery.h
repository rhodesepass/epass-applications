#pragma once

#include "media_files.h"

typedef media_files_t iv_gallery_t;

bool iv_gallery_is_image(const char *path);
bool iv_gallery_is_gif(const char *path);
bool iv_gallery_load(iv_gallery_t *gallery, const char *start_path);
void iv_gallery_free(iv_gallery_t *gallery);
const char *iv_gallery_current(const iv_gallery_t *gallery);
bool iv_gallery_prev(iv_gallery_t *gallery);
bool iv_gallery_next(iv_gallery_t *gallery);
