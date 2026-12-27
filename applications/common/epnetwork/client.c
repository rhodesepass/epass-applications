#include "broker.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int connect_service(void)
{
    struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = EPNETWORK_SOCKET};
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return -errno;
    struct timeval limit = {.tv_sec = 7};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit)) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit)) ||
        connect(fd, (struct sockaddr *)&addr, sizeof(addr))) {
        int rc = -errno;
        close(fd);
        return rc;
    }
    return fd;
}

/* 每条连接只允许一个在途事务。响应不确定时废弃会话，不能重播 send 或 recv。 */
static int call(int fd, unsigned cookie, struct epn_request req, struct epn_response *res)
{
    static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
    if (fd < 0) return -EBADF;
    req.version = EPN_WIRE;
    req.cookie = cookie;
    pthread_mutex_lock(&gate);
    ssize_t n;
    do n = send(fd, &req, sizeof(req), MSG_NOSIGNAL); while (n < 0 && errno == EINTR);
    if (n == sizeof(req)) {
        do n = recv(fd, res, sizeof(*res), MSG_TRUNC); while (n < 0 && errno == EINTR);
    } else if (n >= 0) n = 0;
    int rc;
    if (n != sizeof(*res)) {
        rc = n == 0 ? -EPIPE : n > 0 ? -EPROTO : errno == EAGAIN ? -ETIMEDOUT : -errno;
        shutdown(fd, SHUT_RDWR);
    } else rc = res->result;
    pthread_mutex_unlock(&gate);
    return rc;
}

int epnetwork_get_keep(void)
{
    if (!access(EPNETWORK_KEEP, F_OK)) return 1;
    return errno == ENOENT ? 0 : -errno;
}

int epnetwork_set_keep(bool enabled)
{
    int fd = connect_service();
    if (fd < 0) return fd;
    struct epn_response res;
    int rc = call(fd, 0, (struct epn_request){.op=NET_KEEP, .value=enabled}, &res);
    close(fd);
    return rc;
}

int epnetwork_lease_status(const epnetwork_lease_t *lease, epnetwork_status_t *status)
{
    if (!lease || !status || !lease->cookie) return -EINVAL;
    struct epn_response res;
    int rc = call(lease->owner_fd, lease->cookie, (struct epn_request){.op=NET_STATUS}, &res);
    if (!rc) *status = res.status;
    return rc;
}

int epnetwork_wait_change(const epnetwork_lease_t *lease, epnetwork_status_t *previous, int timeout_ms)
{
    if (!previous || timeout_ms < 0) return -EINVAL;
    int64_t end = now_ms() + timeout_ms;
    for (;;) {
        epnetwork_status_t s;
        int rc = epnetwork_lease_status(lease, &s);
        if (rc) return rc;
        if (s.generation != previous->generation || s.mode != previous->mode ||
            s.state != previous->state || s.error != previous->error) {
            *previous = s;
            return 1;
        }
        int64_t left = end - now_ms();
        if (left <= 0) return 0;
        usleep((left > 100 ? 100 : left) * 1000);
    }
}

int epn_borrow(epnetwork_lease_t *lease, epnetwork_mode_t mode, epnetwork_status_t *status)
{
    if (mode < EPNETWORK_AP || mode > EPNETWORK_ANY) return -EINVAL;
    int fd = connect_service();
    if (fd < 0) return fd;
    struct epn_response res;
    int rc = call(fd, 0, (struct epn_request){.op=NET_ATTACH, .value=mode}, &res);
    if (rc) { close(fd); return rc; }
    *lease = (epnetwork_lease_t){.cookie=res.cookie, .owner_fd=fd};
    *status = res.status;
    int64_t end = now_ms() + 22000;
    while (mode != EPNETWORK_FOLLOW && status->state != EPNETWORK_READY) {
        if (status->error < 0) { rc = status->error; break; }
        if (now_ms() >= end) { rc = -ETIMEDOUT; break; }
        usleep(100000);
        rc = epnetwork_lease_status(lease, status);
        if (rc) break;
    }
    if (rc) { epn_return(lease); return rc; }
    snprintf(lease->token, sizeof(lease->token), "%s", status->token[0] ? status->token : "follow");
    return 0;
}

int epn_return(epnetwork_lease_t *lease)
{
    struct epn_response res;
    int rc = call(lease->owner_fd, lease->cookie, (struct epn_request){.op=NET_DETACH}, &res);
    close(lease->owner_fd);
    *lease = (epnetwork_lease_t){0};
    return rc;
}

int epn_open(epnetwork_tcp_t *tcp, const epnetwork_lease_t *lease, const char *host, uint16_t port)
{
    struct epn_request req = {.op=TCP_OPEN, .value=port};
    strcpy(req.data, host);
    struct epn_response res;
    int rc = call(lease->owner_fd, lease->cookie, req, &res);
    if (rc) return rc;
    *tcp = (epnetwork_tcp_t){.id=res.id, .cookie=lease->cookie, .fd=lease->owner_fd};
    int64_t end = now_ms() + 10000;
    while ((rc = epnetwork_tcp_keepalive(tcp)) == -EAGAIN && now_ms() < end)
        usleep(30000);
    if (rc) epnetwork_tcp_close(tcp);
    return rc == -EAGAIN ? -ETIMEDOUT : rc;
}

