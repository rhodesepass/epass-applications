#define _GNU_SOURCE

#include "audio_out.h"
#include "hal_display.h"
#include "hal_input.h"
#include "hud.h"
#include "niccc.h"
#include "scene.h"
#include "scanout.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static volatile sig_atomic_t g_running = 1;

enum { PAL_MS = 20, LOGO_FIELDS = 120, SIDE_W = 128, SIDE_H = 512 };

static void on_signal(int signo)
{
    (void)signo;
    g_running = 0;
}

static uint64_t monotonic_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static uint16_t *load_rgb565(const char *path, size_t n)
{
    FILE *fp = fopen(path, "rb");
    uint16_t *pixels;
    if(!fp) return NULL;
    pixels = malloc(n * sizeof(uint16_t));
    if(!pixels) {
        fclose(fp);
        return NULL;
    }
    if(fread(pixels, sizeof(uint16_t), n, fp) != n) {
        free(pixels);
        pixels = NULL;
    }
    fclose(fp);
    return pixels;
}

static void unpack_rgb565(uint32_t *dst, int pitch, const uint16_t *pixels, int w, int h)
{
    int column[CANVAS_WIDTH];
    for(int x = 0; x < CANVAS_WIDTH; x++) column[x] = x*w/CANVAS_WIDTH;
    for(int y = 0; y < SCANOUT_HEIGHT; y++, dst += pitch/4) {
        const uint16_t *row = pixels + (y*h/SCANOUT_HEIGHT)*w;
        for(int x = 0; x < CANVAS_WIDTH; x++) {
            unsigned c = row[column[x]];
            dst[x] = 0xff000000u | ((c & 0xf800) << 8) | ((c & 0x07e0) << 5) | ((c & 31) << 3);
        }
    }
}

static void audio_line(char *out, size_t n)
{
    audio_status_t status;
    audio_out_status(&status);
    if(status.song_length <= 0) {
        snprintf(out, n, "AUDIO --");
        return;
    }
    if(!status.playing) {
        snprintf(out, n, "AUDIO OFF");
        return;
    }
    snprintf(out, n, "A %02d/%02d:%02d", status.order + 1, status.song_length,
             status.row);
}

