#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { EPNETWORK_MAX_APS = 12, EPNETWORK_HTTP_BODY_LIMIT = 4096 };
enum { EPNETWORK_PAIR_QR_MAX = 384, EPNETWORK_PAIR_TICKET_SECONDS = 120 };

typedef enum { EPNETWORK_OFF, EPNETWORK_AP, EPNETWORK_STA, EPNETWORK_FOLLOW, EPNETWORK_ANY } epnetwork_mode_t;
typedef enum { EPNETWORK_DOWN, EPNETWORK_CONNECTING, EPNETWORK_READY, EPNETWORK_FAILED } epnetwork_state_t;

typedef struct {
    epnetwork_mode_t mode;
    epnetwork_state_t state;
    int error;
    char ssid[33];
    char url[64];
    char token[33];
    char ap_password[17];
    unsigned generation;
} epnetwork_status_t;

typedef struct {
    char ssid[33];
    int rssi;
    bool secured;
} epnetwork_ap_t;

typedef struct {
    int status;
    size_t length;
    bool truncated;
    uint8_t body[EPNETWORK_HTTP_BODY_LIMIT];
} epnetwork_http_response_t;

/* Errors are negative errno values. Calls may block; run them off the UI thread. */
int epnetwork_status(epnetwork_status_t *status);
int epnetwork_scan(epnetwork_ap_t *aps, size_t capacity);
enum { EPNETWORK_BLE = 1, EPNETWORK_PASS = 2, EPNETWORK_HOTSPOT = 4,
       EPNETWORK_STATION = 8, EPNETWORK_FLIGHT = 16 };
typedef struct { char token[33]; int owner_fd; unsigned cookie; } epnetwork_lease_t;

int epnetwork_radio(void);
int epnetwork_flight(bool enable);
int epnetwork_trial(const char *ssid, const char *password);
int epnetwork_saved_name(char ssid[33]);
int epnetwork_forget(void);
/* Zero-initialize before first use. Only a matching lease can release a local session. */
int epnetwork_acquire(epnetwork_lease_t *lease, epnetwork_mode_t mode, epnetwork_status_t *status);
int epnetwork_lease_status(const epnetwork_lease_t *lease, epnetwork_status_t *status);
int epnetwork_wait_change(const epnetwork_lease_t *lease, epnetwork_status_t *previous, int timeout_ms);
int epnetwork_set_keep(bool enabled);
int epnetwork_get_keep(void);
/* Exclusive display handoff needs the management token. Ordinary applications use acquire. */
int epnetwork_acquire_exclusive(epnetwork_lease_t *lease, epnetwork_mode_t mode, epnetwork_status_t *status);
int epnetwork_display_status(epnetwork_status_t *status);
int epnetwork_release(epnetwork_lease_t *lease);
int epnetwork_wifi_qr(const epnetwork_status_t *status, char *qr, size_t capacity);
/* With a buffer of EPNETWORK_PAIR_QR_MAX bytes, issues a new one-time ticket. */
int epnetwork_pair_qr(char *qr, size_t capacity);
int epnetwork_http_get(const char *url, epnetwork_http_response_t *response);

/* Start with {0}, close before releasing the lease.
 * Reads/writes may be partial, -EAGAIN means retry, recv returning 0 means EOF. */
typedef struct { unsigned id, cookie; int fd; } epnetwork_tcp_t;
int epnetwork_tcp_open(epnetwork_tcp_t *tcp, const epnetwork_lease_t *lease,
                       const char *host, uint16_t port);
int epnetwork_tcp_send(epnetwork_tcp_t *tcp, const void *buf, size_t length);
int epnetwork_tcp_recv(epnetwork_tcp_t *tcp, void *buf, size_t length);
int epnetwork_tcp_keepalive(epnetwork_tcp_t *tcp);
int epnetwork_tcp_close(epnetwork_tcp_t *tcp);

typedef struct { unsigned id, cookie; int fd; } epnetwork_tcp_listener_t;
typedef struct { char ip[16]; uint16_t port; } epnetwork_endpoint_t;
typedef enum {
    EPNETWORK_WAIT_NETWORK, EPNETWORK_LISTENING, EPNETWORK_SUSPENDED,
    EPNETWORK_LISTEN_ERROR, EPNETWORK_CLOSED
} epnetwork_listener_state_t;
typedef struct {
    epnetwork_listener_state_t state;
    epnetwork_endpoint_t local;
    int error;
    unsigned generation;
} epnetwork_listener_status_t;
enum {
    EPNETWORK_READ = 1, EPNETWORK_ACCEPT = 1, EPNETWORK_WRITE = 2,
    EPNETWORK_HUP = 4, EPNETWORK_ERROR = 8, EPNETWORK_INVALID = 16,
    EPNETWORK_POLL_MAX = 5
};
typedef struct {
    const epnetwork_tcp_listener_t *listener;
    const epnetwork_tcp_t *stream;
    unsigned events, revents;
} epnetwork_tcp_pollfd_t;

/* FOLLOW can register offline. Check listener_status before publishing an address.
 * One poll set belongs to a single lease. A timeout of zero takes one snapshot. */
int epnetwork_tcp_listen(epnetwork_tcp_listener_t *listener, const epnetwork_lease_t *lease,
                         uint16_t port, unsigned backlog, epnetwork_endpoint_t *local);
int epnetwork_tcp_listener_status(const epnetwork_tcp_listener_t *listener,
                                  epnetwork_listener_status_t *status);
int epnetwork_tcp_accept(const epnetwork_tcp_listener_t *listener, epnetwork_tcp_t *tcp,
                         epnetwork_endpoint_t *peer);
int epnetwork_tcp_listener_close(epnetwork_tcp_listener_t *listener);
int epnetwork_tcp_poll(epnetwork_tcp_pollfd_t *fds, size_t count, int timeout_ms);
int epnetwork_tcp_addresses(const epnetwork_tcp_t *tcp, epnetwork_endpoint_t *local,
                            epnetwork_endpoint_t *peer);
