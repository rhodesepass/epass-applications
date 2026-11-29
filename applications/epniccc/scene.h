#pragma once

#include "reel.h"

static inline unsigned scene_display_tick(unsigned pal_field)
{
    return (pal_field*47u+20u)/40u;
}

static inline unsigned scene_pal_field(unsigned display_tick)
{
    return display_tick*40u/47u;
}

typedef enum { SCENE_OPENING, SCENE_FLIGHT, SCENE_PART_COUNT } scene_part_t;

typedef struct {
    int fd;
    struct vector_flight *flight;
    int part;
    unsigned offset[SCENE_PART_COUNT], duration[SCENE_PART_COUNT];
    reel_t reel;
} scene_t;

int scene_open(scene_t *scene, const char *path);
int scene_select(scene_t *scene, scene_part_t part);
int scene_flight(scene_t *scene, unsigned field, uint32_t *pixels, int pitch);
void scene_close(scene_t *scene);
