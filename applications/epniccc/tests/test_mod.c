#include "modplay.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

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

#ifndef NICCC_MOD_PATH
#define NICCC_MOD_PATH "checknobankh.mod"
#endif

int main(void)
{
    mod_player_t *player = mod_load(NICCC_MOD_PATH);
    int16_t *pcm;
    int peak = 0;
    int row0, order_later;
    const int frames = 44100 * 2;

    assert(player);
    assert(mod_title(player)[0] != 0);
    assert(mod_song_length(player) > 1);
    row0 = mod_row(player);
    pcm = calloc((size_t)frames * 2, sizeof(int16_t));
    assert(pcm);
    mod_render(player, pcm, frames, 44100);
    for(int i = 0; i < frames * 2; i++) {
        int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if(v > peak) peak = v;
    }
    order_later = mod_order(player);
    assert(peak > 1000);
    assert(peak <= 4096);
    assert(mod_row(player) != row0 || order_later > 0);
    /* 再渲一段，曲子自己往下走，不依赖外面的帧号。 */
    mod_render(player, pcm, 44100, 44100);
    assert(mod_order(player) >= order_later);

    free(pcm);
    mod_free(player);
    puts("epniccc mod tests passed");
    return 0;
}
