#pragma once
#include "epnetwork_tls.h"

typedef struct { const char *name, *value; } epnetwork_http_header_t;
typedef int (*epnetwork_http_sink_t)(const void *data, size_t length, void *user);
typedef struct {
    const char *url;
    const char *method;
    const epnetwork_http_header_t *headers;
    size_t header_count;
    const void *body;
    size_t body_size;
    size_t max_bytes;
    unsigned redirects;
    epnetwork_tls_config_t tls;
    epnetwork_http_sink_t sink;
    void *user;
} epnetwork_http_request_t;

typedef struct {
    int status;
    size_t bytes, content_length;
    bool has_length;
    char content_type[128];
    int tls_error;
    uint32_t verify_flags;
} epnetwork_http_result_t;

/* Returns 0 for a complete HTTP response. Check status separately.
 * Only GET and HEAD follow redirects. A zero max_bytes defaults to 4 MiB.
 * On error the sink may already have received a prefix. */
int epnetwork_http_request(const epnetwork_lease_t *lease, const epnetwork_http_request_t *req,
                           epnetwork_http_result_t *result);
