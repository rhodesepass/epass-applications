#include "epnetwork_tls.h"
#include <errno.h>
#include <limits.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <psa/crypto.h>
#include <stdlib.h>
#include <time.h>

#define DEFAULT_CA "/etc/ssl/certs/ca-certificates.crt"
struct epnetwork_tls_session {
    epnetwork_tcp_t tcp;
    mbedtls_ssl_config cfg;
    mbedtls_ssl_context ssl;
    mbedtls_ctr_drbg_context rng;
    mbedtls_entropy_context entropy;
    mbedtls_x509_crt ca, cert;
    mbedtls_pk_context key;
    unsigned timeout;
    bool (*cancelled)(void *);
    void *user;
    int error;
    bool eof;
};

static int send_bytes(void *ctx, const unsigned char *data, size_t len)
{
    int n = epnetwork_tcp_send(ctx, data, len);
    if (n == -EAGAIN) return MBEDTLS_ERR_SSL_WANT_WRITE;
    return n < 0 ? MBEDTLS_ERR_NET_SEND_FAILED : n;
}

static int read_bytes(void *ctx, unsigned char *data, size_t len)
{
    int n = epnetwork_tcp_recv(ctx, data, len);
    if (n == -EAGAIN) return MBEDTLS_ERR_SSL_WANT_READ;
    return n < 0 ? MBEDTLS_ERR_NET_RECV_FAILED : n;
}

void epnetwork_mbedtls_bind(mbedtls_ssl_context *ssl, epnetwork_tcp_t *tcp)
{
    mbedtls_ssl_set_bio(ssl, tcp, send_bytes, read_bytes, NULL);
}

