#include "intro.h"
#include "niccc.h"
#include "reel.h"
#include "scene.h"

#include <stdio.h>
#include <string.h>

static int check_reel(scene_t *scene, scene_part_t part, unsigned duration, uLong expected)
{
    if(!scene_select(scene, part) || scene->duration[part] != duration) return 0;
    uLong crc = 0;
    for(unsigned field = 0; field < duration; field++) {
        if(reel_advance(&scene->reel, field) != 1) return 0;
        crc = crc32(crc, (const Bytef *)scene->reel.pixels, sizeof(scene->reel.pixels));
    }
    return scene->reel.next_field == duration && crc == expected;
}

int main(void)
{
    static uint32_t tunnel[NICCC_HEIGHT][NICCC_WIDTH];
    static uint32_t out[NICCC_HEIGHT][NICCC_WIDTH+2];
    static scene_t scene;
    if(!scene_open(&scene, "scene1.bin") || !scene_select(&scene, SCENE_FLIGHT)) return 1;
    if(!niccc_init("tools/scene-atari.bin")) return 1;
    niccc_draw_frame(tunnel[0], sizeof(tunnel[0]), INTRO_TUNNEL_FRAME);
    memset(out, 0x5a, sizeof(out));
    for(int i = 0; i <= 100; i++)
        intro_flight(out[0], sizeof(out[0]), i/100.f, tunnel[0], 0);
    for(int y = 0; y < NICCC_HEIGHT; y++) {
        if(memcmp(out[y], tunnel[y], sizeof(tunnel[y])) != 0 ||
           out[y][NICCC_WIDTH] != 0x5a5a5a5a || out[y][NICCC_WIDTH+1] != 0x5a5a5a5a)
            return 1;
    }
    if(!check_reel(&scene, SCENE_OPENING, scene_display_tick(1351), 0x5e86c258u) ||
       !scene_select(&scene, SCENE_FLIGHT)) return 1;
    FILE *cadence = fopen("scene1.vbl", "rb");
    if(!cadence || fseek(cadence, INTRO_TUNNEL_FRAME, SEEK_SET)) return 1;
    static uint32_t decoded[NICCC_HEIGHT][NICCC_WIDTH];
    unsigned changing = 0;
    uLong previous = 0;
    unsigned pal = 550, field = 0;
    for(; field < scene_display_tick(pal); field++) {
        if(!scene_flight(&scene, field, decoded[0], sizeof(decoded[0]))) return 1;
    }
    for(int key = INTRO_TUNNEL_FRAME; key < niccc_frame_count(); key++) {
        int ticks = fgetc(cadence);
        if(ticks < 1) return 1;
        niccc_draw_frame(tunnel[0], sizeof(tunnel[0]), key);
        unsigned begin = field;
        pal += ticks;
        for(; field < scene_display_tick(pal); field++) {
            if(!scene_flight(&scene, field, decoded[0], sizeof(decoded[0]))) return 1;
            uLong crc = crc32(0, (const Bytef *)decoded, sizeof(decoded));
            changing += crc != previous;
            previous = crc;
            if(field == begin) {
                for(int y = 0; y < NICCC_HEIGHT; y++)
                    for(int x = 0; x < NICCC_WIDTH; x++)
                        if(decoded[y][x] != (tunnel[y][x] & 0xfff8fcf8u)) {
                            fprintf(stderr, "key %d differs at %d,%d\n", key,x,y);
                            return 1;
                        }
            }
        }
    }
    fclose(cadence);
    niccc_destroy();
    if(field != scene.duration[SCENE_FLIGHT] || changing < 13500) return 1;
    if(!check_reel(&scene, SCENE_OPENING, scene_display_tick(1351), 0x5e86c258u) ||
       !scene_select(&scene, SCENE_FLIGHT) ||
       !scene_flight(&scene, 0, decoded[0], sizeof(decoded[0]))) return 1;
    scene_close(&scene);
    return 0;
}
