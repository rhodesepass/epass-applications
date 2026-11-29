#include "hud.h"

#include <stdio.h>
#include <string.h>

/* 和 epass_game 同一套 5x7 字模，列优先、低位在上。 */
static const uint8_t font5x7[96][5] = {
    {0, 0, 0, 0, 0},       {0, 0, 95, 0, 0},      {0, 7, 0, 7, 0},
    {20, 127, 20, 127, 20},{36, 42, 127, 42, 18}, {35, 19, 8, 100, 98},
    {54, 73, 85, 34, 80},  {0, 5, 3, 0, 0},       {0, 28, 34, 65, 0},
    {0, 65, 34, 28, 0},    {20, 8, 62, 8, 20},    {8, 8, 62, 8, 8},
    {0, 80, 48, 0, 0},     {8, 8, 8, 8, 8},       {0, 96, 96, 0, 0},
    {32, 16, 8, 4, 2},     {62, 81, 73, 69, 62},  {0, 66, 127, 64, 0},
    {66, 97, 81, 73, 70},  {33, 65, 69, 75, 49},  {24, 20, 18, 127, 16},
    {39, 69, 69, 69, 57},  {60, 74, 73, 73, 48},  {1, 113, 9, 5, 3},
    {54, 73, 73, 73, 54},  {6, 73, 73, 41, 30},   {0, 54, 54, 0, 0},
    {0, 86, 54, 0, 0},     {8, 20, 34, 65, 0},    {20, 20, 20, 20, 20},
    {0, 65, 34, 20, 8},    {2, 1, 81, 9, 6},      {50, 73, 121, 65, 62},
    {126, 17, 17, 17, 126},{127, 73, 73, 73, 54}, {62, 65, 65, 65, 34},
    {127, 65, 65, 34, 28}, {127, 73, 73, 73, 65}, {127, 9, 9, 9, 1},
    {62, 65, 73, 73, 122}, {127, 8, 8, 8, 127},   {0, 65, 127, 65, 0},
    {32, 64, 65, 63, 1},   {127, 8, 20, 34, 65},  {127, 64, 64, 64, 64},
    {127, 2, 12, 2, 127},  {127, 4, 8, 16, 127},  {62, 65, 65, 65, 62},
    {127, 9, 9, 9, 6},     {62, 65, 81, 33, 94},  {127, 9, 25, 41, 70},
    {70, 73, 73, 73, 49},  {1, 1, 127, 1, 1},     {63, 64, 64, 64, 63},
    {31, 32, 64, 32, 31},  {63, 64, 56, 64, 63},  {99, 20, 8, 20, 99},
    {3, 4, 120, 4, 3},     {97, 81, 73, 69, 67},  {0, 127, 65, 65, 0},
    {2, 4, 8, 16, 32},     {0, 65, 65, 127, 0},   {4, 2, 1, 2, 4},
    {64, 64, 64, 64, 64},  {0, 1, 2, 4, 0},       {32, 84, 84, 84, 120},
    {127, 72, 68, 68, 56}, {56, 68, 68, 68, 32},  {56, 68, 68, 72, 127},
    {56, 84, 84, 84, 24},  {8, 126, 9, 1, 2},     {12, 82, 82, 82, 62},
    {127, 8, 4, 4, 120},   {0, 68, 125, 64, 0},   {32, 64, 68, 61, 0},
    {127, 16, 40, 68, 0},  {0, 65, 127, 64, 0},   {124, 4, 24, 4, 120},
    {124, 8, 4, 4, 120},   {56, 68, 68, 68, 56},  {124, 20, 20, 20, 8},
    {8, 20, 20, 24, 124},  {124, 8, 4, 4, 8},     {72, 84, 84, 84, 32},
    {4, 63, 68, 64, 32},   {60, 64, 64, 32, 124}, {28, 32, 64, 32, 28},
    {60, 64, 48, 64, 60},  {68, 40, 16, 40, 68},  {12, 80, 80, 80, 60},
    {68, 100, 84, 76, 68}, {0, 8, 54, 65, 0},     {0, 0, 127, 0, 0},
    {0, 65, 54, 8, 0},     {2, 1, 2, 4, 2},       {127, 127, 127, 127, 127}};

static void land_px(uint32_t *dst, int dst_w, int dst_h, int stride,
                    int lx, int ly, uint32_t color)
{
    int sx = ly;
    int sy = dst_h - 1 - lx;
    if((unsigned)sx >= (unsigned)dst_w || (unsigned)sy >= (unsigned)dst_h) return;
    dst[sy * stride + sx] = color;
}

