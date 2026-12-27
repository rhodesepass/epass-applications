#define _GNU_SOURCE
#include "broker.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

enum { CLIENTS = 16, LISTENERS = 2, STREAMS = 3 };
enum { LOCAL = 1, BORROWED = 2, FLIGHT = 4, DISPLAY = 8 };

struct client {
    int fd;
    unsigned cookie;
    epnetwork_mode_t mode;
};

struct listener {
    struct client *owner;
    unsigned id, remote, nonce;
    int64_t retry;
    epnetwork_listener_status_t status;
};

struct stream {
    struct client *owner;
    epnetwork_tcp_t tcp;
    unsigned id;
};

static struct client clients[CLIENTS];
static struct listener listeners[LISTENERS];
static struct stream streams[STREAMS];
static epnetwork_lease_t physical;
static epnetwork_status_t link_status;
static unsigned serial;
static bool keep, suspended;
static int64_t reconnect, joining, refresh, heartbeat;
static volatile sig_atomic_t stopping;

static void stop_service(int signal_number)
{
    (void)signal_number;
    stopping = 1;
}

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static unsigned next_id(void)
{
    if (!++serial) ++serial;
    return serial;
}

static int snapshot(const char *cmd, char reply[EPN_REPLY])
{
    /* BLE 管理握手可能跨过快速 SPI 轮询期限。只重试无消费副作用的查询。 */
    int rc = epn_request(cmd, reply);
    for (int i=0; i<2 && (rc==-ETIMEDOUT || rc==-EIO || rc==-EPROTO); ++i) {
        usleep(10000);
        rc = epn_request(cmd, reply);
    }
    return rc;
}

static epnetwork_mode_t demand(void)
{
    if (keep) return EPNETWORK_STA;
    for (int i = 0; i < CLIENTS; ++i)
        if (clients[i].mode == EPNETWORK_AP || clients[i].mode == EPNETWORK_STA)
            return clients[i].mode;
    return EPNETWORK_OFF;
}

static struct listener *lookup_listener(struct client *c, unsigned id)
{
    for (int i = 0; i < LISTENERS; ++i)
        if (listeners[i].owner == c && listeners[i].id == id) return &listeners[i];
    return NULL;
}

static struct stream *lookup_stream(struct client *c, unsigned id)
{
    for (int i = 0; i < STREAMS; ++i)
        if (streams[i].owner == c && streams[i].id == id) return &streams[i];
    return NULL;
}

static struct stream *free_stream(void)
{
    for (int i = 0; i < STREAMS; ++i)
        if (!streams[i].owner) return &streams[i];
    return NULL;
}

static int close_remote(unsigned id)
{
    if (!id) return 0;
    epnetwork_tcp_t tcp = {.id=id};
    return epnetwork_tcp_close(&tcp);
}

static void reset_listener(struct listener *l)
{
    close_remote(l->remote);
    l->remote = l->nonce = 0;
    l->retry = 0;
    l->status = (epnetwork_listener_status_t){
        .local.port=l->status.local.port,
        .state=suspended ? EPNETWORK_SUSPENDED : EPNETWORK_WAIT_NETWORK,
        .generation=link_status.generation,
    };
}

static void reset_objects(void)
{
    for (int i = 0; i < STREAMS; ++i) {
        struct stream *s = &streams[i];
        if (!s->owner) continue;
        epnetwork_tcp_close(&s->tcp);
        *s = (struct stream){0};
    }
    for (int i = 0; i < LISTENERS; ++i)
        if (listeners[i].owner) reset_listener(&listeners[i]);
}

static void drop_client(struct client *c)
{
    for (int i = 0; i < STREAMS; ++i) {
        if (streams[i].owner != c) continue;
        epnetwork_tcp_close(&streams[i].tcp);
        streams[i] = (struct stream){0};
    }
    for (int i = 0; i < LISTENERS; ++i) {
        if (listeners[i].owner != c) continue;
        reset_listener(&listeners[i]);
        listeners[i] = (struct listener){0};
    }
    if (c->mode) refresh = 0;
    c->cookie = 0;
    c->mode = EPNETWORK_OFF;
}

static int create_remote(const char *cmd, unsigned *id)
{
    char reply[EPN_REPLY], tail;
    int rc = !strncmp(cmd, "net-tcp listen ", 15) ? snapshot(cmd, reply) : epn_request(cmd, reply);
    unsigned value;
    if (rc) return rc;
    if (sscanf(reply, "tcp %8x%c", &value, &tail) != 1 || !value) return -EPROTO;
    *id = value;
    return 0;
}