int main(void)
{
    hal_display_t display;
    hal_buffer_t ui[3];
    hal_input_t input;
    uint16_t *logo = NULL, *sides = NULL;
    struct sigaction action = {0};
    int screen_w = 0, screen_h = 0;
    int ui_i = 0;
    static scene_t scene;
    bool show_hud = getenv("EPNICCC_HUD") != NULL;
    bool input_ok = false;
    int result = 1;
    uint64_t wall0 = 0;
    FILE *profile = NULL;

    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);

    memset(&display, 0, sizeof(display));
    memset(ui, 0, sizeof(ui));
    memset(&input, 0, sizeof(input));

    if(!scene_open(&scene, "scene1.bin")) {
        fprintf(stderr, "epniccc: scene1.bin\n");
        return 1;
    }
    unsigned opening_start = scene_display_tick(TITLE_FIELDS);
    unsigned logo_start = opening_start + scene.duration[SCENE_OPENING];
    unsigned fly_start = logo_start + scene_display_tick(LOGO_FIELDS);
    unsigned finish = fly_start + scene.duration[SCENE_FLIGHT];
    if(hal_display_init(&display) < 0) goto cleanup_scene;
    if(hal_display_display_size(&display, &screen_w, &screen_h) < 0 ||
       screen_w <= 0 || screen_h <= 0)
        goto cleanup_display;
    if(hal_display_init_layer(&display, HAL_DISPLAY_LAYER_UI, screen_w, screen_h,
                              HAL_DISPLAY_LAYER_MODE_ARGB8888) < 0)
        goto cleanup_display;
    for(int i=0;i<(show_hud?3:2);i++)
        if(hal_display_allocate_buffer(&display, HAL_DISPLAY_LAYER_UI, &ui[i])<0)
            goto cleanup_display;
    if(!scanout_open(&display, screen_w, screen_h)) goto cleanup_display;

    logo = load_rgb565("logo.rgb565", LOGO_WIDTH * LOGO_HEIGHT);
    sides = load_rgb565("sides.rgb565", 2 * SIDE_W * SIDE_H);
    if(!logo || !sides) goto playback_error;
    int center = screen_h * NICCC_WIDTH / CANVAS_WIDTH;
    int margin = (screen_h-center)/2;
    for(int i=0;i<(show_hud?3:2);i++) {
        uint32_t *overlay = (uint32_t *)ui[i].vaddr;
        int pitch = ui[i].pitch;
        hud_clear(overlay,screen_w,screen_h,pitch,0);
        if(i) {
            int left = margin+center;
            hud_blit_logo(overlay,screen_w,margin,pitch,sides+SIDE_W*SIDE_H,SIDE_W,SIDE_H);
            hud_blit_logo(overlay+left*(pitch/4),screen_w,screen_h-left,pitch,sides,SIDE_W,SIDE_H);
        }
    }

    /* 模组自己循环。打不开声卡也继续放画面。 */
    audio_out_start("checknobankh.mod");
    input_ok = hal_input_init(&input) > 0;

    const char *profile_path = getenv("EPNICCC_PROFILE");
    if(profile_path) profile = fopen(profile_path, "wb");
    wall0 = monotonic_us();
    uint64_t first_vblank = 0, stamp = 0, loop_tick = 0;
    bool synced = drmCrtcGetSequence(display.fd, display.crtc_id, &first_vblank, &stamp) == 0;
    while(g_running) {
        hal_input_event_t ev;
        uint64_t vblank;
        uint64_t now = monotonic_us();
        uint64_t tick = (now-wall0)*47/(40000*PAL_MS);
        if(synced && !drmCrtcGetSequence(display.fd, display.crtc_id, &vblank, &stamp))
            tick = vblank-first_vblank;
        unsigned field = tick >= loop_tick ? (unsigned)(tick-loop_tick) : 0;
        if(field >= finish) {
            if(profile) {
                fclose(profile);
                profile = NULL;
            }
            loop_tick = tick;
            field = 0;
        }
        bool framed = field >= fly_start;
        hal_buffer_t *back = &ui[framed ? 1+(show_hud?ui_i:0) : 0];
        uint32_t *overlay = (uint32_t *)back->vaddr;
        char line[32];
        int pitch;
        uint32_t *src = scanout_source(&pitch);

        if(input_ok) {
            while(hal_input_next_event(&input, &ev)) {
                if(ev.key == HAL_KEY_CANCEL && ev.pressed && !ev.repeat) {
                    g_running = 0;
                    break;
                }
            }
        }
        if(!g_running) break;

        if(field < opening_start) {
            hud_particle_title(src, pitch, scene_pal_field(field));
        } else if(field < logo_start) {
            if(!scene_select(&scene, SCENE_OPENING) ||
               reel_advance(&scene.reel, field-opening_start) != 1)
                goto playback_error;
            unpack_rgb565(src, pitch, scene.reel.pixels, REEL_WIDTH, REEL_HEIGHT);
        } else if(field < fly_start) {
            if(!scene_select(&scene, SCENE_FLIGHT)) goto playback_error;
            unpack_rgb565(src, pitch, logo, LOGO_WIDTH, LOGO_HEIGHT);
        } else {
            src += (CANVAS_WIDTH-NICCC_WIDTH)/2;
            unsigned pos = field-fly_start;
            if(!scene_select(&scene, SCENE_FLIGHT) || !scene_flight(&scene, pos, src, pitch))
                goto playback_error;
        }
        if(show_hud && framed) {
            audio_line(line, sizeof(line));
            hud_draw(overlay, screen_w, screen_h, back->pitch, field-fly_start,
                     scene_pal_field(field-fly_start)*PAL_MS, true, line);
        }
        scanout_rect_t screen = {0, 0, screen_w, screen_h};
        uint32_t render_us = profile && framed ? (uint32_t)(monotonic_us()-now) : 0;
        if(!scanout_present(&screen, back->fb_id)) goto playback_error;
        if(profile && framed) {
            uint32_t record[] = {field-fly_start, render_us, (uint32_t)(monotonic_us()-wall0)};
            fwrite(record,sizeof(record),1,profile);
        }
        ui_i ^= 1;
    }

    result = 0;
    goto stop;
playback_error:
    fprintf(stderr, "epniccc: playback failed\n");
stop:
    if(profile) fclose(profile);
    audio_out_stop();
    if(input_ok) hal_input_destroy(&input);
    scanout_close();
cleanup_display:
    hal_display_disable_layer_sync(&display, HAL_DISPLAY_LAYER_UI);
    for(int i=0;i<3;i++)
        if(ui[i].vaddr) hal_display_free_buffer(&display, HAL_DISPLAY_LAYER_UI, &ui[i]);
    hal_display_destroy(&display);
cleanup_scene:
    free(logo);
    free(sides);
    scene_close(&scene);
    return result;
}
