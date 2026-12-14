#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    DEVICE_BLE_IDLE = 0,
    DEVICE_BLE_WAITING,
    DEVICE_BLE_CONFIRM,
    DEVICE_BLE_PAIRED,
} device_ble_pair_state_t;

typedef struct {
    char id[24];
    char name[48];
    char default_name[32];
    char ticket[32];
    int expires_in;
} device_ble_pair_open_t;

typedef struct {
    device_ble_pair_state_t state;
    uint32_t session_id;
    char code[8];
    char client_name[48];
    char bond_id[24];
    int expires_in;
} device_ble_pair_status_t;

bool device_ble_parse_pair_open(const char *json, device_ble_pair_open_t *out);
bool device_ble_parse_pair_status(const char *json, device_ble_pair_status_t *out);
int device_ble_parse_bond_count(const char *json);
bool device_ble_format_pair_url(const device_ble_pair_open_t *info, char *out, size_t cap);

bool device_ble_pair_open(device_ble_pair_open_t *out);
bool device_ble_pair_status(device_ble_pair_status_t *out);
bool device_ble_pair_confirm(uint32_t session_id, bool accept);
bool device_ble_pair_close(void);
int device_ble_bond_count(void);
