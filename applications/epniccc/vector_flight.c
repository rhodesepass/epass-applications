#include "vector_flight.h"
#include "intro.h"
#include "niccc.h"

#include <stdlib.h>
#include <string.h>

enum { W = NICCC_WIDTH, H = NICCC_HEIGHT, Q = 64, COLORS = 80 };
typedef struct {
    uint8_t ticks, hold, vertices, faces, colors, inherited;
    uint8_t rgb[COLORS][3], xy[256][2], desc[256], ids[256*15], squares[256][3];
    int16_t previous[256][2], following[256][2];
} key_tween;

struct vector_flight {
    key_tween keys[2];
    unsigned current, remaining, begin, intro, duration;
    uint8_t a[W*H], b[W*H];
    uint32_t tunnel[W*H], table[COLORS][COLORS];
};

static int read_bytes(gzFile file, void *dst, unsigned size)
{
    return gzread(file,dst,size) == (int)size;
}

static int read_key(gzFile file, key_tween *k)
{
    uint8_t header[6];
    if(!read_bytes(file,header,6)) return 0;
    k->ticks=header[0]; k->hold=header[1]; k->vertices=header[2];
    k->faces=header[3]; k->colors=header[4]; k->inherited=header[5];
    if(!k->ticks || k->hold>1 || k->colors<17 || k->colors>COLORS) return 0;
    if(!read_bytes(file,k->rgb,3*k->colors) || !read_bytes(file,k->xy,2*k->vertices) ||
       !read_bytes(file,k->previous,4*k->vertices) || !read_bytes(file,k->following,4*k->vertices) ||
       !read_bytes(file,k->desc,k->faces)) return 0;
    unsigned refs=0;
    for(int f=0; f<k->faces; f++) {
        int n=k->desc[f]&15;
        if(n<3) return 0;
        refs+=n;
    }
    if(!read_bytes(file,k->ids,refs) || !read_bytes(file,k->squares,3*k->inherited)) return 0;
    for(unsigned i=0;i<refs;i++) if(k->ids[i]>=k->vertices) return 0;
    for(int i=0;i<k->inherited;i++)
        if(k->squares[i][1]>=H || k->squares[i][2]>=k->colors) return 0;
    return 1;
}

typedef struct { int x,y; } vertex;

/* 对每条非水平边只做一次斜率除法，余数随扫描线累加，整点关键帧不会漂移。 */
static void polygon(uint8_t *dst, const vertex *points, const uint8_t *ids, int n, uint8_t color)
{
    uint8_t counts[H]={0};
    int16_t hits[H][15];
    int lo=H, hi=0;
    for(int i=0,j=n-1;i<n;j=i++) {
        vertex a=points[ids[j]], b=points[ids[i]];
        if(a.y>b.y) { vertex tmp=a; a=b; b=tmp; }
        if(a.y==b.y) continue;
        int start=(a.y+Q/2-1)/Q, end=(b.y+Q/2-1)/Q;
        if(start<0) start=0;
        if(end>H) end=H;
        if(start>=end) continue;
        int dy=b.y-a.y, dx=b.x-a.x, denom=dy*Q;
        int64_t numerator=(int64_t)a.x*dy+(int64_t)(start*Q+Q/2-a.y)*dx;
        int x=numerator/denom, error=numerator-(int64_t)x*denom;
        if(error<0) { x--; error+=denom; }
        int step=(dx*Q)/denom, rem=dx*Q-step*denom;
        if(rem<0) { step--; rem+=denom; }
        if(start<lo) lo=start;
        if(end>hi) hi=end;
        for(int y=start;y<end;y++) {
            hits[y][counts[y]++]=x<0?0:(x>W?W:x);
            x+=step; error+=rem;
            if(error>=denom) { x++; error-=denom; }
        }
    }
    for(int y=lo;y<hi;y++) {
        int count=counts[y];
        for(int i=1;i<count;i++) {
            int x=hits[y][i],j=i;
            while(j && hits[y][j-1]>x) { hits[y][j]=hits[y][j-1]; j--; }
            hits[y][j]=x;
        }
        for(int i=1;i<count;i+=2)
            memset(dst+y*W+hits[y][i-1],color,hits[y][i]-hits[y][i-1]);
    }
}