static int64_t millis(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

enum action { HANDSHAKE, READ, WRITE, SHUTDOWN };

static int perform(epnetwork_tls_t *tls, enum action action, void *data, size_t len)
{
    struct epnetwork_tls_session *s = tls->session;
    if (s->error) return s->error;
    if (s->eof && action != SHUTDOWN) return action == READ ? 0 : -EPIPE;
    int64_t end = millis() + (action == SHUTDOWN ? 500 : s->timeout);
    for (;;) {
        if (s->cancelled && s->cancelled(s->user)) return s->error = -ECANCELED;
        if (millis() >= end) return s->error = -ETIMEDOUT;
        int n;
        switch (action) {
        case HANDSHAKE: n = mbedtls_ssl_handshake(&s->ssl); break;
        case READ: n = mbedtls_ssl_read(&s->ssl, data, len); break;
        case WRITE: n = mbedtls_ssl_write(&s->ssl, data, len); break;
        default: n = mbedtls_ssl_close_notify(&s->ssl); break;
        }
        if (!n && (action == READ || action == WRITE)) return s->error = -ECONNRESET;
        if (n >= 0) return n;
        if (action == READ && n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
            s->eof = true;
            return 0;
        }
        if (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
        if (n != MBEDTLS_ERR_SSL_WANT_READ && n != MBEDTLS_ERR_SSL_WANT_WRITE) {
            tls->tls_error = n;
            tls->verify_flags = mbedtls_ssl_get_verify_result(&s->ssl);
            return s->error = n == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED ? -EACCES : -EPROTO;
        }
        epnetwork_tcp_pollfd_t fd = {.stream=&s->tcp,
            .events=n == MBEDTLS_ERR_SSL_WANT_READ ? EPNETWORK_READ : EPNETWORK_WRITE};
        int rc = epnetwork_tcp_poll(&fd, 1, 50);
        if (rc < 0) return s->error = rc;
        if (fd.revents & (EPNETWORK_INVALID | EPNETWORK_ERROR)) return s->error = -ECONNRESET;
    }
}

static void destroy(epnetwork_tls_t *tls)
{
    struct epnetwork_tls_session *s = tls->session;
    mbedtls_ssl_free(&s->ssl);
    mbedtls_ssl_config_free(&s->cfg);
    mbedtls_x509_crt_free(&s->ca);
    mbedtls_x509_crt_free(&s->cert);
    mbedtls_pk_free(&s->key);
    mbedtls_ctr_drbg_free(&s->rng);
    mbedtls_entropy_free(&s->entropy);
    epnetwork_tcp_close(&s->tcp);
    free(s);
    tls->session = NULL;
}

static int configure(epnetwork_tls_t *tls, const char *host, const epnetwork_tls_config_t *opt)
{
    struct epnetwork_tls_session *s = tls->session;
    bool server = !host;
    if (server && !opt->cert_file) return -EINVAL;
    if (!!opt->cert_file != !!opt->key_file || (server && opt->require_client_cert && !opt->ca_file))
        return -EINVAL;
    bool verify = !server || opt->require_client_cert;
    if (verify && time(NULL) < 1704067200) return -ETIME;
    if (psa_crypto_init() != PSA_SUCCESS) return -EIO;
    int rc = mbedtls_ctr_drbg_seed(&s->rng, mbedtls_entropy_func, &s->entropy, NULL, 0);
    if (!rc) rc = mbedtls_ssl_config_defaults(&s->cfg, server ? MBEDTLS_SSL_IS_SERVER :
            MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc) { tls->tls_error = rc; return -EIO; }
    mbedtls_ssl_conf_rng(&s->cfg, mbedtls_ctr_drbg_random, &s->rng);
    if (verify) {
        rc = mbedtls_x509_crt_parse_file(&s->ca, opt->ca_file ? opt->ca_file : DEFAULT_CA);
        if (rc < 0 || !s->ca.raw.p) { tls->tls_error = rc; return -EKEYREJECTED; }
        mbedtls_ssl_conf_ca_chain(&s->cfg, &s->ca, NULL);
        mbedtls_ssl_conf_authmode(&s->cfg, MBEDTLS_SSL_VERIFY_REQUIRED);
    } else mbedtls_ssl_conf_authmode(&s->cfg, MBEDTLS_SSL_VERIFY_NONE);
    if (opt->cert_file) {
        rc = mbedtls_x509_crt_parse_file(&s->cert, opt->cert_file);
        if (!rc) rc = mbedtls_pk_parse_keyfile(&s->key, opt->key_file, NULL, mbedtls_ctr_drbg_random, &s->rng);
        if (!rc) rc = mbedtls_pk_check_pair(&s->cert.pk, &s->key, mbedtls_ctr_drbg_random, &s->rng);
        if (!rc) rc = mbedtls_ssl_conf_own_cert(&s->cfg, &s->cert, &s->key);
        if (rc) { tls->tls_error = rc; return -EKEYREJECTED; }
    }
    rc = mbedtls_ssl_setup(&s->ssl, &s->cfg);
    if (!rc && host) rc = mbedtls_ssl_set_hostname(&s->ssl, host);
    if (rc) { tls->tls_error = rc; return -EINVAL; }
    epnetwork_mbedtls_bind(&s->ssl, &s->tcp);
    rc = perform(tls, HANDSHAKE, NULL, 0);
    if (!rc && verify) {
        tls->verify_flags = mbedtls_ssl_get_verify_result(&s->ssl);
        if (tls->verify_flags) return -EACCES;
    }
    return rc;
}

static int start(epnetwork_tls_t *tls, epnetwork_tcp_t *tcp, const char *host,
                 const epnetwork_tls_config_t *opt)
{
    if (!tls || tls->session || !tcp || !tcp->id || !tcp->cookie) return -EINVAL;
    epnetwork_tls_config_t defaults = {0};
    if (!opt) opt = &defaults;
    struct epnetwork_tls_session *s = calloc(1, sizeof(*s));
    if (!s) { epnetwork_tcp_close(tcp); return -ENOMEM; }
    *tls = (epnetwork_tls_t){.session=s};
    s->tcp = *tcp;
    *tcp = (epnetwork_tcp_t){0};
    s->timeout = opt->timeout_ms ? opt->timeout_ms : 18000;
    s->cancelled = opt->cancelled;
    s->user = opt->user;
    mbedtls_ssl_init(&s->ssl);
    mbedtls_ssl_config_init(&s->cfg);
    mbedtls_entropy_init(&s->entropy);
    mbedtls_ctr_drbg_init(&s->rng);
    mbedtls_x509_crt_init(&s->ca);
    mbedtls_x509_crt_init(&s->cert);
    mbedtls_pk_init(&s->key);
    int rc = configure(tls, host, opt);
    if (rc) destroy(tls);
    return rc;
}

int epnetwork_tls_wrap(epnetwork_tls_t *tls, epnetwork_tcp_t *tcp, const char *host,
                       const epnetwork_tls_config_t *opt)
{
    if (!host || !*host) return -EINVAL;
    return start(tls, tcp, host, opt);
}

int epnetwork_tls_connect(epnetwork_tls_t *tls, const epnetwork_lease_t *lease,
                          const char *host, uint16_t port, const epnetwork_tls_config_t *opt)
{
    if (!tls || tls->session || !lease || !lease->cookie) return -EINVAL;
    if (opt && opt->cancelled && opt->cancelled(opt->user)) return -ECANCELED;
    epnetwork_tcp_t tcp = {0};
    int rc = epnetwork_tcp_open(&tcp, lease, host, port);
    return rc ? rc : epnetwork_tls_wrap(tls, &tcp, host, opt);
}

int epnetwork_tls_accept(epnetwork_tls_t *tls, epnetwork_tcp_t *tcp, const epnetwork_tls_config_t *opt)
{
    return start(tls, tcp, NULL, opt);
}

int epnetwork_tls_read(epnetwork_tls_t *tls, void *data, size_t len)
{
    if (!tls || !tls->session || (!data && len)) return -EINVAL;
    return len ? perform(tls, READ, data, len > INT_MAX ? INT_MAX : len) : 0;
}

int epnetwork_tls_write(epnetwork_tls_t *tls, const void *data, size_t len)
{
    if (!tls || !tls->session || (!data && len)) return -EINVAL;
    return len ? perform(tls, WRITE, (void *)data, len > INT_MAX ? INT_MAX : len) : 0;
}

int epnetwork_tls_close(epnetwork_tls_t *tls)
{
    if (!tls || !tls->session) return 0;
    int rc = tls->session->error ? 0 : perform(tls, SHUTDOWN, NULL, 0);
    destroy(tls);
    return rc;
}