static void update_listener(struct listener *l)
{
    if (!l->owner || l->status.state == EPNETWORK_LISTENING || now_ms() < l->retry) return;
    l->status.generation = link_status.generation;
    if (link_status.state != EPNETWORK_READY || suspended) {
        l->status.state = suspended ? EPNETWORK_SUSPENDED : EPNETWORK_WAIT_NETWORK;
        l->status.error = 0;
        return;
    }
    int rc = 0;
    if (!l->remote) {
        if (!l->nonce) l->nonce = next_id();
        char cmd[96];
        snprintf(cmd, sizeof(cmd), "net-tcp listen %s %08x %u",
                 physical.token, l->nonce, l->status.local.port);
        rc = create_remote(cmd, &l->remote);
    }
    if (!rc) {
        epnetwork_tcp_t tcp = {.id=l->remote};
        rc = epnetwork_tcp_keepalive(&tcp);
        if (rc == -EAGAIN) { l->status.error = -EINPROGRESS; return; }
    }
    if (rc) {
        close_remote(l->remote);
        l->remote = 0;
        l->status.state = EPNETWORK_LISTEN_ERROR;
        l->status.error = rc;
        l->retry = now_ms() + 1000;
        return;
    }
    l->status.error = 0;
    l->status.state = EPNETWORK_LISTENING;
    sscanf(link_status.url, "http://%15[0-9.]", l->status.local.ip);
}

static void public_status(struct client *c, epnetwork_status_t *out)
{
    *out = link_status;
    epn_public_status(out);
    if (c->mode == EPNETWORK_AP && out->mode == EPNETWORK_AP)
        memcpy(out->ap_password, link_status.ap_password, sizeof(out->ap_password));
}

static void discard_physical(void)
{
    if (physical.token[0]) close(physical.owner_fd);
    physical = (epnetwork_lease_t){0};
    joining = 0;
}

static void reconcile(void)
{
    int64_t now = now_ms();
    epnetwork_mode_t wanted = demand();
    refresh = now + (joining ? 150 : 600);
    if (!wanted && !physical.token[0]) {
        bool following = false;
        for (int i = 0; i < CLIENTS; ++i) following |= clients[i].mode == EPNETWORK_FOLLOW;
        if (!following) { refresh = now + 5000; return; }
    }
    char reply[EPN_REPLY];
    unsigned mode, state, flags, epoch;
    int rc = snapshot("net-session", reply);
    if (rc || sscanf(reply, "session %u %u %u %u", &mode, &state, &flags, &epoch) != 4) {
        link_status.error = rc ? rc : -EPROTONOSUPPORT;
        refresh = now + 1000;
        return;
    }
    bool ours = physical.token[0] && (flags & LOCAL);
    if (flags & FLIGHT) {
        for (int i=0;i<CLIENTS;++i)
            if (clients[i].mode) clients[i].mode=EPNETWORK_FOLLOW;
    }
    if (!ours && physical.token[0]) discard_physical();
    bool pause = (flags & (FLIGHT | DISPLAY)) || (mode && !ours);
    if (!ours || state != EPNETWORK_READY || epoch != link_status.generation || suspended != pause) {
        bool invalidate = link_status.state == EPNETWORK_READY || suspended != pause;
        suspended = pause;
        link_status = (epnetwork_status_t){.generation=epoch};
        if (invalidate) reset_objects();
    }
    if (pause) {
        link_status.error = flags & FLIGHT ? -EPERM : -EBUSY;
        return;
    }
    link_status.error = 0;
    if (ours && ((!wanted && !(flags & BORROWED)) || state == EPNETWORK_FAILED ||
                 (joining && state != EPNETWORK_READY && now >= joining))) {
        reset_objects();
        rc = epnetwork_release(&physical);
        joining = 0;
        link_status = (epnetwork_status_t){.generation=epoch};
        if (wanted) {
            reconnect = now + 2500;
            link_status.error = rc ? rc : -ENETUNREACH;
        }
        return;
    }
    if (!ours && wanted) {
        if (now < reconnect) return;
        rc = epn_begin(&physical, wanted);
        if (rc) {
            link_status.error = rc;
            reconnect = now + 1500;
            return;
        }
        joining = now + 20000;
        link_status.mode = wanted;
        link_status.state = EPNETWORK_CONNECTING;
        refresh = now + 100;
    } else if (ours && state == EPNETWORK_READY && link_status.state != EPNETWORK_READY) {
        epnetwork_status_t status;
        rc = epn_raw_status(&status);
        if (rc || status.state != EPNETWORK_READY) return;
        if (strcmp(status.token, physical.token)) { discard_physical(); return; }
        joining = 0;
        link_status = status;
    } else if (ours && state == EPNETWORK_CONNECTING) {
        link_status.mode = mode;
        link_status.state = EPNETWORK_CONNECTING;
    }
    for (int i = 0; i < LISTENERS; ++i) update_listener(&listeners[i]);
}

