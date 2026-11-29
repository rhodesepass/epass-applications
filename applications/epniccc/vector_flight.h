#pragma once

#include <stdint.h>
#include <zlib.h>

typedef struct vector_flight vector_flight_t;
vector_flight_t *vector_flight_open(gzFile file, unsigned duration);
int vector_flight_draw(vector_flight_t *v, gzFile file, unsigned tick, uint32_t *dst, int pitch);
