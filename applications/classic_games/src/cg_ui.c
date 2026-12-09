#include "cg_ui.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FONT_REGISTRY_DIR
#define FONT_REGISTRY_DIR "/usr/share/fonts/epass"
#endif
#ifndef FONT_BODY_PATH
#define FONT_BODY_PATH FONT_REGISTRY_DIR "/SourceHanSansSC-Regular.otf"
#endif
#ifndef FONT_DISPLAY_PATH
#define FONT_DISPLAY_PATH FONT_REGISTRY_DIR "/BebasNeue.otf"
#endif

#define GLYPH_CACHE_CAP 512

typedef struct {
    bool used;
    uint32_t codepoint;
    uint16_t px_size;
    uint8_t role;
    int16_t left;
    int16_t top;
    int16_t advance;
    uint16_t width;
    uint16_t height;
    uint8_t *alpha;
} glyph_entry_t;

struct cg_ui {
    cg_theme_t theme;
    FT_Library ft;
    FT_Face faces[2];
    bool ft_ready;
    glyph_entry_t cache[GLYPH_CACHE_CAP];
    int cache_count;
};

static bool detect_light_theme(void)
{
    /* 与 media_ui.c 保持一致：读取 epass_cfg.bin v4 的 theme_id 字段。 */
    uint64_t magic;
    uint32_t version;
    uint8_t theme;
    FILE *file = fopen("/root/.epass/epass_cfg.bin", "rb");
    if(!file) return false;
    bool light = fread(&magic, sizeof(magic), 1, file) == 1 &&
                 magic == UINT64_C(0x45504153434f4e46) &&
                 fread(&version, sizeof(version), 1, file) == 1 &&
                 version == 4 &&
                 fseek(file, 32, SEEK_SET) == 0 &&
                 fread(&theme, 1, 1, file) == 1 && theme == 1;
    fclose(file);
    return light;
}

static void init_theme(cg_theme_t *t)
{
    t->light = detect_light_theme();
    if(t->light) {
        t->bg = 0xfff3ede2u;
        t->surface = 0xfffbf8f2u;
        t->surface_hi = 0xffefe8dau;
        t->board_bg = 0xffe6dfd1u;
        t->border = 0xffbdb6a6u;
        t->text = 0xff14130fu;
        t->muted = 0xff6b665au;
        t->accent = 0xffe8722au;
        t->on_accent = 0xfffbf8f2u;
        t->touch = 0xff2b7de9u;
        t->danger = 0xffd94343u;
        t->success = 0xff279b5cu;
    } else {
        t->bg = 0xff0a0d13u;
        t->surface = 0xff0f131bu;
        t->surface_hi = 0xff171e2bu;
        t->board_bg = 0xff0c111au;
        t->border = 0xff2f3a4eu;
        t->text = 0xffeef1f5u;
        t->muted = 0xff68768au;
        t->accent = 0xffffa11fu;
        t->on_accent = 0xff14130fu;
        t->touch = 0xff3f9dffu;
        t->danger = 0xfff05454u;
        t->success = 0xff38c97au;
    }
}

cg_ui_t *cg_ui_create(void)
{
    cg_ui_t *ui = calloc(1, sizeof(*ui));
    if(!ui) return NULL;
    init_theme(&ui->theme);
    if(FT_Init_FreeType(&ui->ft) == 0) {
        ui->ft_ready = true;
        if(FT_New_Face(ui->ft, FONT_BODY_PATH, 0, &ui->faces[CG_FONT_BODY]) != 0)
            ui->faces[CG_FONT_BODY] = NULL;
        if(FT_New_Face(ui->ft, FONT_DISPLAY_PATH, 0,
                       &ui->faces[CG_FONT_DISPLAY]) != 0)
            ui->faces[CG_FONT_DISPLAY] = NULL;
    }
    return ui;
}

static void clear_cache(cg_ui_t *ui)
{
    for(int i = 0; i < GLYPH_CACHE_CAP; i++) {
        free(ui->cache[i].alpha);
        ui->cache[i].alpha = NULL;
        ui->cache[i].used = false;
    }
    ui->cache_count = 0;
}

