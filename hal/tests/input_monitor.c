#define _POSIX_C_SOURCE 200809L
#include "hal_input.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static volatile sig_atomic_t stopped;

static void stop(int signal_number)
{
    (void)signal_number;
    stopped = 1;
}

int main(int argc, char **argv)
{
    hal_input_t input = {0};
    const char *names[] = {"UP", "DOWN", "CONFIRM", "CANCEL"};
    unsigned seconds = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 10) : 30;
    struct timespec start, now, pause = {.tv_nsec = 5000000};
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    setvbuf(stdout, NULL, _IOLBF, 0);
    int count = hal_input_init(&input);
    printf("input devices: %d\n", count);
    printf("navigation hints: %s\n", hal_input_has_slider(&input) ? "slider" : "keys");
    if (count <= 0) {
        hal_input_destroy(&input);
        return 1;
    }
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (!stopped) {
        hal_input_event_t event;
        while (hal_input_next_event(&input, &event))
            printf("%s %s repeat=%d\n", names[event.key],
                   event.pressed ? "press" : "release", event.repeat);
        hal_input_touch_event_t touch;
        while (hal_input_next_touch(&input, &touch))
            printf("TOUCH %s x=%d\n", touch.down ? "down" : "up", touch.x);
        clock_gettime(CLOCK_MONOTONIC, &now);
        if ((unsigned)(now.tv_sec - start.tv_sec) >= seconds) break;
        nanosleep(&pause, NULL);
    }
    hal_input_destroy(&input);
    return 0;
}
