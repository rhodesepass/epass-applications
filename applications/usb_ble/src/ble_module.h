#pragma once

#ifndef BMC_HCI_PATH
#define BMC_HCI_PATH "/dev/epass-bmc-hci"
#endif

typedef enum {
    BLE_ENABLE,
    BLE_DISABLE,
    BLE_SUSPEND,
    BLE_RESUME,
    BLE_FATAL,
} ble_event_t;

/* The caller owns the nonblocking event pipe until ble_stop() returns. */
int ble_start(int event_fd);
void ble_stop(void);
