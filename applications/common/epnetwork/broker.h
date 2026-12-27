#pragma once
#include "epnetwork.h"
#include <stdint.h>

#ifndef EPNETWORK_SOCKET
#define EPNETWORK_SOCKET "/run/epnetwork.sock"
#endif
#ifndef EPNETWORK_KEEP
#define EPNETWORK_KEEP "/root/.epass/wifi.keep"
#endif
#ifndef EPNETWORK_OWNER
#define EPNETWORK_OWNER "/run/epnetwork.owner"
#endif

enum { EPN_WIRE = 0x45504e03, EPN_TX = 84, EPN_RX = 1920, EPN_REPLY = 3905 };
enum operation {
    NET_ATTACH, NET_DETACH, NET_STATUS, NET_KEEP,
    TCP_OPEN, TCP_READY, TCP_SEND, TCP_RECV, TCP_NAMES, TCP_CLOSE,
    TCP_LISTEN, TCP_QUERY, TCP_ACCEPT, TCP_UNLISTEN, TCP_POLL
};

struct epn_request {
    unsigned version, cookie, op, id, value;
    unsigned ids[EPNETWORK_POLL_MAX], events[EPNETWORK_POLL_MAX];
    unsigned listeners;
    char data[145];
};

struct epn_response {
    int result;
    unsigned id, cookie;
    epnetwork_status_t status;
    epnetwork_listener_status_t listener;
    epnetwork_endpoint_t local, peer;
    unsigned revents[EPNETWORK_POLL_MAX];
    unsigned char data[EPN_RX];
};

int epn_request(const char *cmd, char reply[EPN_REPLY]);
int epn_begin(epnetwork_lease_t *lease, epnetwork_mode_t mode);
int epn_raw_status(epnetwork_status_t *status);
void epn_public_status(epnetwork_status_t *status);
int epn_borrow(epnetwork_lease_t *lease, epnetwork_mode_t mode, epnetwork_status_t *status);
int epn_return(epnetwork_lease_t *lease);
int epn_open(epnetwork_tcp_t *tcp, const epnetwork_lease_t *lease, const char *host, uint16_t port);
int epn_transfer(const epnetwork_tcp_t *tcp, unsigned op, void *buf, size_t length);