void cg_ui_destroy(cg_ui_t *ui)
{
    if(!ui) return;
    clear_cache(ui);
    if(ui->faces[CG_FONT_BODY]) FT_Done_Face(ui->faces[CG_FONT_BODY]);
    if(ui->faces[CG_FONT_DISPLAY]) FT_Done_Face(ui->faces[CG_FONT_DISPLAY]);
    if(ui->ft_ready) FT_Done_FreeType(ui->ft);
    free(ui);
}

const cg_theme_t *cg_ui_theme(const cg_ui_t *ui)
{
    return ui ? &ui->theme : NULL;
}

static inline void blend_pixel(game_framebuffer_t *fb, int px, int py,
                               uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa)
{
    if(sa == 0 || px < 0 || py < 0 || px >= fb->width || py >= fb->height)
        return;
    uint8_t *row = (uint8_t *)fb->pixels + (size_t)py * (size_t)fb->pitch;
    if(fb->format == GAME_PIXEL_FORMAT_RGB565) {
        uint16_t *dst = &((uint16_t *)row)[px];
        if(sa == 255) {
            *dst = (uint16_t)(((sr & 0xf8u) << 8) | ((sg & 0xfcu) << 3) |
                              (sb >> 3));
            return;
        }
        uint16_t d = *dst;
        uint32_t dr = ((d >> 11) & 0x1fu) * 255u / 31u;
        uint32_t dg = ((d >> 5) & 0x3fu) * 255u / 63u;
        uint32_t db = (d & 0x1fu) * 255u / 31u;
        uint32_t inv = 255u - sa;
        uint32_t r = (sr * sa + dr * inv) / 255u;
        uint32_t g = (sg * sa + dg * inv) / 255u;
        uint32_t b = (sb * sa + db * inv) / 255u;
        *dst = (uint16_t)(((r & 0xf8u) << 8) | ((g & 0xfcu) << 3) | (b >> 3));
    } else {
        uint32_t *dst = &((uint32_t *)row)[px];
        if(sa == 255) {
            *dst = 0xff000000u | ((uint32_t)sr << 16) | ((uint32_t)sg << 8) | sb;
            return;
        }
        uint32_t d = *dst;
        uint32_t dr = (d >> 16) & 0xffu;
        uint32_t dg = (d >> 8) & 0xffu;
        uint32_t db = d & 0xffu;
        uint32_t inv = 255u - sa;
        uint32_t r = (sr * sa + dr * inv) / 255u;
        uint32_t g = (sg * sa + dg * inv) / 255u;
        uint32_t b = (sb * sa + db * inv) / 255u;
        *dst = 0xff000000u | (r << 16) | (g << 8) | b;
    }
}

void cg_draw_rect_alpha(game_framebuffer_t *fb, int x, int y, int w, int h,
                        uint32_t argb)
{
    if(!fb || !fb->pixels || w <= 0 || h <= 0) return;
    uint8_t a = (uint8_t)((argb >> 24) & 0xffu);
    if(a == 0) return;
    if(a == 255) {
        game_draw_rect(fb, x, y, w, h, argb);
        return;
    }
    int x0 = game_logical_x(fb, x);
    int y0 = game_logical_y(fb, y);
    int x1 = game_logical_x(fb, x + w);
    int y1 = game_logical_y(fb, y + h);
    if(x0 < 0) x0 = 0;
    if(y0 < 0) y0 = 0;
    if(x1 > fb->width) x1 = fb->width;
    if(y1 > fb->height) y1 = fb->height;
    uint8_t r = (uint8_t)((argb >> 16) & 0xffu);
    uint8_t g = (uint8_t)((argb >> 8) & 0xffu);
    uint8_t b = (uint8_t)(argb & 0xffu);
    for(int py = y0; py < y1; py++)
        for(int px = x0; px < x1; px++)
            blend_pixel(fb, px, py, r, g, b, a);
}

