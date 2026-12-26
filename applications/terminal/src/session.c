#define _GNU_SOURCE
#include "session.h"
#include <errno.h>
#include <fcntl.h>
#include <pty.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>

static int master = -1;
static pid_t shell;
static int local_master = -1;
static pid_t serial;
static pid_t recovering;
static bool recovery_failed;
static time_t stop_deadline;
static char pending[4096];
static size_t queued;

enum { SERIAL_STOP_SECONDS = 18 };

static time_t now_seconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

static void reap_serial(pid_t pid)
{
    time_t end = stop_deadline ? stop_deadline : now_seconds() + SERIAL_STOP_SECONDS;
    stop_deadline = 0;
    for (;;) {
        int status;
        pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) {
            recovery_failed = !WIFEXITED(status) || WEXITSTATUS(status) == 3;
            return;
        }
        if (done < 0 && errno != EINTR) {
            recovery_failed = true;
            return;
        }
        if (now_seconds() >= end) {
            /* 允许脚本在设备调用返回后继续关升压，不能在这里杀掉恢复流程。 */
            recovering = pid;
            recovery_failed = true;
            return;
        }
        usleep(20000);
    }
}

bool session_open(int rows, int cols, const char *script)
{
    struct winsize size = {.ws_row = rows, .ws_col = cols};
    shell = forkpty(&master, NULL, NULL, &size);
    if (shell == 0) {
        setenv("TERM", "xterm", 1);
        if (script) {
            char *path = realpath(script, NULL);
            if (path) {
                struct stat st;
                const mode_t execute = S_IXUSR | S_IXGRP | S_IXOTH;
                if (stat(path, &st) == 0 && S_ISREG(st.st_mode) &&
                    (st.st_mode & execute) != execute && chmod(path, st.st_mode | execute) < 0)
                    perror("添加脚本执行权限");
                execl("/bin/sh", "sh", "-c",
                      "cd \"${1%/*}/\" && /bin/sh \"$1\"; "
                      "printf '\\n脚本退出码：%d\\n' \"$?\"; exec /bin/sh -i",
                      "terminal", path, (char *)NULL);
                free(path);
            }
            perror(script);
        }
        const char *home = getenv("HOME");
        if (home && chdir(home) < 0) unsetenv("PWD");
        execl("/bin/sh", "sh", "-i", (char *)NULL);
        _exit(127);
    }
    if (shell < 0) return false;
    if (fcntl(master, F_SETFD, FD_CLOEXEC) < 0 || fcntl(master, F_SETFL, O_NONBLOCK) < 0) {
        session_close();
        return false;
    }
    return true;
}

bool session_is_serial(void) { return local_master >= 0; }
bool session_recovery_failed(void) { return recovery_failed; }

bool session_start_serial(int rows, int cols, const serial_params_t *params)
{
    if (session_is_serial() || recovery_failed || queued) return false;
    struct winsize size = {.ws_row = rows, .ws_col = cols};
    int fd;
    pid_t parent = getpid();
    pid_t pid = forkpty(&fd, NULL, NULL, &size);
    if (pid == 0) {
        char owner[32];
        snprintf(owner, sizeof(owner), "%ld", (long)parent);
        char path[1024];
        ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
        if (length < 0) _exit(127);
        path[length] = '\0';
        char *base = strrchr(path, '/');
        if (!base || (size_t)(base - path) + sizeof("/serial-session.sh") > sizeof(path)) _exit(127);
        strcpy(base, "/serial-session.sh");
        execl("/bin/sh", "sh", path, owner,
              params->baud, params->bits, params->parity, params->stop, params->flow, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) return false;
    if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
        close(fd);
        kill(pid, SIGTERM);
        reap_serial(pid);
        return false;
    }
    local_master = master;
    master = fd;
    serial = pid;
    return true;
}

void session_stop_serial(void)
{
    if (serial > 0 && !stop_deadline) {
        stop_deadline = now_seconds() + SERIAL_STOP_SECONDS;
        kill(serial, SIGTERM);
    }
}

static void restore_shell(void)
{
    close(master);
    master = local_master;
    local_master = -1;
    reap_serial(serial);
    serial = 0;
    queued = 0;
}

void session_resize(int rows, int cols)
{
    struct winsize size = {.ws_row = rows, .ws_col = cols};
    if (master >= 0) ioctl(master, TIOCSWINSZ, &size);
    if (local_master >= 0) ioctl(local_master, TIOCSWINSZ, &size);
}

void session_send(const char *bytes, size_t length, void *user)
{
    (void)user;
    if (length <= sizeof(pending) - queued) {
        memcpy(pending + queued, bytes, length);
        queued += length;
    }
}

int session_read(char *data, size_t capacity)
{
    if (recovering > 0 && waitpid(recovering, NULL, WNOHANG) == recovering)
        recovering = 0;
    if (session_is_serial() && stop_deadline && now_seconds() >= stop_deadline) {
        restore_shell();
        return 0;
    }
    if (queued) {
        ssize_t n = write(master, pending, queued);
        if (n > 0) {
            queued -= n;
            memmove(pending, pending + n, queued);
        }
    }
    ssize_t n = read(master, data, capacity);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    if (n <= 0 && session_is_serial()) {
        restore_shell();
        return 0;
    }
    return n > 0 ? (int)n : -1;
}

void session_close(void)
{
    if (session_is_serial()) {
        session_stop_serial();
        restore_shell();
    }
    if (master >= 0) close(master);
    master = -1;
    if (shell > 0) {
        kill(shell, SIGHUP);
        if (waitpid(shell, NULL, WNOHANG) == 0) {
            kill(shell, SIGKILL);
            while (waitpid(shell, NULL, 0) < 0 && errno == EINTR) {}
        }
    }
    shell = 0;
    queued = 0;
}
