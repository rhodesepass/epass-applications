#include "media_files.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int compare_paths(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static bool append(media_files_t *files, size_t *capacity, const char *path)
{
    if (files->count == *capacity) {
        if (*capacity > SIZE_MAX / sizeof(char *) / 2) return false;
        size_t next = *capacity ? 2 * *capacity : 32;
        char **paths = realloc(files->paths, next * sizeof(*paths));
        if (!paths) return false;
        files->paths = paths;
        *capacity = next;
    }
    char *copy = strdup(path);
    if (!copy) return false;
    files->paths[files->count++] = copy;
    return true;
}

bool media_files_load(media_files_t *files, const char *start_path,
                      bool (*accept)(const char *name))
{
    *files = (media_files_t){0};
    char start[PATH_MAX], path[PATH_MAX];
    struct stat st;
    if (!realpath(start_path, start) || stat(start, &st) || !S_ISREG(st.st_mode)) return false;
    const char *basename = strrchr(start, '/') + 1;
    size_t prefix = (size_t)(basename - start);
    memcpy(path, start, prefix);
    path[prefix] = '\0';
    DIR *dir = opendir(path);
    if (!dir) return false;
    size_t capacity = 0;
    if (!append(files, &capacity, start)) goto fail;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno) goto fail;
            break;
        }
        const char *name = entry->d_name;
        if (*name == '.' || !strcmp(name, basename) || !accept(name)) continue;
        size_t length = strlen(name);
        if (length >= sizeof(path) - prefix) continue;
        memcpy(path + prefix, name, length + 1);
        if (stat(path, &st) || !S_ISREG(st.st_mode)) continue;
        if (!append(files, &capacity, path)) goto fail;
    }
    closedir(dir);
    qsort(files->paths, files->count, sizeof(*files->paths), compare_paths);
    for (size_t i = 0; i < files->count; ++i) {
        if (!strcmp(files->paths[i], start)) {
            files->current = i;
            break;
        }
    }
    return true;
fail:
    closedir(dir);
    media_files_free(files);
    return false;
}

void media_files_free(media_files_t *files)
{
    for (size_t i = 0; i < files->count; ++i) free(files->paths[i]);
    free(files->paths);
    *files = (media_files_t){0};
}
