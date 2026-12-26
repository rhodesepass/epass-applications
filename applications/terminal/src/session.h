#pragma once
#include <stdbool.h>
#include <stddef.h>

bool session_open(int rows, int cols, const char *script);
typedef struct {
    const char *baud, *bits, *parity, *stop, *flow;
} serial_params_t;
bool session_start_serial(int rows, int cols, const serial_params_t *params);
bool session_is_serial(void);
bool session_recovery_failed(void);
void session_stop_serial(void);
int session_read(char *data, size_t capacity);
void session_send(const char *bytes, size_t length, void *user);
void session_resize(int rows, int cols);
void session_close(void);
