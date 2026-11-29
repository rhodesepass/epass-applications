#include "intro.h"
#include "niccc.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

typedef struct { float x, y, z; } point;
typedef struct { float x, y, iz; } projected;
typedef struct { float x, y; } corner;
typedef struct { int count; corner p[24]; } outline;

static outline glyph[4][5];
static uint8_t strokes[4];

int intro_read_model(gzFile stream)
{
    for(int g = 0; g < 4; g++) {
        if(gzread(stream, &strokes[g], 1) != 1 || !strokes[g] || strokes[g] > 5) return 0;
        for(int s = 0; s < strokes[g]; s++) {
            uint8_t count;
            if(gzread(stream, &count, 1) != 1 || count < 3 || count > 24) return 0;
            outline *o = &glyph[g][s];
            o->count = count;
            for(int i = 0; i < count; i++) {
                int8_t xy[2];
                if(gzread(stream, xy, 2) != 2) return 0;
                o->p[i] = (corner){xy[0]/10.f, xy[1]/10.f};
            }
        }
    }
    return 1;
}

static float depth[NICCC_HEIGHT][NICCC_WIDTH];
static point camera;
static float pitch_sin, pitch_cos;
static unsigned flash_alpha;
static const float focal = 150;

static uint32_t lit_color(uint32_t color)
{
    if(!flash_alpha) return color;
    unsigned keep = 255-flash_alpha;
    unsigned r = ((color>>16 & 255)*keep+127)/255+flash_alpha;
    unsigned g = ((color>>8 & 255)*keep+127)/255+flash_alpha;
    unsigned b = ((color & 255)*keep+127)/255+flash_alpha;
    return 0xff000000u | r<<16 | g<<8 | b;
}

static point view(point v)
{
    float y = v.y-camera.y, z = v.z-camera.z;
    return (point){v.x-camera.x, pitch_cos*y+pitch_sin*z, -pitch_sin*y+pitch_cos*z};
}

static projected project(point v)
{
    float iz = 1 / v.z;
    return (projected){128 + focal*v.x*iz, 100 + 200*v.y*iz, iz};
}

/* 近裁剪后，各面上的 1/z 在屏幕空间线性，可共用同一深度缓冲消隐。 */
static void face(uint32_t *dst, int stride, const point *v, int n, uint32_t color)
{
    projected q[26];
    color = lit_color(color);
    int k = 0;
    float near_z = 0.08f, ymin = NICCC_HEIGHT, ymax = 0;
    for(int i = 0, j = n-1; i < n; j = i++) {
        point b = view(v[i]), a0 = view(v[j]);
        if((b.z >= near_z) != (a0.z >= near_z)) {
            float u = (near_z-a0.z)/(b.z-a0.z);
            q[k++] = project((point){a0.x+u*(b.x-a0.x), a0.y+u*(b.y-a0.y), near_z});
        }
        if(b.z >= near_z) q[k++] = project(b);
    }
    for(int i = 0; i < k; i++) {
        ymin = fminf(ymin,q[i].y);
        ymax = fmaxf(ymax,q[i].y);
    }
    for(int y = (int)fmaxf(0,ceilf(ymin-.5f)); y < NICCC_HEIGHT && y+.5f < ymax; y++) {
        projected hits[26];
        int count = 0;
        for(int i = 0, j = k-1; i < k; j = i++) {
            projected l = q[j], r = q[i];
            if((l.y > y+.5f) == (r.y > y+.5f)) continue;
            float t = (y+.5f-l.y)/(r.y-l.y);
            projected hit = {l.x+t*(r.x-l.x),0,l.iz+t*(r.iz-l.iz)};
            int h = count++;
            while(h && hits[h-1].x > hit.x) { hits[h] = hits[h-1]; h--; }
            hits[h] = hit;
        }
        for(int i = 1; i < count; i += 2) {
            projected l = hits[i-1], r = hits[i];
            int start = (int)fmaxf(0, ceilf(l.x-.5f));
            int end = (int)fminf(NICCC_WIDTH, ceilf(r.x-.5f));
            if(start >= end) continue;
            float step = (r.iz-l.iz)/(r.x-l.x);
            float iz = l.iz+(start+.5f-l.x)*step;
            for(int x = start; x < end; x++, iz += step) {
                if(iz >= depth[y][x]) {
                    depth[y][x] = iz;
                    dst[y*stride+x] = color;
                }
            }
        }
    }
}

