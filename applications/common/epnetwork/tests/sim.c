/* Host bridge. Only Wi-Fi and sysfs are simulated. TCP uses the C3 command handler. */
#include <assert.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "bmc_tcp.h"

atomic_uint host_epoch = 1;
static int mode;
static char reply[3905];
#define KEY "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
static int sim_open(const char *path, int flags, ...)
{
    if (strstr(path, "/network_request")) return 10000;
    if (!strcmp(path, "/run/epnetwork.lock")) path = "request.lock";
    return open(path, flags, 0600);
}

static ssize_t sim_write(int fd, const void *data, size_t size)
{
    if (fd != 10000) return write(fd, data, size);
    const char *cmd = data;
    assert(strlen(cmd) == size && size <= 200);
    strcpy(reply, "ok");
    if (!strcmp(cmd, "net-radio")) {
        snprintf(reply,sizeof(reply),"radio %u %s", mode ? 4 : 0, mode ? KEY : "-");
    } else if (!strcmp(cmd, "net-session")) {
        int flight = !access("flight", F_OK);
        int managed = !access("managed", F_OK);
        if ((flight || managed || !access("disconnect", F_OK)) && mode) {
            ++host_epoch;
            mode = 0;
            unlink("disconnect");
        }
        unsigned flags = flight ? 4 : mode ? 1 : 0;
        if (!access("casting", F_OK)) flags |= 8;
        snprintf(reply,sizeof(reply),"session %d %d %u %u",managed ? 1 : mode,
                 mode || managed ? 2 : 0,flags,host_epoch);
    } else if (!strcmp(cmd, "net-info")) {
        snprintf(reply, sizeof(reply), "wifi %d %d 0 6162 http://127.0.0.1 " KEY " - %u",
                 mode, mode ? 2 : 0, host_epoch);
    } else if (!strcmp(cmd, "net-drop " KEY)) {
        mode = 0;
        host_epoch++;
    } else if (!strcmp(cmd,"net-ap") || !strncmp(cmd, "net-sta ", 8)) {
        assert(!mode);
        mode = !strcmp(cmd,"net-ap") ? 1 : 2;
        strcpy(reply,"lease " KEY);
    } else if (!strncmp(cmd, "net-tcp ", 8)) {
        char wire[1952];
        bmc_tcp_command(cmd + 8, wire, sizeof(wire), host_epoch, mode ? KEY : "", "127.0.0.1");
        if (*wire == '@') {
            unsigned n = (unsigned char)wire[1] | ((unsigned char)wire[2] << 8);
            assert(n && n <= 1920);
            strcpy(reply, "data ");
            for (unsigned i=0; i<n; ++i)
                sprintf(reply+5+2*i, "%02x", (unsigned char)wire[i+3]);
        } else strcpy(reply,wire);
    } else assert(0);
    strcat(reply,"\n");
    return size;
}

static ssize_t sim_read(int fd, void *buf, size_t size)
{
    if (fd != 10000) return read(fd,buf,size);
    size_t n = strlen(reply);
    assert(n <= size);
    memcpy(buf,reply,n);
    return n;
}

static int sim_close(int fd) { return fd == 10000 ? 0 : close(fd); }
#define open sim_open
#define write sim_write
#define read sim_read
#define close sim_close
#include "../epnetwork.c"
