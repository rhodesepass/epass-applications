#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char **paths;
    size_t count;
    size_t current;
} media_files_t;

bool media_files_load(media_files_t *files, const char *start_path,
                      bool (*accept)(const char *name));
void media_files_free(media_files_t *files);
