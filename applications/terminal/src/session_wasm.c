#include "session.h"
#include <string.h>

static char buffer[1024] = "触摸输入预览（设备上运行 shell）\r\n$ ";
static size_t length;

bool session_start_serial(int rows, int cols, const serial_params_t *params)
{ (void)rows; (void)cols; (void)params; return false; }
bool session_is_serial(void) { return false; }
void session_stop_serial(void) {}

bool session_open(int rows, int cols, const char *script)
{
    (void)rows;
    (void)cols;
    if (script) strcpy(buffer, "浏览器预览仅模拟输入，脚本在设备终端中运行。\r\n$ ");
    length = strlen(buffer);
    return true;
}
void session_send(const char *bytes, size_t count, void *user)
{
    (void)user;
    if (count == 1 && *bytes == '\r') { bytes = "\r\n$ "; count = 4; }
    if (count == 1 && *bytes == 127) { bytes = "\b \b"; count = 3; }
    if (count <= sizeof(buffer) - length) {
        memcpy(buffer + length, bytes, count);
        length += count;
    }
}
int session_read(char *data, size_t capacity)
{
    size_t n = length < capacity ? length : capacity;
    memcpy(data, buffer, n);
    length -= n;
    memmove(buffer, buffer + n, length);
    return (int)n;
}
void session_resize(int rows, int cols) { (void)rows; (void)cols; }
void session_close(void) {}
