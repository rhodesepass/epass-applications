#include "epnetwork.h"
#include "broker.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#define BMC_SYSFS "/sys/class/power_supply/epass-bmc/"
#define NETWORK_REQUEST BMC_SYSFS "network_request"
enum { REPLY_SIZE = 3905, CHUNK_SIZE = 384 };

static int lock_network(void)
{
    int fd = open("/run/epnetwork.lock", O_CREAT | O_RDONLY | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -errno;
    if (flock(fd, LOCK_EX) == 0) return fd;
    int error = errno;
    close(fd);
    return -error;
}

static int send_command(const char *path, const char *command)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -errno;
    size_t length = strlen(command);
    ssize_t n = write(fd, command, length);
    int rc = n < 0 ? -errno : (size_t)n == length ? 0 : -EIO;
    close(fd);
    return rc;
}

static int exchange(const char *command, char reply[REPLY_SIZE])
{
    int rc = send_command(NETWORK_REQUEST, command);
    if (rc < 0) return rc;
    int fd = open(NETWORK_REQUEST, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -errno;
    ssize_t n = read(fd, reply, REPLY_SIZE - 1);
    rc = n < 0 ? -errno : 0;
    close(fd);
    if (rc < 0) return rc;
    if (n < 2 || reply[n - 1] != '\n') return -EPROTO;
    reply[n - 1] = 0;
    int error;
    if (sscanf(reply, "error %d", &error) == 1)
        return error > 0 && error <= 4095 ? -error : -EPROTO;
    return 0;
}

static int request(const char *command, char reply[REPLY_SIZE])
{
    int lock = lock_network();
    if (lock < 0) return lock;
    int rc = exchange(command, reply);
    close(lock);
    return rc;
}

int epn_request(const char *cmd, char reply[EPN_REPLY])
{
    return request(cmd, reply);
}

static int take_owner(void)
{
    int fd = open(EPNETWORK_OWNER, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -errno;
    if (!flock(fd, LOCK_EX | LOCK_NB)) return fd;
    int rc = errno == EWOULDBLOCK ? -EBUSY : -errno;
    close(fd);
    return rc;
}

int epnetwork_radio(void)
{
    char reply[REPLY_SIZE];
    unsigned flags;
    int rc = request("net-radio", reply);
    if (rc < 0) return rc;
    epnetwork_lease_t orphan = {0};
    if (sscanf(reply, "radio %u %32s", &flags, orphan.token) != 2 || flags > 31) return -EPROTO;
    /* A crashed process loses its flock. The token protects a newer session from this stale sample. */
    if (strlen(orphan.token) == 32 && (orphan.owner_fd = take_owner()) >= 0)
        epnetwork_release(&orphan);
    return (int)flags;
}

int epnetwork_flight(bool enable)
{
    char reply[REPLY_SIZE];
    int rc = request(enable ? "net-flight 1" : "net-flight 0", reply);
    return rc < 0 ? rc : strcmp(reply, "ok") ? -EPROTO : 0;
}

static int digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static bool decode(const char *hex, void *output, size_t size)
{
    uint8_t *out = output;
    if (strlen(hex) != size * 2) return false;
    for (size_t i = 0; i < size; ++i) {
        int hi = digit(hex[2 * i]), lo = digit(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)(hi * 16 + lo);
    }
    return true;
}

static bool decode_ssid(const char *hex, char ssid[33])
{
    if (!strcmp(hex, "-")) { ssid[0] = 0; return true; }
    size_t size = strlen(hex) / 2;
    if (!size || size > 32 || !decode(hex, ssid, size) || memchr(ssid, 0, size)) return false;
    ssid[size] = 0;
    return true;
}

int epn_raw_status(epnetwork_status_t *status)
{
    if (!status) return -EINVAL;
    char reply[REPLY_SIZE], ssid[65];
    unsigned mode, state;
    epnetwork_status_t value = {0};
    int rc = request("net-info", reply);
    if (rc < 0) return rc;
    if (sscanf(reply, "wifi %u %u %d %64s %63s %32s %16s %u", &mode, &state, &value.error,
               ssid, value.url, value.token, value.ap_password, &value.generation) < 7 ||
        mode > EPNETWORK_STA || state > EPNETWORK_FAILED || !decode_ssid(ssid, value.ssid))
        return -EPROTO;
    value.mode = mode;
    value.state = state;
    if (!strcmp(value.url, "-")) value.url[0] = 0;
    if (!strcmp(value.token, "-")) value.token[0] = 0;
    if (!strcmp(value.ap_password, "-")) value.ap_password[0] = 0;
    *status = value;
    return 0;
}

int epnetwork_display_status(epnetwork_status_t *status)
{
    return epn_raw_status(status);
}

void epn_public_status(epnetwork_status_t *status)
{
    memset(status->token, 0, sizeof(status->token));
    if (status->state == EPNETWORK_READY)
        snprintf(status->token, sizeof(status->token), "link-%08x", status->generation);
    memset(status->ap_password, 0, sizeof(status->ap_password));
}

int epnetwork_status(epnetwork_status_t *status)
{
    int rc = epn_raw_status(status);
#ifdef EPNETWORK_USE_BROKER
    if (!rc) epn_public_status(status);
#endif
    return rc;
}

int epnetwork_scan(epnetwork_ap_t *aps, size_t capacity)
{
    if (!aps || !capacity) return -EINVAL;
    char reply[REPLY_SIZE], *next;
    int rc = request("net-scan", reply);
    if (rc < 0) return rc;
    char *line = strtok_r(reply, "\n", &next);
    if (!line || strcmp(line, "scan")) return -EPROTO;
    size_t count = 0;
    while (count < capacity && (line = strtok_r(NULL, "\n", &next))) {
        epnetwork_ap_t value;
        char name[65];
        unsigned secured;
        if (sscanf(line, "%d %u %64s", &value.rssi, &secured, name) != 3 ||
            secured > 1 || !decode_ssid(name, value.ssid)) return -EPROTO;
        value.secured = secured;
        bool duplicate = false;
        for (size_t i = 0; i < count; ++i)
            if (aps[i].secured == value.secured && !strcmp(aps[i].ssid, value.ssid)) duplicate = true;
        if (!duplicate) aps[count++] = value;
    }
    return (int)count;
}

static void encode(const char *input, char *output)
{
    const char digits[] = "0123456789abcdef";
    for (; *input; ++input) {
        unsigned char byte = *input;
        *output++ = digits[byte >> 4];
        *output++ = digits[byte & 15];
    }
    *output = 0;
}

#ifndef EPNETWORK_PROFILE
#define EPNETWORK_PROFILE "/root/.epass/wifi.conf"
#endif

static int profile(char command[201], char ssid[33])
{
    int fd = open(EPNETWORK_PROFILE, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -errno;
    ssize_t n = read(fd, command, 200);
    int error = errno;
    close(fd);
    if (n < 0) return -error;
    command[n] = 0;
    char name[65], secret[127], extra;
    if (sscanf(command, "net-sta %64s %126s %c", name, secret, &extra) != 2 ||
        !decode_ssid(name, ssid) || !*ssid) return -EINVAL;
    return 0;
}

int epnetwork_saved_name(char ssid[33])
{
    char command[201];
    return profile(command, ssid);
}

int epnetwork_forget(void)
{
#ifdef EPNETWORK_USE_BROKER
    if (epnetwork_get_keep() > 0) {
        int rc = epnetwork_set_keep(false);
        if (rc) return rc;
    }
#endif
    return unlink(EPNETWORK_PROFILE) && errno != ENOENT ? -errno : 0;
}

int epnetwork_release(epnetwork_lease_t *lease)
{
#ifdef EPNETWORK_USE_BROKER
    if (lease && lease->cookie) return epn_return(lease);
#endif
    if (!lease || !lease->token[0]) return 0;
    char command[48], reply[REPLY_SIZE];
    snprintf(command, sizeof(command), "net-drop %s", lease->token);
    int rc = request(command, reply);
    close(lease->owner_fd);
    memset(lease, 0, sizeof(*lease));
    return rc < 0 ? rc : strcmp(reply, "ok") ? -EPROTO : 0;
}

static int begin(epnetwork_lease_t *lease, const char *command)
{
    char reply[REPLY_SIZE];
    int owner = take_owner();
    if (owner < 0) return owner;
    int rc = request(command, reply);
    if (rc < 0 || sscanf(reply, "lease %32s", lease->token) != 1 || strlen(lease->token) != 32) {
        close(owner);
        lease->token[0] = 0;
        return rc < 0 ? rc : -EPROTO;
    }
    lease->owner_fd = owner;
    return 0;
}

int epn_begin(epnetwork_lease_t *lease, epnetwork_mode_t mode)
{
    if (mode == EPNETWORK_AP) return begin(lease, "net-ap");
    if (mode != EPNETWORK_STA) return -EINVAL;
    char command[201], name[33];
    int rc = profile(command, name);
    return rc < 0 ? rc : begin(lease, command);
}

static int acquire(epnetwork_lease_t *lease, const char *command, epnetwork_status_t *status)
{
    int rc = begin(lease, command);
    if (rc) return rc;
    for (int i = 0; i < 100; ++i) {
        rc = epn_raw_status(status);
        if (rc < 0) break;
        if (status->state == EPNETWORK_READY) {
            if (!strcmp(status->token, lease->token)) return 0;
            rc = -ESTALE;
            break;
        }
        if (status->state != EPNETWORK_CONNECTING) { rc = -ENETUNREACH; break; }
        rc = -ETIMEDOUT;
        nanosleep(&(struct timespec){.tv_nsec = 200000000}, NULL);
    }
    epnetwork_release(lease);
    return rc;
}

int epnetwork_acquire(epnetwork_lease_t *lease, epnetwork_mode_t mode, epnetwork_status_t *status)
{
    if (!lease || !status || lease->token[0]) return -EINVAL;
#ifdef EPNETWORK_USE_BROKER
    return epn_borrow(lease, mode, status);
#else
    return epnetwork_acquire_exclusive(lease, mode, status);
#endif
}

int epnetwork_acquire_exclusive(epnetwork_lease_t *lease, epnetwork_mode_t mode, epnetwork_status_t *status)
{
    if (!lease || !status || lease->token[0]) return -EINVAL;
    if (mode == EPNETWORK_AP) return acquire(lease, "net-ap", status);
    if (mode != EPNETWORK_STA) return -EINVAL;
    char command[201], ssid[33];
    int rc = profile(command, ssid);
    return rc < 0 ? rc : acquire(lease, command, status);
}

int epnetwork_trial(const char *ssid, const char *password)
{
    if (!ssid || !*ssid || strlen(ssid) > 32 || !password) return -EINVAL;
    size_t size = strlen(password);
    if (size && (size < 8 || size > 63)) return -EINVAL;
    char name[65], secret[127] = "-", command[201];
    encode(ssid, name);
    if (size) encode(password, secret);
    snprintf(command, sizeof(command), "net-sta %s %s", name, secret);
    epnetwork_lease_t lease = {0};
    epnetwork_status_t status;
    int rc = acquire(&lease, command, &status);
    if (rc < 0) return rc;
    rc = epnetwork_release(&lease);
    if (rc < 0) return rc;
    char temp[] = EPNETWORK_PROFILE ".XXXXXX";
    int fd = mkstemp(temp);
    if (fd < 0) return -errno;
    size = strlen(command);
    if (write(fd, command, size) != (ssize_t)size || fsync(fd)) rc = -EIO;
    if (close(fd)) rc = -EIO;
    if (!rc && rename(temp, EPNETWORK_PROFILE)) rc = -errno;
    if (rc) unlink(temp);
    return rc;
}

static void escape_wifi(const char *value, char *escaped)
{
    for (; *value; ++value) {
        if (strchr("\\;,:\"", *value)) *escaped++ = '\\';
        *escaped++ = *value;
    }
    *escaped = 0;
}

int epnetwork_wifi_qr(const epnetwork_status_t *status, char *qr, size_t capacity)
{
    if (!status || !qr || !capacity || status->mode != EPNETWORK_AP ||
        status->state != EPNETWORK_READY || !status->ssid[0] || !status->ap_password[0] ||
        !memchr(status->ssid, 0, sizeof(status->ssid)) ||
        !memchr(status->ap_password, 0, sizeof(status->ap_password))) return -EINVAL;
    char name[65], password[33];
    escape_wifi(status->ssid, name);
    escape_wifi(status->ap_password, password);
    int length = snprintf(qr, capacity, "WIFI:T:WPA;S:%s;P:%s;;", name, password);
    return length >= 0 && (size_t)length < capacity ? length : -ENOSPC;
}

static bool append_query(char **out, size_t *space, const char *key, const char *value)
{
    static const char digits[] = "0123456789ABCDEF";
    size_t n = strlen(key);
    if (n >= *space) return false;
    memcpy(*out, key, n);
    *out += n;
    *space -= n;
    for (const unsigned char *p = (const unsigned char *)value; *p; ++p) {
        unsigned char c = *p;
        bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                          (c >= '0' && c <= '9') || strchr("-._~", c);
        n = unreserved ? 1 : 3;
        if (n >= *space) return false;
        if (unreserved) *(*out)++ = c;
        else {
            *(*out)++ = '%';
            *(*out)++ = digits[c >> 4];
            *(*out)++ = digits[c & 15];
        }
        *space -= n;
    }
    **out = 0;
    return true;
}

int epnetwork_pair_qr(char *qr, size_t capacity)
{
    static const char prefix[] = "https://epnext.iccmc.cc/pair#v=1";
    if (!qr || !capacity) return -EINVAL;
    *qr = 0;
    if (capacity < EPNETWORK_PAIR_QR_MAX) return -ENOSPC;
    char reply[REPLY_SIZE], mode[4], id[65], url[24], ticket[23], hex_name[65], name[33], psk[17];
    int rc = request("net-pair", reply);
    /* ENETDOWN and EADDRNOTAVAIL have different values in the C3's Newlib. */
    enum { BMC_ENETDOWN = 115, BMC_EADDRNOTAVAIL = 125 };
    if (rc == -BMC_ENETDOWN) return -ENETDOWN;
    if (rc == -BMC_EADDRNOTAVAIL) return -EADDRNOTAVAIL;
    if (rc < 0) return rc;
    if (sscanf(reply, "pair %3s %64s %23s %22s %64s %16s", mode, id, url, ticket, hex_name, psk) != 6 ||
        strlen(ticket) != 22 || !decode_ssid(hex_name, name)) return -EPROTO;
    bool ap = !strcmp(mode, "ap");
    if ((ap && (!*name || strlen(psk) < 8)) || (!ap && (strcmp(mode, "sta") || strcmp(psk, "-"))))
        return -EPROTO;

    memcpy(qr, prefix, sizeof(prefix));
    char *out = qr + sizeof(prefix) - 1;
    size_t space = capacity - (sizeof(prefix) - 1);
    if (!append_query(&out, &space, "&mode=", mode) || !append_query(&out, &space, "&id=", id) ||
        !append_query(&out, &space, "&url=", url) || !append_query(&out, &space, "&ticket=", ticket) ||
        (*name && !append_query(&out, &space, "&ssid=", name)) ||
        (ap && !append_query(&out, &space, "&psk=", psk))) {
        *qr = 0;
        return -ENOSPC;
    }
    return (int)(out - qr);
}

int epnetwork_http_get(const char *url, epnetwork_http_response_t *response)
{
    if (!url || !response || strncmp(url, "http://", 7) || strlen(url) > 192 ||
        strpbrk(url, " \t\r\n")) return -EINVAL;
    int lock = lock_network();
    if (lock < 0) return lock;
    memset(response, 0, sizeof(*response));
    char command[201], reply[REPLY_SIZE];
    snprintf(command, sizeof(command), "net-get %s", url);
    int rc = exchange(command, reply);
    if (rc < 0) goto done;
    for (unsigned attempt = 0; attempt < 90; ++attempt) {
        rc = exchange("net-result", reply);
        if (rc != -EAGAIN) break;
        nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
    }
    if (rc == -EAGAIN) rc = -ETIMEDOUT;
    if (rc < 0) goto release;
    unsigned truncated;
    if (sscanf(reply, "http %d %zu %u", &response->status, &response->length, &truncated) != 3 ||
        response->status < 100 || response->status > 599 ||
        response->length > sizeof(response->body) || truncated > 1) {
        rc = -EPROTO;
        goto release;
    }
    response->truncated = truncated;
    for (size_t offset = 0; offset < response->length; offset += CHUNK_SIZE) {
        size_t count = response->length - offset;
        if (count > CHUNK_SIZE) count = CHUNK_SIZE;
        snprintf(command, sizeof(command), "net-read %zu", offset);
        rc = exchange(command, reply);
        if (rc < 0) goto release;
        if (!decode(reply, response->body + offset, count)) { rc = -EPROTO; goto release; }
    }
release:
    exchange("net-release", reply);
done:
    close(lock);
    if (rc < 0) memset(response, 0, sizeof(*response));
    return rc;
}

static int tcp_request(epnetwork_tcp_t *tcp, const char *op, char *reply)
{
    if (!tcp || !tcp->id) return -ENOTCONN;
    char command[201];
    int n = snprintf(command, sizeof(command), "net-tcp %08x %s", tcp->id, op);
    if (n < 0 || n >= (int)sizeof(command)) return -EINVAL;
    int rc = request(command, reply);
    if (rc < 0) return rc;
    return !strcmp(reply, "wait") ? -EAGAIN : 0;
}

int epnetwork_tcp_keepalive(epnetwork_tcp_t *tcp)
{
#ifdef EPNETWORK_USE_BROKER
    if (tcp && tcp->cookie) return epn_transfer(tcp, TCP_READY, NULL, 0);
#endif
    char reply[REPLY_SIZE];
    int rc = tcp_request(tcp, "status", reply);
    if (rc == -ETIMEDOUT || rc == -EIO) rc = tcp_request(tcp, "status", reply);
    return rc < 0 ? rc : strcmp(reply, "ok") ? -EPROTO : 0;
}

int epnetwork_tcp_close(epnetwork_tcp_t *tcp)
{
    if (!tcp || !tcp->id) return 0;
#ifdef EPNETWORK_USE_BROKER
    if (tcp->cookie) {
        int rc = epn_transfer(tcp, TCP_CLOSE, NULL, 0);
        *tcp = (epnetwork_tcp_t){0};
        return rc;
    }
#endif
    char reply[REPLY_SIZE];
    int rc = tcp_request(tcp, "close", reply);
    if (rc == -ETIMEDOUT || rc == -EIO) {
        rc = tcp_request(tcp, "close", reply);
        if (rc == -ENOENT) { tcp->id = 0; return 0; }
    }
    tcp->id = 0;
    return rc < 0 ? rc : strcmp(reply, "ok") ? -EPROTO : 0;
}

int epnetwork_tcp_open(epnetwork_tcp_t *tcp, const epnetwork_lease_t *lease,
                       const char *host, uint16_t port)
{
    if (!tcp || tcp->id || !lease || !port ||
        !host || !*host || strlen(host) > 144 ||
        strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != strlen(host))
        return -EINVAL;
#ifdef EPNETWORK_USE_BROKER
    if (lease->cookie) return epn_open(tcp, lease, host, port);
#endif
    if (strlen(lease->token) != 32) return -EINVAL;
    char command[201], reply[REPLY_SIZE];
    snprintf(command, sizeof(command), "net-tcp open %s %u %s", lease->token, port, host);
    int rc = request(command, reply);
    if (rc < 0) return rc;
    if (sscanf(reply, "tcp %8x", &tcp->id) != 1 || !tcp->id) return -EPROTO;
    for (int i = 0; i < 150; ++i) {
        rc = tcp_request(tcp, "status", reply);
        if (rc != -EAGAIN) break;
        nanosleep(&(struct timespec){.tv_nsec = 50000000}, NULL);
    }
    if (!rc && !strcmp(reply, "ok")) return 0;
    epnetwork_tcp_close(tcp);
    return rc == -EAGAIN ? -ETIMEDOUT : rc < 0 ? rc : -EPROTO;
}

int epnetwork_tcp_send(epnetwork_tcp_t *tcp, const void *buf, size_t length)
{
    if (!length) return 0;
    if (!buf) return -EINVAL;
    const uint8_t *p = buf;
    const char digits[] = "0123456789abcdef";
    char op[174] = "send ", reply[REPLY_SIZE];
    if (length > 84) length = 84;
#ifdef EPNETWORK_USE_BROKER
    if (tcp && tcp->cookie) return epn_transfer(tcp, TCP_SEND, (void *)buf, length);
#endif
    for (size_t i = 0; i < length; ++i) {
        op[5+2*i] = digits[p[i] >> 4];
        op[6+2*i] = digits[p[i] & 15];
    }
    int rc = tcp_request(tcp, op, reply);
    if (rc < 0) return rc;
    unsigned n;
    return sscanf(reply, "sent %u", &n) == 1 && n && n <= length ? (int)n : -EPROTO;
}

int epnetwork_tcp_recv(epnetwork_tcp_t *tcp, void *buf, size_t length)
{
    if (!length) return 0;
    if (!buf) return -EINVAL;
    if (length > 1920) length = 1920;
#ifdef EPNETWORK_USE_BROKER
    if (tcp && tcp->cookie) return epn_transfer(tcp, TCP_RECV, buf, length);
#endif
    char op[24], reply[REPLY_SIZE];
    snprintf(op, sizeof(op), "pull %zu", length);
    int rc = tcp_request(tcp, op, reply);
    if (rc < 0) return rc;
    if (!strcmp(reply, "eof")) return 0;
    if (strncmp(reply, "data ", 5)) return -EPROTO;
    size_t n = strlen(reply + 5) / 2;
    return n && n <= length && decode(reply + 5, buf, n) ? (int)n : -EPROTO;
}