static int attach(struct client *c, unsigned mode, struct epn_response *out)
{
    if (mode < EPNETWORK_AP || mode > EPNETWORK_ANY || c->cookie) return -EINVAL;
    epnetwork_mode_t wanted = demand();
    if (mode == EPNETWORK_ANY)
        mode = wanted ? wanted : physical.token[0] && link_status.mode ? link_status.mode : EPNETWORK_STA;
    if (mode!=EPNETWORK_FOLLOW && physical.token[0] && link_status.mode &&
        link_status.mode!=mode) return -EBUSY;
    if (mode != EPNETWORK_FOLLOW && wanted && wanted != mode) return -EBUSY;
    if (mode == EPNETWORK_STA && !wanted) {
        char ssid[33];
        int rc = epnetwork_saved_name(ssid);
        if (rc) return rc;
    }
    if (!wanted && mode != EPNETWORK_FOLLOW) reconnect = 0;
    c->mode = mode;
    c->cookie = next_id();
    reconcile();
    out->cookie = c->cookie;
    public_status(c, &out->status);
    return 0;
}

static int set_keep(bool enable)
{
    if (enable) {
        if (demand() == EPNETWORK_AP) return -EBUSY;
        char ssid[33];
        int rc = epnetwork_saved_name(ssid);
        if (rc) return rc;
        int fd = open(EPNETWORK_KEEP, O_WRONLY|O_CREAT|O_CLOEXEC|O_NOFOLLOW, 0600);
        if (fd < 0) return -errno;
        close(fd);
    } else if (unlink(EPNETWORK_KEEP) && errno != ENOENT) return -errno;
    keep = enable;
    reconnect = 0;
    reconcile();
    return 0;
}

static int listen_port(struct client *c, unsigned port, struct epn_response *out)
{
    if (!port || port > 65535) return -EINVAL;
    if (port == 80) return -EADDRINUSE;
    struct listener *slot = NULL;
    for (int i = 0; i < LISTENERS; ++i) {
        if (!listeners[i].owner) slot = &listeners[i];
        else if (listeners[i].status.local.port == port) return -EADDRINUSE;
    }
    if (!slot) return -EMFILE;
    *slot = (struct listener){.owner=c, .id=next_id(), .status.local.port=port};
    update_listener(slot);
    out->id = slot->id;
    out->listener = slot->status;
    return 0;
}

static int accept_client(struct listener *l, struct epn_response *out)
{
    if (l->status.state != EPNETWORK_LISTENING) return -EAGAIN;
    struct stream *s = free_stream();
    if (!s) return -EMFILE;
    char cmd[72], reply[EPN_REPLY], tail;
    snprintf(cmd, sizeof(cmd), "net-tcp %08x accept %08x", l->remote, next_id());
    int rc = epn_request(cmd, reply);
    if (rc == -ETIMEDOUT || rc == -EIO) rc = epn_request(cmd, reply);
    if (rc) return rc;
    if (!strcmp(reply, "wait")) return -EAGAIN;
    unsigned id, port;
    if (sscanf(reply, "peer %8x %15[0-9.] %u%c", &id, out->peer.ip, &port, &tail) != 3 ||
        !id || !port || port > 65535) return -EPROTO;
    out->peer.port = port;
    *s = (struct stream){.owner=l->owner, .id=next_id(), .tcp.id=id};
    out->id = s->id;
    return 0;
}

static int open_stream(struct client *c, const char *host, unsigned port, struct epn_response *out)
{
    if (suspended || link_status.state != EPNETWORK_READY) return -ENETDOWN;
    if (!port || port > 65535 || !*host || !memchr(host, 0, 145) ||
        strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != strlen(host))
        return -EINVAL;
    struct stream *s = free_stream();
    if (!s) return -EMFILE;
    char cmd[201];
    snprintf(cmd, sizeof(cmd), "net-tcp dial %s %u %s", physical.token, port, host);
    unsigned id;
    int rc = create_remote(cmd, &id);
    if (rc) return rc;
    *s = (struct stream){.owner=c, .id=next_id(), .tcp.id=id};
    out->id = s->id;
    return 0;
}

