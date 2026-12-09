#ifndef CLASSIC_GAMES_UI_H
#define CLASSIC_GAMES_UI_H

#include "epass_game.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    CG_FONT_BODY = 0,
    CG_FONT_DISPLAY = 1
} cg_font_role_t;

typedef enum {
    CG_ALIGN_LEFT = 0,
    CG_ALIGN_CENTER = 1,
    CG_ALIGN_RIGHT = 2
} cg_align_t;

typedef struct {
    bool light;
    uint32_t bg;
    uint32_t surface;
    uint32_t surface_hi;
    uint32_t board_bg;
    uint32_t border;
    uint32_t text;
    uint32_t muted;
    uint32_t accent;
    uint32_t on_accent;
    uint32_t touch;
    uint32_t danger;
    uint32_t success;
} cg_theme_t;

typedef struct cg_ui cg_ui_t;

cg_ui_t *cg_ui_create(void);
void cg_ui_destroy(cg_ui_t *ui);
const cg_theme_t *cg_ui_theme(const cg_ui_t *ui);

/* 基础逻辑坐标绘制（含 alpha 混合与 1px 描边）。 */
void cg_draw_rect_alpha(game_framebuffer_t *fb, int x, int y, int w, int h,
                        uint32_t argb);
void cg_draw_frame(game_framebuffer_t *fb, int x, int y, int w, int h,
                   int border, uint32_t fill_argb, uint32_t border_argb);

/* FreeType UTF-8 文本绘制（逻辑 360x640 坐标，按物理分辨率自动缩放并缓存字形）。 */
int cg_measure_text(cg_ui_t *ui, const game_framebuffer_t *fb,
                    cg_font_role_t role, int size_logical, const char *utf8);
void cg_draw_text(cg_ui_t *ui, game_framebuffer_t *fb, cg_font_role_t role,
                  int x, int y, int size_logical, uint32_t rgb,
                  cg_align_t align, const char *utf8);

/* 公共页面组件：统一顶栏、居中弹窗、右侧触摸条反馈。 */
void cg_draw_header(cg_ui_t *ui, game_framebuffer_t *fb,
                    const char *title, int score, int best);
void cg_draw_modal(cg_ui_t *ui, game_framebuffer_t *fb, int y, int h,
                   const char *title, uint32_t title_color,
                   const char *line1, const char *line2);
void cg_draw_touch_rail(const cg_ui_t *ui, game_framebuffer_t *fb,
                        const game_slider_state_t *slider);

#endif
