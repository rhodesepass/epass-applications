#pragma once
#include <stdatomic.h>
#include <stdint.h>

/* --stream-v1 passes two inherited memfds, the sparse MP4 and this shared page.
 * Each reader publishes the start of its current sample, never the next byte. */
typedef struct {
    uint32_t length;
    atomic_uint available;
    atomic_uint video;
    atomic_uint audio;
    atomic_uint waiting;
    atomic_uint failed;
    atomic_uint started;
} epass_stream_t;