void cg_draw_frame(game_framebuffer_t *fb, int x, int y, int w, int h,
                   int border, uint32_t fill_argb, uint32_t border_argb)
{
    if(border > 0) {
        cg_draw_rect_alpha(fb, x, y, w, h, border_argb);
        if(w > border * 2 && h > border * 2)
            cg_draw_rect_alpha(fb, x + border, y + border,
                               w - border * 2, h - border * 2, fill_argb);
    } else {
        cg_draw_rect_alpha(fb, x, y, w, h, fill_argb);
    }
}

static uint32_t next_utf8(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    if(!*s) return 0;
    uint32_t cp;
    if(s[0] < 0x80) {
        cp = s[0];
        *p += 1;
    } else if((s[0] & 0xe0) == 0xc0 && s[1]) {
        cp = ((uint32_t)(s[0] & 0x1f) << 6) | (uint32_t)(s[1] & 0x3f);
        *p += 2;
    } else if((s[0] & 0xf0) == 0xe0 && s[1] && s[2]) {
        cp = ((uint32_t)(s[0] & 0x0f) << 12) |
             ((uint32_t)(s[1] & 0x3f) << 6) | (uint32_t)(s[2] & 0x3f);
        *p += 3;
    } else if((s[0] & 0xf8) == 0xf0 && s[1] && s[2] && s[3]) {
        cp = ((uint32_t)(s[0] & 0x07) << 18) |
             ((uint32_t)(s[1] & 0x3f) << 12) |
             ((uint32_t)(s[2] & 0x3f) << 6) | (uint32_t)(s[3] & 0x3f);
        *p += 4;
    } else {
        cp = '?';
        *p += 1;
    }
    return cp;
}

static FT_Face resolve_face(cg_ui_t *ui, cg_font_role_t role, uint32_t cp)
{
    if(role == CG_FONT_DISPLAY && ui->faces[CG_FONT_DISPLAY] &&
       FT_Get_Char_Index(ui->faces[CG_FONT_DISPLAY], cp) != 0)
        return ui->faces[CG_FONT_DISPLAY];
    return ui->faces[CG_FONT_BODY];
}

static const glyph_entry_t *get_glyph(cg_ui_t *ui, cg_font_role_t role,
                                      uint16_t px_size, uint32_t cp)
{
    uint32_t hash = (cp * 2654435761u) ^ ((uint32_t)px_size << 8) ^ (uint32_t)role;
    uint32_t idx = hash % GLYPH_CACHE_CAP;
    for(int probe = 0; probe < GLYPH_CACHE_CAP; probe++) {
        glyph_entry_t *e = &ui->cache[(idx + (uint32_t)probe) % GLYPH_CACHE_CAP];
        if(!e->used) {
            if(ui->cache_count > GLYPH_CACHE_CAP * 3 / 4) {
                clear_cache(ui);
                e = &ui->cache[idx];
            }
            FT_Face face = resolve_face(ui, role, cp);
            if(!face) return NULL;
            FT_Set_Pixel_Sizes(face, 0, px_size);
            if(FT_Load_Char(face, cp, FT_LOAD_RENDER) != 0) return NULL;
            FT_GlyphSlot slot = face->glyph;
            e->used = true;
            e->codepoint = cp;
            e->px_size = px_size;
            e->role = (uint8_t)role;
            e->left = (int16_t)slot->bitmap_left;
            e->top = (int16_t)slot->bitmap_top;
            e->advance = (int16_t)(slot->advance.x >> 6);
            e->width = (uint16_t)slot->bitmap.width;
            e->height = (uint16_t)slot->bitmap.rows;
            size_t bytes = (size_t)e->width * (size_t)e->height;
            if(bytes > 0) {
                e->alpha = malloc(bytes);
                if(e->alpha) {
                    for(unsigned row = 0; row < e->height; row++) {
                        memcpy(e->alpha + row * e->width,
                               slot->bitmap.buffer + row * (unsigned)slot->bitmap.pitch,
                               e->width);
                    }
                } else {
                    e->width = e->height = 0;
                }
            }
            ui->cache_count++;
            return e;
        }
        if(e->codepoint == cp && e->px_size == px_size && e->role == (uint8_t)role)
            return e;
    }
    return NULL;
}

