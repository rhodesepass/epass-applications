#include "niccc.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef assert
#undef assert
#endif
#define assert(condition)                                                     \
    do {                                                                      \
        if(!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: assertion failed: %s\n", __FILE__,       \
                    __LINE__, #condition);                                    \
            abort();                                                          \
        }                                                                     \
    } while(0)

#ifndef NICCC_TEST_SCENE_PATH
#define NICCC_TEST_SCENE_PATH "scene1.bin"
#endif

enum { GUARD = 64, PAD = 36, SENTINEL = 0x5a };

static uint32_t *make_fb(int *pitch)
{
    *pitch = NICCC_WIDTH * (int)sizeof(uint32_t) + PAD;
    size_t bytes = (size_t)GUARD + (size_t)*pitch * NICCC_HEIGHT + GUARD;
    uint8_t *raw = malloc(bytes);
    assert(raw);
    memset(raw, SENTINEL, bytes);
    return (uint32_t *)(void *)(raw + GUARD);
}

static void check_guards(uint8_t *raw, int pitch)
{
    size_t payload = (size_t)pitch * NICCC_HEIGHT;
    for(size_t i = 0; i < GUARD; i++) assert(raw[i] == SENTINEL);
    for(size_t i = 0; i < GUARD; i++) assert(raw[GUARD + payload + i] == SENTINEL);
    for(int y = 0; y < NICCC_HEIGHT; y++) {
        const uint8_t *pad =
            raw + GUARD + (size_t)y * (size_t)pitch + NICCC_WIDTH * sizeof(uint32_t);
        for(int i = 0; i < PAD; i++) assert(pad[i] == SENTINEL);
    }
}

int main(void)
{
    int pitch = 0;
    uint32_t *fb = make_fb(&pitch);
    uint8_t *raw = (uint8_t *)fb - GUARD;
    uint32_t first[64];
    size_t colored = 0;

    assert(niccc_init(NICCC_TEST_SCENE_PATH));
    assert(niccc_frame_count() > 100);

    niccc_draw_frame(fb, pitch, 0);
    check_guards(raw, pitch);
    for(int i = 0; i < 64; i++) first[i] = fb[i];
    for(int y = 0; y < NICCC_HEIGHT; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)fb + (size_t)y * (size_t)pitch);
        for(int x = 0; x < NICCC_WIDTH; x++)
            if(row[x] != 0xff000000u && row[x] != 0x5a5a5a5au) colored++;
    }
    assert(colored > 100);

    niccc_draw_frame(fb, pitch, niccc_frame_count() - 1);
    check_guards(raw, pitch);
    niccc_draw_frame(fb, pitch, 0);
    check_guards(raw, pitch);
    for(int i = 0; i < 64; i++) assert(fb[i] == first[i]);

    niccc_destroy();
    free(raw);
    puts("epniccc renderer tests passed");
    return 0;
}
