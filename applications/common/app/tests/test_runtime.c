#include "epass/app.h"
#include <assert.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static bool tick(void *context)
{
    ++*(int *)context;
    epass_exit();
    return true;
}

int main(void)
{
    char *argv[] = { "demo", "/sd/book.txt", NULL };
    int count = 0;
    assert(epass_init(2, argv));
    assert(!strcmp(epass_open_file(), argv[1]));
    epass_loop(tick, &count);
    assert(count == 1 && !epass_running());
    assert(epass_init(1, argv) && !epass_open_file());
    raise(SIGTERM);
    assert(!epass_running());

    char path[PATH_MAX], buf[64];
    assert(epass_resource(path, sizeof(path), "appconfig.json"));
    assert(!access(path, R_OK));
    assert(!epass_resource(path, sizeof(path), "../escape"));
    assert(!epass_resource(path, sizeof(path), "a/../escape"));
    assert(!epass_resource(path, sizeof(path), "/absolute"));
    assert(!epass_resource(path, 2, "icon.png"));
    assert(epass_data_dir() && epass_cache_dir());
    assert(strstr(epass_data_dir(), "/apps/3dc02468-4617-49b2-b599-b92c38ca168b"));
    assert(strcmp(epass_data_dir(), epass_cache_dir()));
    assert(!epass_set_string("../bad", "x"));
    assert(!epass_set_int("..", 2));
    assert(epass_get_int("missing", 12) == 12);
    assert(epass_set_int("number", INT_MIN));
    assert(epass_get_int("number", 0) == INT_MIN);
    assert(epass_set_string("number", "42bad"));
    assert(epass_get_int("number", 5) == 5);
    assert(epass_set_string("name", "通行证"));
    assert(!epass_get_string("name", buf, 3));
    assert(epass_get_string("name", buf, sizeof(buf)));
    assert(!strcmp(buf, "通行证"));
    return 0;
}