static uint16_t scaled_px(const game_framebuffer_t *fb, int size_logical)
{
    int px = fb && fb->width > 0
                 ? (size_logical * fb->width + GAME_LOGICAL_WIDTH / 2) /
                       GAME_LOGICAL_WIDTH
                 : size_logical;
    if(px < 8) px = 8;
    if(px > 200) px = 200;
    return (uint16_t)px;
}

int cg_measure_text(cg_ui_t *ui, const game_framebuffer_t *fb,
                    cg_font_role_t role, int size_logical, const char *utf8)
{
    if(!utf8 || !*utf8) return 0;
    if(!ui || !ui->faces[CG_FONT_BODY]) {
        int scale = size_logical >= 20 ? 3 : size_logical >= 13 ? 2 : 1;
        return (int)strlen(utf8) * 6 * scale;
    }
    uint16_t px = scaled_px(fb, size_logical);
    int total_px = 0;
    const char *p = utf8;
    uint32_t cp;
    while((cp = next_utf8(&p)) != 0) {
        const glyph_entry_t *g = get_glyph(ui, role, px, cp);
        if(g) total_px += g->advance;
    }
    if(fb && fb->width > 0)
        return (total_px * GAME_LOGICAL_WIDTH + fb->width / 2) / fb->width;
    return total_px;
}

void cg_draw_text(cg_ui_t *ui, game_framebuffer_t *fb, cg_font_role_t role,
                  int x, int y, int size_logical, uint32_t rgb,
                  cg_align_t align, const char *utf8)
{
    if(!fb || !utf8 || !*utf8) return;
    if(!ui || !ui->faces[CG_FONT_BODY]) {
        int scale = size_logical >= 20 ? 3 : size_logical >= 13 ? 2 : 1;
        int w = (int)strlen(utf8) * 6 * scale;
        int dx = align == CG_ALIGN_CENTER ? x - w / 2
                 : align == CG_ALIGN_RIGHT ? x - w : x;
        game_draw_text(fb, dx, y, utf8, scale, 0xff000000u | (rgb & 0xffffffu));
        return;
    }

    uint16_t px = scaled_px(fb, size_logical);
    int total_px = 0;
    const char *p = utf8;
    uint32_t cp;
    if(align != CG_ALIGN_LEFT) {
        while((cp = next_utf8(&p)) != 0) {
            const glyph_entry_t *g = get_glyph(ui, role, px, cp);
            if(g) total_px += g->advance;
        }
    }

    int pen_x = game_logical_x(fb, x);
    if(align == CG_ALIGN_CENTER) pen_x -= total_px / 2;
    else if(align == CG_ALIGN_RIGHT) pen_x -= total_px;
    int baseline = game_logical_y(fb, y) + (int)(px * 82 / 100);

    uint8_t r = (uint8_t)((rgb >> 16) & 0xffu);
    uint8_t g = (uint8_t)((rgb >> 8) & 0xffu);
    uint8_t b = (uint8_t)(rgb & 0xffu);

    p = utf8;
    while((cp = next_utf8(&p)) != 0) {
        const glyph_entry_t *gl = get_glyph(ui, role, px, cp);
        if(!gl) continue;
        if(gl->alpha) {
            int gx0 = pen_x + gl->left;
            int gy0 = baseline - gl->top;
            for(unsigned row = 0; row < gl->height; row++) {
                int py = gy0 + (int)row;
                if(py < 0 || py >= fb->height) continue;
                const uint8_t *src = gl->alpha + row * gl->width;
                for(unsigned col = 0; col < gl->width; col++) {
                    uint8_t a = src[col];
                    if(a) blend_pixel(fb, gx0 + (int)col, py, r, g, b, a);
                }
            }
        }
        pen_x += gl->advance;
    }
}