static void letter(uint32_t *dst, int stride, int id, float left)
{
    for(int g = 0; g < strokes[id]; g++) {
        point front[24];
        int n = glyph[id][g].count;
        for(int i = 0; i < n; i++)
            front[i] = (point){left+glyph[id][g].p[i].x,glyph[id][g].p[i].y,0};
        point rear[24];
        for(int i = 0; i < n; i++) {
            rear[i] = front[i];
            rear[i].z = 2.8f;
        }
        face(dst,stride,rear,n,0xff985000u);
        for(int i = 0, j = n-1; i < n; j = i++) {
            /* A 右脚的整个底面由四片隧道内壁接替。 */
            if(id == 2 && g == 1 && front[i].y == 12 && front[j].y == 12) continue;
            point wall[] = {front[i],front[j],front[j],front[i]};
            wall[2].z = wall[3].z = 2.8f;
            float dx = front[i].x-front[j].x, dy = front[i].y-front[j].y;
            float light = (dx - .5f*dy)/sqrtf(dx*dx+dy*dy);
            unsigned gold = (unsigned)(136+56*light);
            face(dst,stride,wall,4,0xff000000u | (gold<<16) | ((gold*5/9)<<8));
        }
        face(dst,stride,front,n,0xffffce20);
    }
}

void intro_flight(uint32_t *dst, int pitch, float t, const uint32_t *tunnel, unsigned flash)
{
    int stride = pitch / 4;
    flash_alpha = flash;
    for(int y = 0; y < NICCC_HEIGHT; y++)
        memset(dst + y*stride, (int)flash, NICCC_WIDTH * sizeof(*dst));
    const float foot_x = 4.5f, sole_y = 12, mid_z = 1.4f;
    const float end_y = 9.65f, end_x = 3.88f, end_dist = .90f;
    const float half_w = 128*end_dist/focal, half_h = .5f*end_dist;
    float rem = 1-t;
    float turn = fminf(t/.76f,1);
    float angle = 1.5707963268f*turn*turn*(3-2*turn);
    pitch_sin = turn == 1 ? 1 : sinf(angle);
    pitch_cos = turn == 1 ? 0 : cosf(angle);
    float distance = 36*rem*rem+2*rem - (sole_y-end_y-end_dist);
    float travel = fmaxf(0,-distance)/(sole_y-end_y-end_dist);
    float aim_x = foot_x-5*rem*rem + (end_x-foot_x)*travel;
    camera = (point){aim_x,sole_y-6*rem*rem+distance*pitch_sin,
                     mid_z-distance*pitch_cos};
    memset(depth,0,sizeof(depth));
    /* 截面平行于 XZ 平面，同一扫描线上的视线与它相交在同一深度。 */
    for(int y = 0; y < NICCC_HEIGHT; y++) {
        float slope = (y+.5f-100)/200;
        float up = pitch_sin-slope*pitch_cos;
        if(up <= 0) continue;
        float d = (camera.y-end_y)/up;
        if(d <= .08f) continue;
        float z = camera.z+d*(pitch_cos+slope*pitch_sin);
        int ty = (int)floorf((z-mid_z+half_h)*NICCC_HEIGHT/(2*half_h));
        if((unsigned)ty >= NICCC_HEIGHT) continue;
        float dx = d/focal*NICCC_WIDTH/(2*half_w);
        float origin = (camera.x-end_x+half_w)*NICCC_WIDTH/(2*half_w)-127.5f*dx;
        int first = (int)fmaxf(0,ceilf(-origin/dx));
        int stop = (int)fminf(NICCC_WIDTH,ceilf((NICCC_WIDTH-origin)/dx));
        if(first>=stop) continue;
        int64_t u = llrintf((origin+first*dx)*65536), step = llrintf(dx*65536);
        float iz = 1/d;
        for(int x=first;x<stop;x++,u+=step) {
            int tx = (int)(u>>16);
            if(tx<0) tx=0;
            if(tx>=NICCC_WIDTH) tx=NICCC_WIDTH-1;
            dst[y*stride+x] = lit_color(tunnel[ty*NICCC_WIDTH+tx]);
            depth[y][x] = iz;
        }
    }
    point mouth[] = {{3,sole_y,0},{6,sole_y,0},{6,sole_y,2.8f},{3,sole_y,2.8f}};
    point end[] = {{end_x-half_w,end_y,mid_z-half_h},{end_x+half_w,end_y,mid_z-half_h},
                   {end_x+half_w,end_y,mid_z+half_h},{end_x-half_w,end_y,mid_z+half_h}};
    const int edge[] = {2*NICCC_WIDTH+128,100*NICCC_WIDTH+253,
                        197*NICCC_WIDTH+128,100*NICCC_WIDTH+2};
    for(int i = 0; i < 4; i++) {
        int j = (i+1)%4;
        point wall[] = {mouth[i],mouth[j],end[j],end[i]};
        face(dst,stride,wall,4,tunnel[edge[i]]);
    }
    /* 整个视锥已穿过鞋底开口时，四片内壁和远截面盖住所有外侧字形。 */
    float gap = fmaxf(0,camera.y-sole_y);
    if(pitch_cos==0 && camera.x-gap*128/focal>=3 && camera.x+gap*128/focal<=6 &&
       camera.z-gap*.5f>=0 && camera.z+gap*.5f<=2.8f) return;
    letter(dst,stride,0,-27);
    letter(dst,stride,1,-16);
    letter(dst,stride,2,-5);
    letter(dst,stride,3,7);
    letter(dst,stride,3,18);
}
