#include "niccc.h"

#include <stddef.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t offset;
    uint8_t flags;
    uint32_t palette_argb[16];
} niccc_frame_meta_t;

static uint8_t *g_stream;
static size_t g_stream_size;
static niccc_frame_meta_t *g_frames;
static int g_frame_count;
static bool g_index_ready;
static uint32_t g_fb[NICCC_WIDTH * NICCC_HEIGHT];
static int g_last_rendered_frame = -1;

static inline uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint8_t ste_channel(unsigned v)
{
    return (uint8_t)((((v & 7u) << 1) | ((v >> 3) & 1u)) * 17u);
}

static inline uint32_t atari_st_to_argb(uint16_t st)
{
    return 0xff000000u | ((uint32_t)ste_channel(st >> 8) << 16) |
           ((uint32_t)ste_channel(st >> 4) << 8) | ste_channel(st);
}

static void fill_black(void)
{
    for(int i = 0; i < NICCC_WIDTH * NICCC_HEIGHT; i++)
        g_fb[i] = 0xff000000u;
}

static inline int clamp_int(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static void fill_polygon_even_odd(const int *xs, const int *ys, int n,
                                  uint32_t color)
{
    if(!xs || !ys || n < 3) return;

    int miny = ys[0], maxy = ys[0];
    for(int i = 1; i < n; i++) {
        if(ys[i] < miny) miny = ys[i];
        if(ys[i] > maxy) maxy = ys[i];
    }
    miny = clamp_int(miny, 0, NICCC_HEIGHT - 1);
    maxy = clamp_int(maxy, 0, NICCC_HEIGHT - 1);
    if(miny > maxy) return;

    int xints[32];
    for(int y = miny; y <= maxy; y++) {
        int cnt = 0;
        const int64_t y_fp = ((int64_t)y << 16) + 0x8000;

        for(int i = 0; i < n; i++) {
            const int j = (i + 1) % n;
            const int x0 = xs[i], y0 = ys[i];
            const int x1 = xs[j], y1 = ys[j];
            if(y0 == y1) continue;

            const int ymin = y0 < y1 ? y0 : y1;
            const int ymax = y0 < y1 ? y1 : y0;
            if(y < ymin || y >= ymax) continue;

            const int dy = y1 - y0;
            const int dx = x1 - x0;
            const int64_t x_fp = ((int64_t)x0 << 16) +
                                 ((y_fp - ((int64_t)y0 << 16)) * dx) / dy;
            if(cnt < (int)(sizeof(xints) / sizeof(xints[0])))
                xints[cnt++] = (int)(x_fp >> 16);
        }
        if(cnt < 2) continue;

        for(int i = 1; i < cnt; i++) {
            int key = xints[i];
            int k = i - 1;
            while(k >= 0 && xints[k] > key) {
                xints[k + 1] = xints[k];
                k--;
            }
            xints[k + 1] = key;
        }

        for(int i = 0; i + 1 < cnt; i += 2) {
            int x0 = xints[i];
            int x1 = xints[i + 1];
            if(x0 > x1) {
                const int tmp = x0;
                x0 = x1;
                x1 = tmp;
            }
            int start = clamp_int(x0, 0, NICCC_WIDTH);
            int end = clamp_int(x1, 0, NICCC_WIDTH);
            if(start >= end) continue;
            uint32_t *row = g_fb + y * NICCC_WIDTH;
            for(int x = start; x < end; x++) row[x] = color;
        }
    }
}

static inline bool need_bytes(size_t off, size_t need)
{
    return g_stream && (off + need) <= g_stream_size;
}

static size_t align_next_64k(size_t off)
{
    return (off + 0xffffu) & ~0xffffu;
}

static bool build_frame_index_once(void)
{
    if(g_index_ready) return true;
    if(!g_stream || g_stream_size < 1) return false;

    uint16_t pal_st[16] = {0};
    int cap = 2048;
    g_frames = malloc((size_t)cap * sizeof(*g_frames));
    if(!g_frames) return false;

    size_t off = 0;
    int frame_count = 0;
    bool done = false;

    while(!done && off < g_stream_size) {
        if(!need_bytes(off, 1)) break;
        const uint8_t flags = g_stream[off];

        if(frame_count >= cap) {
            cap *= 2;
            niccc_frame_meta_t *nf =
                realloc(g_frames, (size_t)cap * sizeof(*g_frames));
            if(!nf) break;
            g_frames = nf;
        }

        g_frames[frame_count].offset = (uint32_t)off;
        g_frames[frame_count].flags = flags;

        size_t p = off + 1;
        if(flags & 0x02) {
            if(!need_bytes(p, 2)) break;
            const uint16_t mask = read_be16(g_stream + p);
            p += 2;
            for(int b = 15; b >= 0; b--) {
                if((mask >> b) & 1u) {
                    if(!need_bytes(p, 2)) {
                        done = true;
                        break;
                    }
                    pal_st[15 - b] = read_be16(g_stream + p);
                    p += 2;
                }
            }
            if(done) break;
        }

        for(int i = 0; i < 16; i++)
            g_frames[frame_count].palette_argb[i] = atari_st_to_argb(pal_st[i]);

        const bool indexed = (flags & 0x04) != 0;
        if(indexed) {
            if(!need_bytes(p, 1)) break;
            const uint8_t nverts = g_stream[p++];
            const size_t vbytes = (size_t)nverts * 2u;
            if(!need_bytes(p, vbytes)) break;
            p += vbytes;

            while(1) {
                if(!need_bytes(p, 1)) {
                    done = true;
                    break;
                }
                const uint8_t desc = g_stream[p++];
                if(desc == 0xff) {
                    off = p;
                    break;
                }
                if(desc == 0xfe) {
                    off = align_next_64k(p);
                    break;
                }
                if(desc == 0xfd) {
                    done = true;
                    off = p;
                    break;
                }
                const int vcnt = (int)(desc & 0x0f);
                if(vcnt < 3 || vcnt > 15) {
                    done = true;
                    break;
                }
                if(!need_bytes(p, (size_t)vcnt)) {
                    done = true;
                    break;
                }
                p += (size_t)vcnt;
            }
            if(done) {
                frame_count++;
                break;
            }
        } else {
            while(1) {
                if(!need_bytes(p, 1)) {
                    done = true;
                    break;
                }
                const uint8_t desc = g_stream[p++];
                if(desc == 0xff) {
                    off = p;
                    break;
                }
                if(desc == 0xfe) {
                    off = align_next_64k(p);
                    break;
                }
                if(desc == 0xfd) {
                    done = true;
                    off = p;
                    break;
                }
                const int vcnt = (int)(desc & 0x0f);
                if(vcnt < 3 || vcnt > 15) {
                    done = true;
                    break;
                }
                const size_t need = (size_t)vcnt * 2u;
                if(!need_bytes(p, need)) {
                    done = true;
                    break;
                }
                p += need;
            }
            if(done) {
                frame_count++;
                break;
            }
        }

        frame_count++;
        if(frame_count > 5000) break;
    }

    g_frame_count = frame_count;
    g_index_ready = g_frame_count > 0;
    g_last_rendered_frame = -1;
    fill_black();
    return g_index_ready;
}

static void render_one_frame(int frame_i)
{
    if(!g_index_ready || frame_i < 0 || frame_i >= g_frame_count) return;

    const niccc_frame_meta_t *meta = &g_frames[frame_i];
    size_t p = meta->offset;
    if(!need_bytes(p, 1)) return;
    const uint8_t flags = g_stream[p++];

    if(flags & 0x01) fill_black();

    if(flags & 0x02) {
        if(!need_bytes(p, 2)) return;
        const uint16_t mask = read_be16(g_stream + p);
        p += 2;
        for(int b = 0; b < 16; b++) {
            if((mask >> b) & 1u) {
                if(!need_bytes(p, 2)) return;
                p += 2;
            }
        }
    }

    const bool indexed = (flags & 0x04) != 0;
    if(indexed) {
        if(!need_bytes(p, 1)) return;
        const uint8_t nverts = g_stream[p++];
        if(!need_bytes(p, (size_t)nverts * 2u)) return;

        int vx[256], vy[256];
        for(int i = 0; i < (int)nverts; i++) {
            vx[i] = g_stream[p++];
            vy[i] = g_stream[p++];
        }

        int px[15], py[15];
        while(1) {
            if(!need_bytes(p, 1)) return;
            const uint8_t desc = g_stream[p++];
            if(desc == 0xff || desc == 0xfe || desc == 0xfd) return;
            const int color_idx = (desc >> 4) & 0x0f;
            const int vcnt = (int)(desc & 0x0f);
            if(vcnt < 3 || vcnt > 15) return;
            if(!need_bytes(p, (size_t)vcnt)) return;
            for(int i = 0; i < vcnt; i++) {
                const uint8_t id = g_stream[p++];
                const int vid = id < nverts ? (int)id : 0;
                px[i] = vx[vid];
                py[i] = vy[vid];
            }
            fill_polygon_even_odd(px, py, vcnt, meta->palette_argb[color_idx]);
        }
    }

    int px[15], py[15];
    while(1) {
        if(!need_bytes(p, 1)) return;
        const uint8_t desc = g_stream[p++];
        if(desc == 0xff || desc == 0xfe || desc == 0xfd) return;
        const int color_idx = (desc >> 4) & 0x0f;
        const int vcnt = (int)(desc & 0x0f);
        if(vcnt < 3 || vcnt > 15) return;
        if(!need_bytes(p, (size_t)vcnt * 2u)) return;
        for(int i = 0; i < vcnt; i++) {
            px[i] = g_stream[p++];
            py[i] = g_stream[p++];
        }
        fill_polygon_even_odd(px, py, vcnt, meta->palette_argb[color_idx]);
    }
}

static void publish(uint32_t *pixels, int pitch)
{
    if(!pixels || pitch < NICCC_WIDTH * (int)sizeof(uint32_t)) return;
    for(int y = 0; y < NICCC_HEIGHT; y++) {
        memcpy((uint8_t *)pixels + (size_t)y * (size_t)pitch,
               g_fb + y * NICCC_WIDTH, NICCC_WIDTH * sizeof(uint32_t));
    }
}

bool niccc_init(const char *scene_path)
{
    if(!scene_path || g_stream) return false;
    FILE *file = fopen(scene_path, "rb");
    if(!file) return false;
    if(fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    long length = ftell(file);
    if(length <= 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }
    g_stream = malloc((size_t)length);
    if(!g_stream) {
        fclose(file);
        return false;
    }
    g_stream_size = fread(g_stream, 1, (size_t)length, file);
    fclose(file);
    if(g_stream_size != (size_t)length || !build_frame_index_once()) {
        niccc_destroy();
        return false;
    }
    return true;
}

int niccc_frame_count(void)
{
    return g_frame_count;
}

/* 主机打包时沿原始面的边做子像素扫描，保留遮挡顺序和每帧的调色板。 */
void niccc_tween_layer(uint32_t *dst, int frame, int faces, const uint8_t *desc,
                       const float *xy)
{
    for(int f = 0; f < faces; f++) {
        int n = desc[f] & 15;
        uint32_t color = g_frames[frame].palette_argb[desc[f] >> 4];
        float lo = NICCC_HEIGHT, hi = 0;
        for(int i = 0; i < n; i++) {
            float y = xy[2*i+1];
            if(y < lo) lo = y;
            if(y > hi) hi = y;
        }
        for(int y = clamp_int((int)ceilf(lo-.5f),0,NICCC_HEIGHT); y+.5f < hi && y < NICCC_HEIGHT; y++) {
            int hits[15], count = 0;
            for(int i = 0, j = n-1; i < n; j = i++) {
                float a = xy[2*j+1], b = xy[2*i+1];
                if((a > y+.5f) == (b > y+.5f)) continue;
                float x = xy[2*j] + (y+.5f-a)*(xy[2*i]-xy[2*j])/(b-a);
                int edge = clamp_int((int)floorf(x),0,NICCC_WIDTH), k = count++;
                while(k && hits[k-1] > edge) { hits[k] = hits[k-1]; k--; }
                hits[k] = edge;
            }
            for(int k = 1; k < count; k += 2)
                for(int x = hits[k-1]; x < hits[k]; x++) dst[y*NICCC_WIDTH+x] = color;
        }
        xy += 2*n;
    }
}

void niccc_draw_frame(uint32_t *pixels, int pitch, int frame_idx)
{
    if(!build_frame_index_once() || g_frame_count <= 0) return;
    if(frame_idx < 0) frame_idx = 0;
    if(frame_idx >= g_frame_count) frame_idx = g_frame_count - 1;

    if(frame_idx < g_last_rendered_frame) {
        g_last_rendered_frame = -1;
        fill_black();
    }
    for(int i = g_last_rendered_frame + 1; i <= frame_idx; i++) {
        render_one_frame(i);
        g_last_rendered_frame = i;
    }
    publish(pixels, pitch);
}

void niccc_destroy(void)
{
    free(g_frames);
    free(g_stream);
    g_frames = NULL;
    g_stream = NULL;
    g_stream_size = 0;
    g_frame_count = 0;
    g_index_ready = false;
    g_last_rendered_frame = -1;
}
