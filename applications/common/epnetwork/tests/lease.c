#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define EPNETWORK_PROFILE "wifi.conf"
#define EPNETWORK_OWNER "owner"
#define KEY "0123456789abcdef0123456789abcdef"
static char reply[256], last_start[201];
static int active, flight, fail;

static int fake_open(const char *path, int flags, ...)
{
    if (!strcmp(path, "/run/epnetwork.lock")) path = "request.lock";
    if (strstr(path, "/network_request")) return 10000;
    return open(path, flags, 0600);
}

static int fake_close(int fd) { return fd == 10000 ? 0 : close(fd); }

static ssize_t fake_write(int fd, const void *buf, size_t size)
{
    if (fd != 10000) return write(fd, buf, size);
    const char *cmd = buf;
    assert(strlen(cmd) == size && size <= 200);
    strcpy(reply, "ok\n");
    if (!strcmp(cmd, "net-radio")) {
        snprintf(reply, sizeof(reply), "radio %d %s\n", flight ? 16 : active ? 4 : 1, active ? KEY : "-");
    } else if (!strncmp(cmd, "net-flight ", 11)) {
        flight = cmd[11] == '1';
        if (flight) active = 0;
    } else if (!strcmp(cmd, "net-drop " KEY)) {
        active = 0;
    } else if (!strcmp(cmd, "net-info")) {
        snprintf(reply, sizeof(reply), "wifi %d %d 0 6162 http://test " KEY " -\n", active, fail ? 3 : 2);
    } else {
        assert(!strcmp(cmd, "net-ap") || !strncmp(cmd, "net-sta ", 8));
        assert(!active);
        if (flight) strcpy(reply, "error 1\n");
        else {
            strcpy(last_start, cmd);
            active = !strcmp(cmd, "net-ap") ? 1 : 2;
            strcpy(reply, "lease " KEY "\n");
        }
    }
    return size;
}

static ssize_t fake_read(int fd, void *data, size_t count)
{
    if (fd != 10000) return read(fd, data, count);
    assert(strlen(reply) < count);
    memcpy(data, reply, strlen(reply));
    return strlen(reply);
}

#define open fake_open
#define read fake_read
#define write fake_write
#define close fake_close
#include "../epnetwork.c"

int main(void)
{
    char tmp[] = "/tmp/epnetwork-XXXXXX", name[33];
    assert(mkdtemp(tmp) && !chdir(tmp));
    epnetwork_status_t status;
    epnetwork_lease_t first = {0}, second = {0};
    assert(epnetwork_acquire(&first, EPNETWORK_STA, &status) == -ENOENT);
    assert(!epnetwork_trial("ab", "12345678") && !active);
    struct stat st;
    assert(!stat(EPNETWORK_PROFILE, &st) && (st.st_mode & 0777) == 0600);
    fail = 1;
    assert(epnetwork_trial("bad", "") == -ENETUNREACH && !active);
    assert(!epnetwork_saved_name(name) && !strcmp(name, "ab"));
    fail = 0;
    assert(!epnetwork_acquire(&first, EPNETWORK_STA, &status));
    assert(!strcmp(last_start, "net-sta 6162 3132333435363738"));
    assert(epnetwork_acquire(&second, EPNETWORK_AP, &status) == -EBUSY);
    assert(epnetwork_radio() >= 0 && active);
    assert(!epnetwork_release(&first) && !active);
    assert(!epnetwork_acquire(&second, EPNETWORK_AP, &status));
    close(second.owner_fd);
    assert(epnetwork_radio() >= 0 && !active);
    assert(!epnetwork_flight(true) && epnetwork_radio() == EPNETWORK_FLIGHT);
    assert(epnetwork_acquire(&first, EPNETWORK_AP, &status) == -EPERM);
    assert(!epnetwork_flight(false) && !active);
    assert(!epnetwork_forget() && epnetwork_saved_name(name) == -ENOENT);
    unlink(EPNETWORK_OWNER);
    unlink("request.lock");
    assert(!chdir("/") && !rmdir(tmp));
}
