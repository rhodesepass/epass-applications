#define _POSIX_C_SOURCE 200809L
#include "epass/app.h"
#include <signal.h>

static volatile sig_atomic_t stopping;
static const char *file;

static void stop(int signo)
{
    (void)signo;
    stopping = 1;
}

bool epass_init(int argc, char **argv)
{
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    stopping = 0;
    file = argc == 2 ? argv[1] : NULL;
    return sigaction(SIGINT, &action, NULL) == 0 && sigaction(SIGTERM, &action, NULL) == 0;
}

bool epass_running(void) { return !stopping; }
void epass_exit(void) { stopping = 1; }
const char *epass_open_file(void) { return file; }

void epass_loop(bool (*tick)(void *), void *context)
{
    while(epass_running() && tick(context)) {}
}
