#pragma once
#include "epnetwork.h"

struct mbedtls_ssl_context;
void epnetwork_mbedtls_bind(struct mbedtls_ssl_context *ssl, epnetwork_tcp_t *tcp);

typedef struct {
    const char *ca_file;
    const char *cert_file;
    const char *key_file;
    bool require_client_cert;
    unsigned timeout_ms;
    bool (*cancelled)(void *);
    void *user;
} epnetwork_tls_config_t;

typedef struct {
    struct epnetwork_tls_session *session;
    int tls_error;
    uint32_t verify_flags;
} epnetwork_tls_t;

/* Worker-thread calls. A valid wrap/accept consumes the TCP stream even on handshake failure.
 * Read returns 0 only for a clean TLS shutdown or a zero-length request. */
int epnetwork_tls_connect(epnetwork_tls_t *tls, const epnetwork_lease_t *lease,
                          const char *host, uint16_t port, const epnetwork_tls_config_t *config);
int epnetwork_tls_wrap(epnetwork_tls_t *tls, epnetwork_tcp_t *tcp,
                       const char *host, const epnetwork_tls_config_t *config);
int epnetwork_tls_accept(epnetwork_tls_t *tls, epnetwork_tcp_t *tcp,
                         const epnetwork_tls_config_t *config);
int epnetwork_tls_read(epnetwork_tls_t *tls, void *data, size_t len);
int epnetwork_tls_write(epnetwork_tls_t *tls, const void *data, size_t len);
int epnetwork_tls_close(epnetwork_tls_t *tls);
