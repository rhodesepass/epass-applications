#include "media_files.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static bool matches(const char *name)
{
    const char *ext = strrchr(name, '.');
    return ext && !strcasecmp(ext, ".mp3");
}

int main(void)
{
    char directory[] = "/tmp/epass-playlist-XXXXXX";
    assert(mkdtemp(directory));
    assert(chdir(directory) == 0);
    assert(mkdir("subdir.mp3", 0700) == 0);
    const char *names[] = {"01.mp3", "02.MP3", "03.mp3", ".hidden.mp3", "02.lrc"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        FILE *f = fopen(names[i], "w");
        assert(f && !fclose(f));
    }
    media_files_t files;
    assert(media_files_load(&files, "./02.MP3", matches));
    assert(files.count == 3 && files.current == 1);
    for (size_t i = 0; i < files.count; ++i)
        assert(strcmp(strrchr(files.paths[i], '/') + 1, names[i]) == 0);
    media_files_free(&files);
    assert(media_files_load(&files, ".hidden.mp3", matches));
    assert(files.count == 4 && files.current == 0);
    media_files_free(&files);
    assert(!media_files_load(&files, "missing.mp3", matches));
    assert(!media_files_load(&files, "subdir.mp3", matches));
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) assert(!unlink(names[i]));
    assert(!rmdir("subdir.mp3"));
    assert(!chdir("/") && !rmdir(directory));
}