static int addresses(struct stream *s, struct epn_response *out)
{
    char cmd[48], reply[EPN_REPLY], tail;
    snprintf(cmd, sizeof(cmd), "net-tcp %08x names", s->tcp.id);
    int rc = snapshot(cmd, reply);
    if (rc) return rc;
    unsigned local, peer;
    if (sscanf(reply, "names %15[0-9.] %u %15[0-9.] %u%c", out->local.ip, &local,
               out->peer.ip, &peer, &tail) != 4 || local > 65535 || peer > 65535)
        return -EPROTO;
    out->local.port = local;
    out->peer.port = peer;
    return 0;
}

static int poll_batch(unsigned ids[], const unsigned events[], unsigned n, unsigned results[])
{
    if (!n) return 0;
    char cmd[96] = "net-tcp poll", reply[EPN_REPLY];
    int at = strlen(cmd);
    for (unsigned i = 0; i < n; ++i)
        at += snprintf(cmd + at, sizeof(cmd) - at, " %08x/%x", ids[i], events[i] & 3);
    int rc = snapshot(cmd, reply);
    if (rc) return rc;
    if (strncmp(reply, "poll", 4)) return -EPROTO;
    at = 4;
    for (unsigned i = 0; i < n; ++i) {
        int skip = 0;
        if (sscanf(reply + at, " %2x%n", &results[i], &skip) != 1 || skip != 3) return -EPROTO;
        at += skip;
    }
    return reply[at] ? -EPROTO : 0;
}

static int poll_client(struct client *c, const struct epn_request *req, struct epn_response *out)
{
    if (!req->value || req->value > EPNETWORK_POLL_MAX) return -EINVAL;
    unsigned ids[EPNETWORK_POLL_MAX], events[EPNETWORK_POLL_MAX], results[EPNETWORK_POLL_MAX];
    unsigned map[EPNETWORK_POLL_MAX], n = 0;
    for (unsigned i = 0; i < req->value; ++i) {
        if (req->listeners & (1u << i)) {
            struct listener *l = lookup_listener(c, req->ids[i]);
            if (!l) { out->revents[i] = EPNETWORK_INVALID; continue; }
            if (l->status.state == EPNETWORK_LISTEN_ERROR) out->revents[i] = EPNETWORK_ERROR;
            if (l->status.state != EPNETWORK_LISTENING) continue;
            ids[n] = l->remote;
        } else {
            struct stream *s = lookup_stream(c, req->ids[i]);
            if (!s) { out->revents[i] = EPNETWORK_INVALID; continue; }
            ids[n] = s->tcp.id;
        }
        map[n] = i;
        events[n++] = req->events[i];
    }
    int rc = poll_batch(ids, events, n, results);
    if (rc) {
        refresh = 0;
        if (rc != -EACCES && rc != -EPERM && rc != -EBUSY) return rc;
        reconcile();
        return 0;
    }
    for (unsigned i = 0; i < n; ++i) {
        unsigned idx = map[i];
        if ((results[i] & EPNETWORK_INVALID) && (req->listeners & (1u << idx))) {
            struct listener *l = lookup_listener(c, req->ids[idx]);
            reset_listener(l);
            refresh = 0;
        } else out->revents[idx] = results[i];
    }
    int ready = 0;
    for (unsigned i = 0; i < req->value; ++i) ready += out->revents[i] != 0;
    return ready;
}

/* SDK 进程存在但应用在处理其他工作时，也要续期空闲连接。 */
static void renew(void)
{
    unsigned ids[EPNETWORK_POLL_MAX], events[EPNETWORK_POLL_MAX] = {0};
    unsigned results[EPNETWORK_POLL_MAX], n = 0;
    for (int i = 0; i < LISTENERS; ++i)
        if (listeners[i].remote) ids[n++] = listeners[i].remote;
    for (int i = 0; i < STREAMS; ++i)
        if (streams[i].owner) ids[n++] = streams[i].tcp.id;
    if (poll_batch(ids, events, n, results)) { refresh = 0; return; }
    for (unsigned k = 0; k < n; ++k) {
        if (!(results[k] & EPNETWORK_INVALID)) continue;
        for (int i = 0; i < LISTENERS; ++i)
            if (listeners[i].remote == ids[k]) reset_listener(&listeners[i]);
        for (int i = 0; i < STREAMS; ++i)
            if (streams[i].tcp.id == ids[k]) streams[i] = (struct stream){0};
    }
}

