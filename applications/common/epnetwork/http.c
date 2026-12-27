#include "epnetwork_http.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

enum { URL_SIZE = 2048, MAX_LINE = 4096, MAX_HEADERS = 32768 };
struct url {
    char host[145], authority[152], path[URL_SIZE];
    uint16_t port;
    bool secure;
};

struct connection {
    epnetwork_tls_t tls;
    epnetwork_tcp_t tcp;
    const epnetwork_http_request_t *req;
    epnetwork_http_result_t *result;
    char buf[1920], line[MAX_LINE], location[URL_SIZE];
    size_t at, end, limit;
    unsigned header_bytes;
    bool chunked;
};

static bool valid_field(const char *text, bool token)
{
    if (!text || (token && !*text)) return false;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (token) {
            if (!isalnum(*p) && !strchr("!#$%&'*+-.^_|~\x60", *p)) return false;
        } else if (*p < 32 || *p == 127) return false;
    }
    return true;
}

static int parse_url(const char *text, struct url *u)
{
    if (!text || !valid_field(text,false) || strpbrk(text," #\\") || strlen(text)>=URL_SIZE)
        return -EINVAL;
    if (!strncasecmp(text,"https://",8)) u->secure = true;
    else if (!strncasecmp(text,"http://",7)) u->secure = false;
    else return -EINVAL;
    text += u->secure ? 8 : 7;
    size_t n = strcspn(text,"/?");
    if (!n || n >= sizeof(u->authority)) return -EINVAL;
    memcpy(u->authority,text,n);
    u->authority[n] = 0;
    const char *port = strchr(u->authority, ':');
    size_t len = port ? (size_t)(port-u->authority) : n;
    if (!len || len >= sizeof(u->host) ||
        strspn(u->authority,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != len)
        return -EINVAL;
    memcpy(u->host,text,len);
    u->host[len] = 0;
    u->port = u->secure ? 443 : 80;
    if (port) {
        ++port;
        if (!*port || strlen(port)>5 || strspn(port,"0123456789") != strlen(port)) return -EINVAL;
        unsigned long value = strtoul(port,NULL,10);
        if (!value || value>65535) return -EINVAL;
        u->port = value;
    }
    snprintf(u->path,sizeof(u->path),"%s%s",text[n]=='/' ? "" : "/",text+n);
    return 0;
}

static int64_t millis(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (int64_t)t.tv_sec*1000+t.tv_nsec/1000000;
}

static int transfer(struct connection *c, bool sending, void *buf, size_t size)
{
    const epnetwork_tls_config_t *opt = &c->req->tls;
    if (c->tls.session)
        return sending ? epnetwork_tls_write(&c->tls,buf,size) : epnetwork_tls_read(&c->tls,buf,size);
    int64_t until = millis() + (opt->timeout_ms ? opt->timeout_ms : 18000);
    for (;;) {
        if (opt->cancelled && opt->cancelled(opt->user)) return -ECANCELED;
        int rc = sending ? epnetwork_tcp_send(&c->tcp,buf,size) : epnetwork_tcp_recv(&c->tcp,buf,size);
        if (rc != -EAGAIN) return rc;
        if (millis() >= until) return -ETIMEDOUT;
        epnetwork_tcp_pollfd_t fd = {.stream=&c->tcp,.events=sending ? EPNETWORK_WRITE : EPNETWORK_READ};
        rc = epnetwork_tcp_poll(&fd,1,50);
        if (rc<0) return rc;
        if (fd.revents & (EPNETWORK_ERROR | EPNETWORK_INVALID)) return -ECONNRESET;
    }
}

static int send_all(struct connection *c, const void *data, size_t len)
{
    const unsigned char *p = data;
    while (len) {
        int n = transfer(c,true,(void *)p,len);
        if (n<=0) return n ? n : -EPIPE;
        len -= n;
        p += n;
    }
    return 0;
}

static int send_request(struct connection *c, const struct url *url, const char *method, bool include)
{
    const epnetwork_http_request_t *r = c->req;
    int n = snprintf(c->line,sizeof(c->line),
        "%s %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nAccept-Encoding: identity\r\n",
        method,url->path,url->authority);
    if (n<0 || n>=MAX_LINE) return -E2BIG;
    for (size_t i=0;include && i<r->header_count;++i) {
        const char *name = r->headers[i].name, *value = r->headers[i].value;
        if (!valid_field(name,true) || !valid_field(value,false) || !strcasecmp(name,"host") ||
            !strcasecmp(name,"connection") || !strcasecmp(name,"content-length") ||
            !strcasecmp(name,"transfer-encoding") || !strcasecmp(name,"accept-encoding"))
            return -EINVAL;
        int m = snprintf(c->line+n,MAX_LINE-n,"%s: %s\r\n",name,value);
        if (m<0 || m>=MAX_LINE-n) return -E2BIG;
        n += m;
    }
    if (r->body_size || !strcmp(method,"POST") || !strcmp(method,"PUT")) {
        int m = snprintf(c->line+n,MAX_LINE-n,"Content-Length: %zu\r\n",r->body_size);
        if (m<0 || m>=MAX_LINE-n) return -E2BIG;
        n += m;
    }
    if (MAX_LINE-n<2) return -E2BIG;
    memcpy(c->line+n,"\r\n",2);
    int rc = send_all(c,c->line,n+2);
    return rc ? rc : send_all(c,r->body,r->body_size);
}

static int fill(struct connection *c)
{
    if (c->at<c->end) return 1;
    int n = transfer(c,false,c->buf,sizeof(c->buf));
    if (n <= 0) return n;
    c->at = 0;
    c->end = n;
    return 1;
}

static int line(struct connection *c)
{
    size_t pos = 0;
    while (pos < MAX_LINE-1) {
        int rc = fill(c);
        if (rc<=0) return rc ? rc : -EPROTO;
        char v = c->buf[c->at++];
        if (v == '\n') {
            if (!pos || c->line[pos-1]!='\r') return -EPROTO;
            c->line[pos-1] = 0;
            return 0;
        }
        if (!v || (pos && c->line[pos-1]=='\r')) return -EPROTO;
        c->line[pos++] = v;
    }
    return -E2BIG;
}

static int header_line(struct connection *c)
{
    int rc = line(c);
    if (rc) return rc;
    c->header_bytes += strlen(c->line) + 2;
    return c->header_bytes > MAX_HEADERS ? -E2BIG : 0;
}

static int parse_headers(struct connection *c)
{
    epnetwork_http_result_t *r = c->result;
    int rc = header_line(c);
    if (rc) return rc;
    if ((strncmp(c->line,"HTTP/1.0 ",9) && strncmp(c->line,"HTTP/1.1 ",9)) ||
        strspn(c->line+9,"0123456789") != 3 || (c->line[12] && c->line[12]!=' '))
        return -EPROTO;
    r->status = atoi(c->line+9);
    if (r->status<100 || r->status>599 || r->status==101) return -EPROTO;
    while (!(rc = header_line(c)) && c->line[0]) {
        char *p = strchr(c->line,':');
        if (!p) return -EPROTO;
        *p++ = 0;
        if (!valid_field(c->line,true)) return -EPROTO;
        p += strspn(p," \t");
        size_t n = strlen(p);
        while (n && (p[n-1]==' ' || p[n-1]=='\t')) p[--n] = 0;
        if (!strcasecmp(c->line,"content-length")) {
            if (!*p || strspn(p,"0123456789") != n || r->has_length || c->chunked) return -EPROTO;
            errno = 0;
            unsigned long long len = strtoull(p,NULL,10);
            if (errno || len>SIZE_MAX) return -EOVERFLOW;
            r->has_length = true;
            r->content_length = len;
        } else if (!strcasecmp(c->line,"transfer-encoding")) {
            if (strcasecmp(p,"chunked") || r->has_length || c->chunked) return -EPROTO;
            c->chunked = true;
        } else if (!strcasecmp(c->line,"location")) {
            if (n >= sizeof(c->location) || c->location[0]) return -EPROTO;
            memcpy(c->location,p,n+1);
        } else if (!strcasecmp(c->line,"content-type")) {
            snprintf(r->content_type,sizeof(r->content_type),"%.*s",(int)sizeof(r->content_type)-1,p);
        }
    }
    return rc;
}

static int body(struct connection *c, size_t count, bool to_eof)
{
    if (!to_eof && count > c->limit - c->result->bytes) return -EFBIG;
    while (to_eof || count) {
        int rc = fill(c);
        if (rc<=0) return rc || to_eof ? rc : -EPROTO;
        size_t n = c->end-c->at;
        if (!to_eof && n>count) n = count;
        if (n > c->limit-c->result->bytes) return -EFBIG;
        if (c->req->sink) {
            rc = c->req->sink(c->buf+c->at,n,c->req->user);
            if (rc) return rc < 0 ? rc : -ECANCELED;
        }
        c->result->bytes += n;
        c->at += n;
        if (!to_eof) count -= n;
    }
    return 0;
}

static int read_body(struct connection *c)
{
    epnetwork_http_result_t *r = c->result;
    if (!c->chunked) return body(c,r->content_length,!r->has_length);
    for (;;) {
        int rc = line(c);
        if (rc) return rc;
        char *end;
        if (!isxdigit((unsigned char)*c->line)) return -EPROTO;
        errno = 0;
        unsigned long long size = strtoull(c->line,&end,16);
        if (errno || size>SIZE_MAX || (*end && *end!=';')) return -EPROTO;
        if (!size) {
            do rc = header_line(c); while (!rc && *c->line);
            return rc;
        }
        rc = body(c,size,false);
        if (!rc) rc = line(c);
        if (rc || *c->line) return rc ? rc : -EPROTO;
    }
}

static int redirect(struct url *u, const char *location, bool *include)
{
    char next[URL_SIZE];
    const char *scheme = u->secure ? "https" : "http";
    int len;
    if (!strncmp(location,"//",2))
        len = snprintf(next,sizeof(next),"%s:%s",scheme,location);
    else if (location[0]=='/')
        len = snprintf(next,sizeof(next),"%s://%s%s",scheme,u->authority,location);
    else if (!strncasecmp(location,"http://",7) || !strncasecmp(location,"https://",8))
        len = snprintf(next,sizeof(next),"%s",location);
    else {
        if (strchr(location,':')) return -EINVAL;
        u->path[strcspn(u->path,"?")] = 0;
        if (*location!='?') strrchr(u->path,'/')[1] = 0;
        len = snprintf(next,sizeof(next),"%s://%s%s%s",scheme,u->authority,u->path,location);
    }
    if (len<0 || (size_t)len>=sizeof(next)) return -E2BIG;
    struct url parsed;
    int rc = parse_url(next,&parsed);
    if (rc) return rc;
    if (u->secure && !parsed.secure) return -EPERM;
    if (u->secure!=parsed.secure || u->port!=parsed.port || strcasecmp(u->host,parsed.host)) *include = false;
    *u = parsed;
    return 0;
}

int epnetwork_http_request(const epnetwork_lease_t *lease, const epnetwork_http_request_t *req,
                           epnetwork_http_result_t *result)
{
    if (!lease || !lease->cookie || !req || !result || (!req->body && req->body_size) ||
        (!req->headers && req->header_count) || req->redirects>10) return -EINVAL;
    *result = (epnetwork_http_result_t){0};
    const char *method = req->method ? req->method : "GET";
    if (!valid_field(method,true)) return -EINVAL;
    struct url u;
    int rc = parse_url(req->url,&u);
    if (rc) return rc;
    struct connection *c = calloc(1,sizeof(*c));
    if (!c) return -ENOMEM;
    c->req = req;
    c->result = result;
    c->limit = req->max_bytes ? req->max_bytes : 4*1024*1024;
    bool include = true;
    for (unsigned step=0;; ++step) {
        *result = (epnetwork_http_result_t){0};
        c->at = c->end = c->header_bytes = 0;
        c->tls = (epnetwork_tls_t){0};
        if (req->tls.cancelled && req->tls.cancelled(req->tls.user)) { rc=-ECANCELED; break; }
        if (!include && req->tls.cert_file) { rc=-EPERM; break; }
        rc = u.secure ? epnetwork_tls_connect(&c->tls,lease,u.host,u.port,&req->tls) :
                        epnetwork_tcp_open(&c->tcp,lease,u.host,u.port);
        if (!rc) rc = send_request(c,&u,method,include);
        while (!rc) {
            c->chunked = false;
            c->location[0] = 0;
            *result = (epnetwork_http_result_t){0};
            rc = parse_headers(c);
            if (result->status>=200) break;
        }
        int code = result->status;
        bool follow = !rc && req->redirects && !req->body_size && c->location[0] &&
                      (!strcmp(method,"GET") || !strcmp(method,"HEAD")) &&
                      (code==301 || code==302 || code==303 || code==307 || code==308);
        if (!rc && !follow && strcmp(method,"HEAD") && code!=204 && code!=304 && code!=205)
            rc = read_body(c);
        result->tls_error = c->tls.tls_error;
        result->verify_flags = c->tls.verify_flags;
        epnetwork_tls_close(&c->tls);
        epnetwork_tcp_close(&c->tcp);
        if (rc || !follow) break;
        if (step>=req->redirects) { rc=-ELOOP; break; }
        rc = redirect(&u,c->location,&include);
        if (rc) break;
    }
    free(c);
    return rc;
}