void hud_particle_title(uint32_t *dst, int pitch, unsigned field)
{
    static const char *lines[] = {"THIS IS", "*NOT* A", "ROCKCHIP DEMO"};
    int stride = pitch/4;
    for(int y = 0; y < TITLE_HEIGHT; y++)
        for(int x = 0; x < TITLE_WIDTH; x++) dst[y*stride+x] = 0xff202060;
    uint32_t seed = 2000;
    unsigned letter = 0;
    for(int line = 0; line < 3; line++) {
        int row_spacing = 4;
        int left = (TITLE_WIDTH - ((int)strlen(lines[line])*6-1)*4)/2;
        for(int i = 0; lines[line][i]; i++) {
            if(lines[line][i] == ' ') continue;
            unsigned start = letter++ * 12;
            if(field < start) continue;
            const uint8_t *glyph = font5x7[(unsigned char)lines[line][i]-32];
            for(int col = 0; col < 5; col++) for(int row = 0; row < 7; row++) {
                if(!(glyph[col] & (1u << row))) continue;
                seed = seed * 1664525u + 1013904223u;
                int remain = 5*(12-(int)(field-start));
                if(remain < 0) remain = 0;
                if(field > TITLE_FIELDS-25) remain = (int)(field-(TITLE_FIELDS-25))*2;
                int dx = (int)((seed>>9)&511)-256, dy = (int)((seed>>1)&255)-128;
                int x = left + (6*i+col)*4 + dx*remain*remain/4096;
                int y = 32 + line*54 + row*row_spacing + dy*remain*remain/4096;
                if(x < 0 || x+2 >= TITLE_WIDTH || y < 0 || y+2 >= TITLE_HEIGHT) continue;
                uint32_t color = line ? 0xffb2b2ff : 0xff8888da;
                for(int j = 0; j < 3; j++)
                    for(int k = 0; k < 3; k++) dst[(y+j)*stride+x+k] = color;
            }
        }
    }
}

static void land_rect(uint32_t *dst, int dst_w, int dst_h, int stride,
                      int x, int y, int w, int h, uint32_t color)
{
    for(int ly = y; ly < y + h; ly++)
        for(int lx = x; lx < x + w; lx++)
            land_px(dst, dst_w, dst_h, stride, lx, ly, color);
}

static void land_text(uint32_t *dst, int dst_w, int dst_h, int stride,
                      int x, int y, const char *text, int scale, uint32_t color)
{
    if(!text || scale <= 0) return;
    for(; *text; text++) {
        unsigned char c = (unsigned char)*text;
        const uint8_t *glyph;
        if(c < 32 || c > 127) c = '?';
        glyph = font5x7[c - 32];
        for(int col = 0; col < 5; col++) {
            for(int row = 0; row < 7; row++) {
                if(!(glyph[col] & (1u << row))) continue;
                land_rect(dst, dst_w, dst_h, stride,
                          x + col * scale, y + row * scale, scale, scale, color);
            }
        }
        x += 6 * scale;
    }
}

void hud_blit_logo(uint32_t *dst, int dst_w, int dst_h, int pitch,
                   const uint16_t *src, int src_w, int src_h)
{
    if(!dst || !src || dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0)
        return;
    int source_rows[dst_w];
    for(int sx = 0; sx < dst_w; sx++)
        source_rows[sx] = (int)((int64_t)sx * src_h / dst_w) * src_w;
    for(int sy = 0; sy < dst_h; sy++) {
        uint32_t *row = (uint32_t *)((uint8_t *)dst + (size_t)sy * (size_t)pitch);
        /* 与场景同一映射：竖屏 x 顺着横屏向下，竖屏 y 从下往上顺着横屏向右。 */
        int src_x = (int)((int64_t)(dst_h - 1 - sy) * src_w / dst_h);
        for(int sx = 0; sx < dst_w; sx++) {
            uint16_t p = src[source_rows[sx] + src_x];
            uint32_t r = ((p >> 11) & 0x1f) << 3;
            uint32_t g = ((p >> 5) & 0x3f) << 2;
            uint32_t b = (p & 0x1f) << 3;
            row[sx] = 0xff000000u | (r << 16) | (g << 8) | b;
        }
    }
}

void hud_clear(uint32_t *dst, int dst_w, int dst_h, int pitch, uint32_t argb)
{
    for(int y = 0; y < dst_h; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)dst + (size_t)y * (size_t)pitch);
        for(int x = 0; x < dst_w; x++) row[x] = argb;
    }
}

void hud_draw(uint32_t *dst, int dst_w, int dst_h, int pitch,
              int frame, int time_ms, bool show_time, const char *audio_line)
{
    char line[32];
    int stride = pitch / 4;
    const int scale = 2;

    land_rect(dst, dst_w, dst_h, stride, 6, 6, 168, 52, 0xc0000000u);
    snprintf(line, sizeof(line), "FRAME %d", frame);
    land_text(dst, dst_w, dst_h, stride, 10, 8, line, scale, 0xffffffffu);
    if(show_time) {
        snprintf(line, sizeof(line), "TIME %d", time_ms);
        land_text(dst, dst_w, dst_h, stride, 10, 24, line, scale, 0xffffffffu);
    }
    land_text(dst, dst_w, dst_h, stride, 10, 40,
              audio_line ? audio_line : "AUDIO --", scale, 0xffffffffu);
}