static int dispatch(struct client *c, const struct epn_request *req, struct epn_response *out)
{
    if (req->version != EPN_WIRE) return -EPROTO;
    if (!c->cookie && req->op == NET_KEEP) return set_keep(req->value != 0);
    if (!c->cookie && req->op == NET_ATTACH) return attach(c, req->value, out);
    if (!c->cookie || c->cookie != req->cookie) return -ESTALE;
    switch (req->op) {
    case NET_DETACH: drop_client(c); reconcile(); return 0;
    case NET_STATUS: public_status(c, &out->status); return 0;
    case TCP_OPEN: return open_stream(c, req->data, req->value, out);
    case TCP_LISTEN: return listen_port(c, req->value, out);
    case TCP_POLL: return poll_client(c, req, out);
    case TCP_QUERY: case TCP_ACCEPT: case TCP_UNLISTEN: {
        struct listener *l = lookup_listener(c, req->id);
        if (!l) return -ENOENT;
        if (req->op == TCP_UNLISTEN) {
            reset_listener(l);
            *l = (struct listener){0};
            return 0;
        }
        if (req->op == TCP_ACCEPT) return accept_client(l, out);
        update_listener(l);
        out->listener = l->status;
        return 0;
    }
    default: break;
    }
    struct stream *s = lookup_stream(c, req->id);
    if (!s) return -ENOENT;
    switch (req->op) {
    case TCP_CLOSE: {
        int rc = epnetwork_tcp_close(&s->tcp);
        *s = (struct stream){0};
        return rc;
    }
    case TCP_NAMES: return addresses(s, out);
    case TCP_READY: return epnetwork_tcp_keepalive(&s->tcp);
    case TCP_SEND: return req->value <= EPN_TX ?
        epnetwork_tcp_send(&s->tcp, req->data, req->value) : -EINVAL;
    case TCP_RECV: return req->value <= EPN_RX ?
        epnetwork_tcp_recv(&s->tcp, out->data, req->value) : -EINVAL;
    default: return -EINVAL;
    }
}

static int serve(void)
{
    int singleton = open(EPNETWORK_SOCKET ".lock", O_RDONLY|O_CLOEXEC|O_CREAT|O_NOFOLLOW, 0600);
    if (singleton < 0 || flock(singleton, LOCK_EX|LOCK_NB)) return 1;
    struct sockaddr_un addr = {.sun_family=AF_UNIX, .sun_path=EPNETWORK_SOCKET};
    int server = socket(AF_UNIX, SOCK_SEQPACKET|SOCK_NONBLOCK|SOCK_CLOEXEC, 0);
    if (server < 0) return 1;
    unlink(addr.sun_path);
    if (bind(server, (struct sockaddr *)&addr, sizeof(addr)) || listen(server, CLIENTS)) return 1;
    serial = (unsigned)now_ms() ^ ((unsigned)getpid() << 16);
    keep = !access(EPNETWORK_KEEP, F_OK);
    for (int i = 0; i < CLIENTS; ++i) clients[i].fd = -1;
    epnetwork_radio();
    while (!stopping) {
        if (now_ms() >= refresh) reconcile();
        if (now_ms() >= heartbeat) {
            renew();
            heartbeat = now_ms() + 10000;
        }
        struct pollfd fds[CLIENTS+1] = {{.fd=server, .events=POLLIN}};
        for (int i = 0; i < CLIENTS; ++i)
            fds[i+1] = (struct pollfd){.fd=clients[i].fd, .events=POLLIN};
        int64_t delay = refresh - now_ms();
        int n = poll(fds, CLIENTS+1, delay <= 0 ? 0 : delay > 1000 ? 1000 : (int)delay);
        if (n < 0 && errno != EINTR) return 1;
        if (n <= 0) continue;
        for (int i = 0; i < CLIENTS; ++i) {
            if (!fds[i+1].revents) continue;
            struct client *c = &clients[i];
            struct epn_request req;
            struct epn_response out = {0};
            ssize_t got = recv(c->fd, &req, sizeof(req), MSG_TRUNC);
            if (got == sizeof(req)) {
                out.result = dispatch(c, &req, &out);
                if (send(c->fd, &out, sizeof(out), MSG_NOSIGNAL) == sizeof(out)) continue;
            }
            drop_client(c);
            close(c->fd);
            c->fd = -1;
        }
        if (fds[0].revents & POLLIN) {
            int fd = accept4(server, NULL, NULL, SOCK_CLOEXEC|SOCK_NONBLOCK);
            if (fd < 0) continue;
            for (int i = 0; i < CLIENTS; ++i) {
                if (clients[i].fd >= 0) continue;
                clients[i].fd = fd;
                fd = -1;
                break;
            }
            if (fd >= 0) close(fd);
        }
    }
    reset_objects();
    epnetwork_release(&physical);
    unlink(addr.sun_path);
    return 0;
}

int main(void)
{
    umask(0077);
    signal(SIGTERM, stop_service);
    signal(SIGINT, stop_service);
    return serve();
}
