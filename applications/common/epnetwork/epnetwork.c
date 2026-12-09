#include "epnetwork.h"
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
enum { REPLY_SIZE = 1025, CHUNK_SIZE = 384 };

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

static int control(const char *command)
{
    int lock = lock_network();
    if (lock < 0) return lock;
    int rc = send_command(BMC_SYSFS "bmc_control", command);
    close(lock);
    return rc;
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

int epnetwork_status(epnetwork_status_t *status)
{
    if (!status) return -EINVAL;
    char reply[REPLY_SIZE], ssid[65];
    unsigned mode, state;
    epnetwork_status_t value = {0};
    int rc = request("net-info", reply);
    if (rc < 0) return rc;
    if (sscanf(reply, "wifi %u %u %d %64s %63s %32s %16s", &mode, &state, &value.error,
               ssid, value.url, value.token, value.ap_password) != 7 ||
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

int epnetwork_start_ap(void) { return control("wifi-ap"); }
int epnetwork_stop(void) { return control("wifi-stop"); }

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

int epnetwork_join(const char *ssid, const char *password)
{
    if (!ssid || !*ssid || strlen(ssid) > 32 || !password) return -EINVAL;
    size_t size = strlen(password);
    if (size && (size < 8 || size > 63)) return -EINVAL;
    char name[65], secret[127] = "-", command[201];
    encode(ssid, name);
    if (size) encode(password, secret);
    snprintf(command, sizeof(command), "wifi-sta %s %s", name, secret);
    return control(command);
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
    static const char prefix[] = "https://epm.iccmc.cc/pair#v=1";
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
