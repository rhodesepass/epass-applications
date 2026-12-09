#include "gallery.h"

#include <ctype.h>
#include <string.h>

static const char *extensions[] = {".jpg", ".jpeg", ".png", ".bmp", ".gif"};
#define EXTENSION_COUNT (sizeof(extensions) / sizeof(extensions[0]))

static const char *path_extension(const char *path)
{
    const char *base = strrchr(path, '/');
    const char *dot = strrchr(base ? base + 1 : path, '.');
    return dot;
}

static bool extension_equals(const char *ext, const char *wanted)
{
    while(*ext && *wanted) {
        if(tolower((unsigned char)*ext) != (unsigned char)*wanted) return false;
        ext++;
        wanted++;
    }
    return *ext == '\0' && *wanted == '\0';
}

bool iv_gallery_is_image(const char *path)
{
    const char *ext = path_extension(path);
    if(!ext) return false;
    for(size_t i = 0; i < EXTENSION_COUNT; i++)
        if(extension_equals(ext, extensions[i])) return true;
    return false;
}

bool iv_gallery_is_gif(const char *path)
{
    const char *ext = path_extension(path);
    return ext && extension_equals(ext, ".gif");
}

bool iv_gallery_load(iv_gallery_t *gallery, const char *start_path)
{
    return media_files_load(gallery, start_path, iv_gallery_is_image);
}

void iv_gallery_free(iv_gallery_t *gallery)
{
    media_files_free(gallery);
}

const char *iv_gallery_current(const iv_gallery_t *gallery)
{
    return gallery->paths[gallery->current];
}

bool iv_gallery_prev(iv_gallery_t *gallery)
{
    if(gallery->current == 0) return false;
    gallery->current--;
    return true;
}

bool iv_gallery_next(iv_gallery_t *gallery)
{
    if(gallery->current + 1 >= gallery->count) return false;
    gallery->current++;
    return true;
}