void cg_draw_header(cg_ui_t *ui, game_framebuffer_t *fb,
                    const char *title, int score, int best)
{
    const cg_theme_t *t = &ui->theme;
    game_draw_rect(fb, 0, 0, GAME_LOGICAL_WIDTH, 56, t->surface);
    game_draw_rect(fb, 16, 15, 4, 24, t->accent);
    cg_draw_text(ui, fb, CG_FONT_BODY, 28, 15, 19, t->text, CG_ALIGN_LEFT,
                 title);

    char buf[32];
    snprintf(buf, sizeof(buf), "%d", score);
    cg_draw_text(ui, fb, CG_FONT_BODY, 250, 9, 10, t->muted, CG_ALIGN_RIGHT,
                 "分数");
    cg_draw_text(ui, fb, CG_FONT_DISPLAY, 250, 21, 22, t->text, CG_ALIGN_RIGHT,
                 buf);

    snprintf(buf, sizeof(buf), "%d", best);
    cg_draw_text(ui, fb, CG_FONT_BODY, 342, 9, 10, t->muted, CG_ALIGN_RIGHT,
                 "最高");
    cg_draw_text(ui, fb, CG_FONT_DISPLAY, 342, 21, 22, t->accent,
                 CG_ALIGN_RIGHT, buf);

    game_draw_rect(fb, 0, 56, GAME_LOGICAL_WIDTH, 1, t->border);
}

void cg_draw_modal(cg_ui_t *ui, game_framebuffer_t *fb, int y, int h,
                   const char *title, uint32_t title_color,
                   const char *line1, const char *line2)
{
    const cg_theme_t *t = &ui->theme;
    cg_draw_rect_alpha(fb, 0, 57, GAME_LOGICAL_WIDTH,
                       GAME_LOGICAL_HEIGHT - 57,
                       t->light ? 0xa8f3ede2u : 0xb805070bu);
    cg_draw_frame(fb, 34, y, 292, h, 1, t->surface, t->border);
    game_draw_rect(fb, 34, y, 292, 3, title_color);
    cg_draw_text(ui, fb, CG_FONT_BODY, 180, y + 18, 22, title_color,
                 CG_ALIGN_CENTER, title);
    if(line1 && *line1)
        cg_draw_text(ui, fb, CG_FONT_BODY, 180, y + 52, 14, t->text,
                     CG_ALIGN_CENTER, line1);
    if(line2 && *line2)
        cg_draw_text(ui, fb, CG_FONT_BODY, 180, y + 76, 12, t->muted,
                     CG_ALIGN_CENTER, line2);
}

void cg_draw_touch_rail(const cg_ui_t *ui, game_framebuffer_t *fb,
                        const game_slider_state_t *slider)
{
    if(!ui || !fb || !slider || !slider->down) return;
    /* 与 media_ui.c 的触摸轨位置与比例对齐：右侧 x=350, y=112..352。 */
    const uint32_t col = ui->theme.touch & 0xffffffu;
    const int track_x = 350;
    const int track_y = 112;
    const int track_h = 240;

    cg_draw_rect_alpha(fb, track_x + 2, track_y, 5, track_h,
                       0x48000000u | col);
    if(slider->hold_progress > 0) {
        unsigned prog = slider->hold_progress > 100 ? 100 : slider->hold_progress;
        int fill_h = (int)(track_h * prog / 100);
        uint32_t fcol = prog >= 75 ? (ui->theme.danger & 0xffffffu) : col;
        cg_draw_rect_alpha(fb, track_x + 2, track_y + track_h - fill_h,
                           5, fill_h, 0xeb000000u | fcol);
    }
    int pos = slider->position;
    if(pos < 0) pos = 0;
    if(pos > 1023) pos = 1023;
    int py = track_y + pos * (track_h - 16) / 1023;
    game_draw_rect(fb, track_x, py, 9, 16, 0xff000000u | col);
}
