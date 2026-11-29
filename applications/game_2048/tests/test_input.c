#define main game_2048_application_main
#include "../src/main.c"
#undef main

#include <stdlib.h>

#define CHECK(condition) do { \
    if(!(condition)) { \
        fprintf(stderr, "check failed at %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while(0)

static bool mock_pressed;
static bool mock_down;
static uint64_t mock_time;

bool game_platform_init(game_platform_t *platform)
{
    (void)platform;
    return true;
}

void game_platform_destroy(game_platform_t *platform) { (void)platform; }
void game_input_update(game_platform_t *platform) { (void)platform; }
bool game_input_has_slider(const game_platform_t *platform)
{
    (void)platform;
    return true;
}

bool game_key_pressed(const game_platform_t *platform, game_key_t key)
{
    (void)platform;
    return key == GAME_KEY_OK && mock_pressed;
}

bool game_key_down(const game_platform_t *platform, game_key_t key)
{
    (void)platform;
    return key == GAME_KEY_OK && mock_down;
}

uint64_t game_monotonic_ms(void) { return mock_time; }

void game_platform_idle(game_platform_t *platform, uint32_t ms)
{
    (void)platform;
    (void)ms;
}

void game_run(game_platform_t *platform, game_tick_fn callback, void *userdata)
{
    (void)platform;
    (void)callback;
    (void)userdata;
}

bool game_platform_acquire_frame(game_platform_t *platform,
                                 game_framebuffer_t *framebuffer)
{
    (void)platform;
    *framebuffer = (game_framebuffer_t){0};
    return true;
}

bool game_platform_present(game_platform_t *platform)
{
    (void)platform;
    return true;
}

void game_draw_fill(game_framebuffer_t *fb, uint32_t argb)
{
    (void)fb;
    (void)argb;
}

void game_draw_rect(game_framebuffer_t *fb, int x, int y, int width,
                    int height, uint32_t argb)
{
    (void)fb;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    (void)argb;
}

void game_draw_text(game_framebuffer_t *fb, int x, int y, const char *text,
                    int scale, uint32_t argb)
{
    (void)fb;
    (void)x;
    (void)y;
    (void)text;
    (void)scale;
    (void)argb;
}

static game_2048_app_t make_app(void)
{
    return (game_2048_app_t){
        .game = {.cells = {{2, 2, 0, 0}}, .random_state = 1},
        .direction = GAME_2048_LEFT,
        .dirty = true
    };
}

static void input_tick(game_2048_app_t *app, bool pressed, bool down,
                        uint64_t time_ms)
{
    mock_pressed = pressed;
    mock_down = down;
    mock_time = time_ms;
    CHECK(tick(app));
}

static void expect_board(const game_2048_t *actual, const game_2048_t *expected)
{
    CHECK(memcmp(actual->cells, expected->cells, sizeof(actual->cells)) == 0);
    CHECK(actual->score == expected->score);
    CHECK(actual->random_state == expected->random_state);
}

int main(void)
{
    game_2048_app_t app = make_app();
    game_2048_t expected = app.game;
    CHECK(game_2048_move(&expected, GAME_2048_LEFT));
    input_tick(&app, true, false, 100);
    expect_board(&app.game, &expected);
    input_tick(&app, false, false, 110);
    expect_board(&app.game, &expected);

    app = make_app();
    game_2048_t initial = app.game;
    input_tick(&app, true, true, 200);
    expect_board(&app.game, &initial);
    input_tick(&app, false, false, 210);
    expect_board(&app.game, &expected);

    app = make_app();
    input_tick(&app, true, true, 300);
    input_tick(&app, false, true, 1300);
    game_2048_reset(&expected, 1300);
    expect_board(&app.game, &expected);
    input_tick(&app, false, false, 1310);
    expect_board(&app.game, &expected);

    app = make_app();
    app.game.won = true;
    input_tick(&app, true, false, 2000);
    game_2048_reset(&expected, 2000);
    expect_board(&app.game, &expected);
    input_tick(&app, false, false, 2010);
    expect_board(&app.game, &expected);

    puts("game_2048 input tests passed");
    return 0;
}
