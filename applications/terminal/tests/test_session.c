#include "../src/session.c"
#include <assert.h>

static void check_serial(int code, bool stalled)
{
    int local[2], remote[2], proceed[2];
    assert(!pipe(local) && !pipe(remote) && !pipe(proceed));
    serial = fork();
    assert(serial >= 0);
    if (!serial) {
        close(proceed[1]);
        signal(SIGTERM, SIG_IGN);
        assert(write(remote[1], "!", 1) == 1);
        char data;
        if (stalled) assert(read(proceed[0], &data, 1) == 1);
        _exit(code);
    }
    close(proceed[0]);
    close(remote[1]);
    local_master = local[0];
    master = remote[0];
    char data;
    assert(session_read(&data, 1) == 1 && data == '!');
    session_stop_serial();
    if (stalled) {
        stop_deadline = now_seconds();
        session_stop_serial();
        assert(stop_deadline <= now_seconds());
    }
    assert(!session_read(&data, 1) && !session_is_serial());
    assert(session_recovery_failed() == (stalled || code == 3));
    assert(master == local[0] && !queued);
    if (stalled) {
        assert(recovering > 0 && !kill(recovering, 0));
        assert(!session_start_serial(24, 80, NULL));
        assert(write(proceed[1], "!", 1) == 1);
        assert(!fcntl(master, F_SETFL, O_NONBLOCK));
        for (int i = 0; i < 100 && recovering; ++i) {
            usleep(10000);
            assert(!session_read(&data, 1));
        }
        assert(!recovering);
    }
    assert(write(local[1], "$", 1) == 1);
    assert(session_read(&data, 1) == 1 && data == '$');
    close(local[1]);
    close(proceed[1]);
    session_close();
}

int main(void)
{
    check_serial(0, false);
    check_serial(3, false);
    check_serial(0, true);
}