int epn_transfer(const epnetwork_tcp_t *tcp, unsigned op, void *buf, size_t length)
{
    struct epn_request req = {.op=op, .id=tcp->id, .value=length};
    if (op == TCP_SEND) memcpy(req.data, buf, length);
    struct epn_response res;
    int rc = call(tcp->fd, tcp->cookie, req, &res);
    if (rc > 0 && (size_t)rc > length) return -EPROTO;
    if (op == TCP_RECV && rc > 0) memcpy(buf, res.data, rc);
    return rc;
}

int epnetwork_tcp_addresses(const epnetwork_tcp_t *tcp, epnetwork_endpoint_t *local, epnetwork_endpoint_t *peer)
{
    if (!tcp || !tcp->cookie || !tcp->id) return -ENOTCONN;
    struct epn_response res;
    int rc = call(tcp->fd, tcp->cookie, (struct epn_request){.op=TCP_NAMES, .id=tcp->id}, &res);
    if (!rc && local) *local = res.local;
    if (!rc && peer) *peer = res.peer;
    return rc;
}

int epnetwork_tcp_listener_status(const epnetwork_tcp_listener_t *l, epnetwork_listener_status_t *status)
{
    if (!l || !status) return -EINVAL;
    if (!l->id) { *status = (epnetwork_listener_status_t){.state=EPNETWORK_CLOSED}; return 0; }
    struct epn_response res;
    int rc = call(l->fd, l->cookie, (struct epn_request){.op=TCP_QUERY, .id=l->id}, &res);
    if (!rc) *status = res.listener;
    return rc;
}

int epnetwork_tcp_listen(epnetwork_tcp_listener_t *l, const epnetwork_lease_t *lease,
                         uint16_t port, unsigned backlog, epnetwork_endpoint_t *local)
{
    if (!l || l->id || !lease || !lease->cookie || !port || !backlog) return -EINVAL;
    struct epn_response res;
    int rc = call(lease->owner_fd, lease->cookie, (struct epn_request){.op=TCP_LISTEN, .value=port}, &res);
    if (rc) return rc;
    *l = (epnetwork_tcp_listener_t){.id=res.id, .cookie=lease->cookie, .fd=lease->owner_fd};
    int64_t end = now_ms() + 3000;
    while (res.listener.error == -EINPROGRESS && now_ms() < end) {
        usleep(20000);
        rc = epnetwork_tcp_listener_status(l, &res.listener);
        if (rc) break;
    }
    if (!rc && res.listener.error) rc = res.listener.error == -EINPROGRESS ? -ETIMEDOUT : res.listener.error;
    if (rc) { epnetwork_tcp_listener_close(l); return rc; }
    if (local) *local = res.listener.local;
    return 0;
}

int epnetwork_tcp_accept(const epnetwork_tcp_listener_t *l, epnetwork_tcp_t *tcp, epnetwork_endpoint_t *peer)
{
    if (!l || !l->id || !tcp || tcp->id) return -EINVAL;
    struct epn_response res;
    int rc = call(l->fd, l->cookie, (struct epn_request){.op=TCP_ACCEPT, .id=l->id}, &res);
    if (!rc) {
        *tcp = (epnetwork_tcp_t){.id=res.id, .cookie=l->cookie, .fd=l->fd};
        if (peer) *peer = res.peer;
    }
    return rc;
}

int epnetwork_tcp_listener_close(epnetwork_tcp_listener_t *l)
{
    if (!l || !l->id) return 0;
    struct epn_response res;
    int rc = call(l->fd, l->cookie, (struct epn_request){.op=TCP_UNLISTEN, .id=l->id}, &res);
    *l = (epnetwork_tcp_listener_t){0};
    return rc;
}

int epnetwork_tcp_poll(epnetwork_tcp_pollfd_t *fds, size_t count, int timeout_ms)
{
    if (!fds || !count || count > EPNETWORK_POLL_MAX || timeout_ms < 0) return -EINVAL;
    struct epn_request req = {.op=TCP_POLL, .value=count};
    int fd = -1;
    unsigned cookie = 0;
    for (size_t i = 0; i < count; ++i) {
        const epnetwork_tcp_listener_t *l = fds[i].listener;
        const epnetwork_tcp_t *s = fds[i].stream;
        if (!!l == !!s || fds[i].events > (l ? 1u : 3u)) return -EINVAL;
        if (i && cookie != (l ? l->cookie : s->cookie)) return -EXDEV;
        cookie = l ? l->cookie : s->cookie;
        fd = l ? l->fd : s->fd;
        req.ids[i] = l ? l->id : s->id;
        if (!cookie || !req.ids[i]) return -EBADF;
        if (l) req.listeners |= 1u << i;
        req.events[i] = fds[i].events;
        fds[i].revents = 0;
    }
    int64_t end = now_ms() + timeout_ms;
    for (;;) {
        struct epn_response res;
        int rc = call(fd, cookie, req, &res);
        if (rc < 0) return rc;
        for (size_t i = 0; i < count; ++i) fds[i].revents = res.revents[i];
        int64_t left = end - now_ms();
        if (rc || left <= 0) return rc;
        int step = count == 1 && fds[0].listener ? 50 : 8;
        usleep((left > step ? step : left) * 1000);
    }
}
