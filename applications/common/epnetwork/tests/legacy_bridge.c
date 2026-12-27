/* Exercise both ends of network_request without a board. */
#include <assert.h>
#include <stdio.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "bmc_tcp.h"

static char response[3905];
static int host_open(const char *path, int flags, ...)
{
    (void)flags;
    if (strstr(path, "/network_request")) return 10000;
    assert(!strcmp(path, "/run/epnetwork.lock"));
    return open("/dev/null", O_RDONLY);
}
static ssize_t host_read(int fd, void *buf, size_t size)
{
    assert(fd == 10000 && strlen(response) <= size);
    memcpy(buf, response, strlen(response));
    return strlen(response);
}
static ssize_t host_write(int fd, const void *buf, size_t size)
{
    assert(fd == 10000 && size <= 200 && !strncmp(buf, "net-tcp ", 8));
    unsigned char wire[1952];
    bmc_tcp_command((const char *)buf + 8, (char *)wire, sizeof(wire), 1, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "127.0.0.1");
    if (wire[0] == '@') {
        unsigned n = wire[1] | (wire[2] << 8);
        assert(n && n <= 1920);
        strcpy(response, "data ");
        for (unsigned i = 0; i < n; ++i) sprintf(response + 5 + 2*i,"%02x",wire[3+i]);
    } else strcpy(response,(char *)wire);
    strcat(response, "\n");
    return size;
}
static int host_close(int fd) { return fd == 10000 ? 0 : close(fd); }
#define open host_open
#define read host_read
#define write host_write
#define close host_close
#include "../epnetwork.c"