static void layer(const key_tween *k, int backward, unsigned part, unsigned ticks, uint8_t *dst)
{
    vertex points[256];
    const int16_t (*motion)[2]=backward?k->previous:k->following;
    for(int i=0;i<k->vertices;i++) {
        points[i].x=k->xy[i][0]*Q+motion[i][0]*(int)part/(int)ticks;
        points[i].y=k->xy[i][1]*Q+motion[i][1]*(int)part/(int)ticks;
    }
    memset(dst,16,W*H);
    for(int i=0;i<k->inherited;i++) {
        const uint8_t *p=k->squares[i];
        dst[p[1]*W+p[0]]=p[2];
    }
    const uint8_t *ids=k->ids;
    for(int i=0;i<k->faces;i++) {
        int n=k->desc[i]&15;
        polygon(dst,points,ids,n,k->desc[i]>>4);
        ids+=n;
    }
}

static uint32_t rgb(const uint8_t *p)
{
    return 0xff000000u | ((uint32_t)p[0]<<16) | ((uint32_t)p[1]<<8) | p[2];
}

vector_flight_t *vector_flight_open(gzFile file, unsigned duration)
{
    uint8_t h[4];
    if(!read_bytes(file,h,4) || !intro_read_model(file)) return NULL;
    unsigned intro=h[0]+(h[1]<<8), count=h[2]+(h[3]<<8);
    if(!count || !intro || intro>=duration) return NULL;
    vector_flight_t *v=calloc(1,sizeof(*v));
    if(!v) return NULL;
    v->intro=v->begin=intro;
    v->duration=duration;
    v->remaining=count-1;
    if(!read_key(file,&v->keys[0]) || (v->remaining && !read_key(file,&v->keys[1]))) {
        free(v);
        return NULL;
    }
    layer(&v->keys[0],0,0,1,v->a);
    for(int i=0;i<W*H;i++) v->tunnel[i]=rgb(v->keys[0].rgb[v->a[i]]);
    return v;
}

int vector_flight_draw(vector_flight_t *v, gzFile file, unsigned tick, uint32_t *dst, int pitch)
{
    if(!v || tick>=v->duration || pitch<4*W) return 0;
    if(tick<v->intro) {
        unsigned pal = tick*40/47;
        intro_flight(dst,pitch,(float)tick/v->intro,v->tunnel,pal<15?(15-pal)*16:0);
        return 1;
    }
    key_tween *a=&v->keys[v->current];
    while(tick>=v->begin+a->ticks) {
        if(!v->remaining) return 0;
        v->begin+=a->ticks;
        v->current^=1;
        a=&v->keys[v->current];
        if(--v->remaining && !read_key(file,&v->keys[v->current^1])) return 0;
    }
    if(tick<v->begin) return 0;
    unsigned step=tick-v->begin;
    if(a->hold || !v->remaining) step=0;
    layer(a,0,step,a->ticks,v->a);
    if(!step) {
        for(unsigned c=0;c<a->colors;c++) v->table[0][c]=rgb(a->rgb[c]) & 0xfff8fcf8u;
        for(int y=0;y<H;y++,dst+=pitch/4)
            for(int x=0;x<W;x++) dst[x]=v->table[0][v->a[y*W+x]];
        return 1;
    }
    const key_tween *b=&v->keys[v->current^1];
    layer(b,1,a->ticks-step,a->ticks,v->b);
    for(unsigned i=0;i<a->colors;i++) for(unsigned j=0;j<b->colors;j++) {
        uint8_t p[3];
        for(int c=0;c<3;c++)
            p[c]=(a->rgb[i][c]*(a->ticks-step)+b->rgb[j][c]*step+a->ticks/2)/a->ticks;
        v->table[i][j]=rgb(p)&0xfff8fcf8u;
    }
    for(int y=0;y<H;y++,dst+=pitch/4)
        for(int x=0;x<W;x++) dst[x]=v->table[v->a[y*W+x]][v->b[y*W+x]];
    return 1;
}
