#include <assert.h>
#include <errno.h>
#include <sys/wait.h>
#include "../ebook_reader/src/reader/reader.h"

/* Score I/O is private to the launcher. No game or display should start here. */
#define main launcher_main
#include "../classic_games/src/main.c"
#undef main

static enum { NONE, SYNC_FAILED, RENAME_FAILED, INTERRUPTED } fault;

bool epass_data_path(char *path, size_t length, const char *name)
{
    const char *target = !strcmp(name, "scores") ? "scores" : "reading";
    assert(strlen(target) < length);
    strcpy(path, target);
    return true;
}

int __real_fsync(int fd);
int __real_rename(const char *from, const char *to);

int __wrap_fsync(int fd)
{
    if(fault != SYNC_FAILED) return __real_fsync(fd);
    errno = ENOSPC;
    return -1;
}

int __wrap_rename(const char *from, const char *to)
{
    if(fault == INTERRUPTED) {
        assert(!__real_rename(from, "interrupted"));
        _exit(7);
    }
    if(fault != RENAME_FAILED) return __real_rename(from, to);
    errno = EIO;
    return -1;
}

static void check_scores(int best)
{
    int scores[CG_GAME_COUNT] = {0};
    load_scores(scores);
    assert(!memcmp(scores, (int[]){best, 2, 3, 4}, sizeof(scores)));
}

int main(void)
{
    char dir[] = "/tmp/epass-state-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    ebook_document_t doc = {.path = "book.txt", .length = 500, .source_size = 500};
    ebook_state_t state, saved;
    ebook_state_defaults(&state);
    assert(ebook_state_save(&doc, &state));
    save_scores((int[]){1, 2, 3, 4});
    state.position = 345;
    state.bookmark_count = 1;
    state.bookmarks[0] = (ebook_bookmark_t){.offset = 345, .summary = "page"};
    for(fault = SYNC_FAILED; fault <= RENAME_FAILED; ++fault) {
        save_scores((int[]){9, 2, 3, 4});
        check_scores(1);
        assert(!ebook_state_save(&doc, &state));
        assert(ebook_state_load(&doc, &saved) && !saved.position && !saved.bookmark_count);
    }
    pid_t child = fork();
    assert(child >= 0);
    if(!child) {
        fault = INTERRUPTED;
        save_scores((int[]){9, 2, 3, 4});
        _exit(1);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 7);
    check_scores(1);
    fault = NONE;
    save_scores((int[]){9, 2, 3, 4});
    check_scores(9);
    assert(ebook_state_save(&doc, &state) && ebook_state_load(&doc, &saved));
    assert(saved.position == 345 && saved.bookmark_count == 1);
    assert(saved.bookmarks[0].offset == 345 && !strcmp(saved.bookmarks[0].summary, "page"));
    assert(!unlink("scores") && !unlink("reading") && !unlink("interrupted"));
    assert(!chdir("/") && !rmdir(dir));
}
