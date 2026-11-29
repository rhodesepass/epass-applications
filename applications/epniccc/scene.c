#include "scene.h"
#include "vector_flight.h"
#include <stdlib.h>

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (p[1]<<8) | (p[2]<<16) | ((uint32_t)p[3]<<24);
}

int scene_open(scene_t *scene, const char *path)
{
    uint8_t header[4+12*SCENE_PART_COUNT];
    struct stat st;
    scene->part = -1;
    scene->fd = open(path, O_RDONLY);
    if(scene->fd < 0) return 0;
    if(fstat(scene->fd, &st) || read(scene->fd, header, sizeof(header)) != sizeof(header) ||
       memcmp(header, "EPS6", 4)) goto error;
    uint64_t end = sizeof(header);
    for(int i = 0; i < SCENE_PART_COUNT; i++) {
        const uint8_t *p = header+4+i*12;
        scene->offset[i] = le32(p);
        scene->duration[i] = le32(p+8);
        if(scene->offset[i] != end || !le32(p+4) || !scene->duration[i]) goto error;
        end += le32(p+4);
    }
    if(end == (uint64_t)st.st_size) return 1;
error:
    scene_close(scene);
    return 0;
}

int scene_select(scene_t *scene, scene_part_t part)
{
    if(scene->part == (int)part) return 1;
    free(scene->flight);
    scene->flight = NULL;
    if(scene->reel.file) gzclose(scene->reel.file);
    scene->reel.file = NULL;
    if(lseek(scene->fd, scene->offset[part], SEEK_SET) < 0) return 0;
    int fd = dup(scene->fd);
    if(fd < 0) return 0;
    scene->reel.file = gzdopen(fd, "rb");
    if(!scene->reel.file) { close(fd); return 0; }
    scene->part = part;
    scene->reel.next_field = 0;
    if(part == SCENE_FLIGHT) {
        scene->flight = vector_flight_open(scene->reel.file, scene->duration[part]);
        return scene->flight != NULL;
    }
    return reel_begin(&scene->reel);
}

int scene_flight(scene_t *scene, unsigned field, uint32_t *pixels, int pitch)
{
    return vector_flight_draw(scene->flight, scene->reel.file, field, pixels, pitch);
}

void scene_close(scene_t *scene)
{
    free(scene->flight);
    scene->flight = NULL;
    if(scene->reel.file) gzclose(scene->reel.file);
    if(scene->fd >= 0) close(scene->fd);
    scene->reel.file = NULL;
    scene->fd = -1;
    scene->part = -1;
}
