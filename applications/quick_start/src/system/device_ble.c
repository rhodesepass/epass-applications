#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "device_ble.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#define BMC_BLE_SYSFS "/sys/class/power_supply/epass-bmc/ble_request"
#define BMC_BLE_LOCK  "/run/epble.lock"

static const char *skip_ws(const char *p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    return p;
}

static const char *parse_json_str(const char *p, char *out, size_t cap)
{
    if (!p || *p != '"') return NULL;
    ++p;
    size_t i = 0;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\') {
            if (!*p) return NULL;
            char esc = *p++;
            if (esc == '"' || esc == '\\' || esc == '/') c = esc;
            else if (esc == 'u' && p[0] && p[1] && p[2] && p[3]) {
                p += 4;
                continue;
            } else {
                continue;
            }
        }
        if (out && i + 1 < cap) out[i++] = c;
    }
    if (*p != '"') {
        if (out && cap) out[0] = '\0';
        return NULL;
    }
    if (out && cap) out[i] = '\0';
    return p + 1;
}

static const char *skip_json_value(const char *p)
{
    p = skip_ws(p);
    if (!p || !*p) return NULL;
    if (*p == '"') return parse_json_str(p, NULL, 0);
    if (*p == '{' || *p == '[') {
        char open_c = *p, close_c = (*p == '{') ? '}' : ']';
        int depth = 1;
        ++p;
        while (*p && depth > 0) {
            if (*p == '"') {
                p = parse_json_str(p, NULL, 0);
                if (!p) return NULL;
                continue;
            }
            if (*p == open_c) ++depth;
            else if (*p == close_c) --depth;
            ++p;
        }
        return depth == 0 ? p : NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' &&
           *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
        ++p;
    return p;
}

static const char *find_json_value(const char *json, const char *key)
{
    const char *p = skip_ws(json);
    if (!p || *p != '{' || !key) return NULL;
    ++p;
    for (;;) {
        p = skip_ws(p);
        if (!p || !*p || *p == '}') return NULL;
        char kbuf[48];
        p = parse_json_str(p, kbuf, sizeof(kbuf));
        p = skip_ws(p);
        if (!p || *p != ':') return NULL;
        p = skip_ws(p + 1);
        if (!strcmp(kbuf, key)) return p;
        p = skip_json_value(p);
        p = skip_ws(p);
        if (!p || *p != ',') return NULL;
        ++p;
    }
}

static bool extract_json_str(const char *json, const char *key, char *out, size_t cap)
{
    if (!out || !cap) return false;
    out[0] = '\0';
    const char *v = find_json_value(json, key);
    return v && parse_json_str(v, out, cap) != NULL;
}

static bool extract_json_u32(const char *json, const char *key, uint32_t *out)
{
    const char *v = find_json_value(json, key);
    if (!v || *v < '0' || *v > '9') return false;
    char *end = NULL;
    errno = 0;
    unsigned long val = strtoul(v, &end, 10);
    if (errno || end == v) return false;
    *out = (uint32_t)val;
    return true;
}

bool device_ble_parse_pair_open(const char *json, device_ble_pair_open_t *out)
{
    if (!json || !out) return false;
    memset(out, 0, sizeof(*out));
    if (!extract_json_str(json, "id", out->id, sizeof(out->id)) || !out->id[0])
        return false;
    if (!extract_json_str(json, "ticket", out->ticket, sizeof(out->ticket)) || !out->ticket[0])
        return false;
    (void)extract_json_str(json, "name", out->name, sizeof(out->name));
    (void)extract_json_str(json, "default_name", out->default_name, sizeof(out->default_name));
    uint32_t exp = 120;
    (void)extract_json_u32(json, "expires_in", &exp);
    out->expires_in = (int)exp;
    return true;
}

bool device_ble_parse_pair_status(const char *json, device_ble_pair_status_t *out)
{
    if (!json || !out) return false;
    memset(out, 0, sizeof(*out));
    char state[24];
    if (!extract_json_str(json, "state", state, sizeof(state)))
        return false;
    if (!strcmp(state, "waiting")) out->state = DEVICE_BLE_WAITING;
    else if (!strcmp(state, "confirm")) out->state = DEVICE_BLE_CONFIRM;
    else if (!strcmp(state, "paired")) out->state = DEVICE_BLE_PAIRED;
    else if (!strcmp(state, "idle")) out->state = DEVICE_BLE_IDLE;
    else return false;

    uint32_t val = 0;
    if (extract_json_u32(json, "session_id", &val)) out->session_id = val;
    if (extract_json_u32(json, "expires_in", &val)) out->expires_in = (int)val;
    (void)extract_json_str(json, "code", out->code, sizeof(out->code));
    (void)extract_json_str(json, "client_name", out->client_name, sizeof(out->client_name));
    (void)extract_json_str(json, "bond_id", out->bond_id, sizeof(out->bond_id));
    return true;
}

int device_ble_parse_bond_count(const char *json)
{
    const char *p = find_json_value(json, "bonds");
    if (!p || *p != '[') return -1;
    ++p;
    int count = 0;
    for (;;) {
        p = skip_ws(p);
        if (!p || !*p) return -1;
        if (*p == ']') return count;
        if (*p != '{') return -1;
        char bid[24];
        if (extract_json_str(p, "bond_id", bid, sizeof(bid)) && bid[0])
            ++count;
        p = skip_json_value(p);
        p = skip_ws(p);
        if (!p) return -1;
        if (*p == ']') return count;
        if (*p != ',') return -1;
        ++p;
    }
}

bool device_ble_format_pair_url(const device_ble_pair_open_t *info, char *out, size_t cap)
{
    if (!info || !out || !cap || !info->id[0] || !info->ticket[0]) return false;
    int n = snprintf(out, cap, "https://epnext.iccmc.cc/pair#v=1&mode=ble&id=%s&ticket=%s",
                     info->id, info->ticket);
    return n > 0 && (size_t)n < cap;
}

static bool ble_exchange(const char *command, char *reply, size_t cap)
{
    if (!command || !*command || !reply || cap < 2) return false;
    reply[0] = '\0';

    int lock = open(BMC_BLE_LOCK, O_CREAT | O_CLOEXEC | O_RDWR, 0600);
    if (lock < 0) return false;
    while (flock(lock, LOCK_EX) < 0) {
        if (errno != EINTR) {
            close(lock);
            return false;
        }
    }

    bool ok = false;
    int wfd = open(BMC_BLE_SYSFS, O_WRONLY | O_CLOEXEC);
    if (wfd >= 0) {
        size_t len = strlen(command);
        const char *p = command;
        bool wrote = true;
        while (len) {
            ssize_t n = write(wfd, p, len);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                wrote = false;
                break;
            }
            p += n;
            len -= (size_t)n;
        }
        close(wfd);
        if (wrote) {
            int rfd = open(BMC_BLE_SYSFS, O_RDONLY | O_CLOEXEC);
            if (rfd >= 0) {
                size_t got = 0;
                while (got + 1 < cap) {
                    ssize_t n = read(rfd, reply + got, cap - 1 - got);
                    if (n < 0 && errno == EINTR) continue;
                    if (n <= 0) break;
                    got += (size_t)n;
                }
                close(rfd);
                reply[got] = '\0';
                while (got > 0 && (reply[got - 1] == '\n' || reply[got - 1] == '\r'))
                    reply[--got] = '\0';
                ok = got > 0;
            }
        }
    }

    flock(lock, LOCK_UN);
    close(lock);
    return ok;
}

bool device_ble_pair_open(device_ble_pair_open_t *out)
{
    char reply[512];
    return ble_exchange("ble-pair-open", reply, sizeof(reply)) &&
           device_ble_parse_pair_open(reply, out);
}

bool device_ble_pair_status(device_ble_pair_status_t *out)
{
    char reply[512];
    return ble_exchange("ble-pair-status", reply, sizeof(reply)) &&
           device_ble_parse_pair_status(reply, out);
}

bool device_ble_pair_confirm(uint32_t session_id, bool accept)
{
    char cmd[64], reply[128];
    snprintf(cmd, sizeof(cmd), "ble-pair-confirm %u %d", session_id, accept ? 1 : 0);
    return ble_exchange(cmd, reply, sizeof(reply));
}

bool device_ble_pair_close(void)
{
    char reply[128];
    return ble_exchange("ble-pair-close", reply, sizeof(reply));
}

int device_ble_bond_count(void)
{
    char reply[1024];
    if (!ble_exchange("ble-bonds", reply, sizeof(reply))) return -1;
    return device_ble_parse_bond_count(reply);
}
