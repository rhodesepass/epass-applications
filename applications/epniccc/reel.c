#include "reel.h"

#include <string.h>

enum { PIXELS = REEL_WIDTH*REEL_HEIGHT };

static unsigned le16(const uint8_t *p)
{
    return p[0] | (p[1] << 8);
}

int reel_begin(reel_t *reel)
{
    char magic[4];
    reel->next_field = 0;
    memset(reel->pixels, 0, sizeof(reel->pixels));
    return reel->file && gzread(reel->file, magic, 4) == 4 && !memcmp(magic, "EPR3", 4);
}

int reel_advance(reel_t *reel, unsigned field)
{
    static uint8_t data[6*PIXELS+512];
    while(field >= reel->next_field) {
        uint8_t header[7];
        int n = gzread(reel->file, header, sizeof(header));
        if(n == 0 && gzeof(reel->file)) return 0;
        if(n != sizeof(header)) return -1;
        unsigned ticks = le16(header), count = le16(header+2), colors = le16(header+4);
        if(!ticks || count > PIXELS || colors > 256 || header[6] > 1) return -1;
        int bytes = (colors ? 5 : 6)*count+2*colors;
        if(gzread(reel->file, data, bytes) != bytes) return -1;
        if(header[6]) memset(reel->pixels, 0, sizeof(reel->pixels));
        const uint8_t *gaps = data+2*count, *palette = gaps+2*count;
        const uint8_t *values = palette+2*colors;
        unsigned pos = 0;
        for(unsigned i = 0; i < count; i++) {
            unsigned length = data[i] | (data[count+i]<<8);
            pos += gaps[i] | (gaps[count+i]<<8);
            if(!length || pos+length > PIXELS) return -1;
            if(colors && values[i] >= colors) return -1;
            uint16_t color = colors ? le16(palette+2*values[i]) : le16(values+2*i);
            for(unsigned end = pos+length; pos < end; pos++) reel->pixels[pos] = color;
        }
        reel->next_field += ticks;
    }
    return 1;
}
