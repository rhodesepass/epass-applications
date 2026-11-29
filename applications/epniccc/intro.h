#pragma once

#include <stdint.h>
#include <zlib.h>

enum { INTRO_TUNNEL_FRAME = 74 };
int intro_read_model(gzFile stream);

void intro_flight(uint32_t *pixels, int pitch, float progress, const uint32_t *tunnel,
                  unsigned flash);
