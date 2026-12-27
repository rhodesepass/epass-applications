#include "epnetwork.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static void touch(const char *name)
{
    int fd = open(name, O_CREAT|O_RDWR, 0600);
    assert(fd >= 0);
    close(fd);
}

static unsigned wait_state(epnetwork_tcp_listener_t *l, epnetwork_listener_state_t state)
{
    epnetwork_listener_status_t s = {0};
    for (int i=0; i<120; ++i) {
        assert(!epnetwork_tcp_listener_status(l, &s));
        if (s.state == state) return s.generation;
        usleep(50000);
    }
    fprintf(stderr, "listener %d expected %d, err %d\n", s.state,state,s.error);
    assert(0);
}

int main(void)
{
    alarm(45);
    for (int i=0; i<100 && access("broker.sock", F_OK); ++i) usleep(10000);
    int fd = open("wifi.conf", O_CREAT|O_TRUNC|O_WRONLY, 0600);
    assert(fd >= 0 && write(fd, "net-sta 6162 -", 14) == 14);
    close(fd);
    epnetwork_lease_t follow = {0}, ap = {0}, second = {0}, other = {0};
    epnetwork_status_t st;
    epnetwork_tcp_listener_t l = {0}, extra = {0};
    int port = 21000 + getpid() % 9000;
    assert(!epnetwork_acquire(&follow, EPNETWORK_FOLLOW, &st));
    assert(!epnetwork_tcp_listen(&l, &follow, port, 1, NULL));
    wait_state(&l, EPNETWORK_WAIT_NETWORK);
    assert(!epnetwork_acquire(&ap,EPNETWORK_AP,&st));
    assert(!epnetwork_acquire(&second,EPNETWORK_ANY,&st) && st.mode == EPNETWORK_AP);
    assert(epnetwork_acquire(&other,EPNETWORK_STA,&st) == -EBUSY);
    assert(epnetwork_tcp_listen(&extra, &ap, port, 1, NULL) == -EADDRINUSE);
    assert(epnetwork_tcp_listen(&extra, &ap, 80, 1, NULL) == -EADDRINUSE);
    assert(!epnetwork_tcp_listen(&extra, &ap, port+1, 1, NULL));
    assert(!epnetwork_tcp_listener_close(&extra));
    wait_state(&l,EPNETWORK_LISTENING);
    epnetwork_tcp_t a = {0}, b = {0};
    assert(epnetwork_tcp_accept(&l,&b,NULL) == -EAGAIN);
    assert(!epnetwork_tcp_open(&a,&second,"127.0.0.1",port));
    epnetwork_tcp_pollfd_t set[] = {{.listener=&l,.events=EPNETWORK_ACCEPT},
                                    {.stream=&b,.events=EPNETWORK_READ}};
    assert(epnetwork_tcp_poll(set,1,1000) == 1 && set[0].revents == EPNETWORK_ACCEPT);
    epnetwork_endpoint_t peer,local;
    assert(!epnetwork_tcp_accept(&l,&b,&peer));
    assert(!epnetwork_tcp_addresses(&b,&local,NULL));
    assert(!strcmp(local.ip,"127.0.0.1") && local.port == port && peer.port);
    assert(!epnetwork_release(&ap));
    assert(epnetwork_tcp_poll(set,2,30) == 0);
    unsigned char buf[1920], copy[1920];
    for (unsigned i=0;i<sizeof(buf);++i) buf[i]=i;
    assert(epnetwork_tcp_send(&a,buf,sizeof(buf))==84);
    assert(epnetwork_tcp_poll(set,2,500)==1 && set[1].revents == EPNETWORK_READ);
    assert(epnetwork_tcp_recv(&b,copy,sizeof(copy))==84 && !memcmp(buf,copy,84));
    epnetwork_tcp_t stale = a;
    assert(!epnetwork_tcp_close(&a));
    assert(epnetwork_tcp_keepalive(&stale)==-ENOENT);
    assert(epnetwork_tcp_poll(set,2,500)==1 && (set[1].revents & EPNETWORK_HUP));
    assert(epnetwork_tcp_recv(&b,buf,1)==0);
    assert(!epnetwork_tcp_close(&b));
    assert(!epnetwork_release(&second));
    wait_state(&l,EPNETWORK_WAIT_NETWORK);

    int pipefd[2];
    assert(!pipe(pipefd));
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        close(pipefd[0]);
        assert(!epnetwork_acquire(&other,EPNETWORK_STA,&st));
        assert(!epnetwork_tcp_listen(&extra,&other,port+2,1,NULL));
        assert(write(pipefd[1],"1",1)==1);
        pause();
        _exit(1);
    }
    close(pipefd[1]);
    assert(read(pipefd[0],buf,1)==1);
    close(pipefd[0]);
    assert(!epnetwork_acquire(&second,EPNETWORK_STA,&st));
    assert(!kill(pid,SIGKILL) && waitpid(pid,NULL,0)==pid);
    usleep(150000);
    assert(!epnetwork_tcp_listen(&extra,&second,port+2,1,NULL));
    assert(!epnetwork_tcp_listener_close(&extra));
    unsigned generation = wait_state(&l,EPNETWORK_LISTENING);
    assert(!epnetwork_set_keep(true) && epnetwork_get_keep()==1);
    assert(!epnetwork_release(&second));
    assert(wait_state(&l,EPNETWORK_LISTENING)==generation);
    touch("managed");
    wait_state(&l,EPNETWORK_SUSPENDED);
    unlink("managed");
    assert(wait_state(&l,EPNETWORK_LISTENING)!=generation);
    touch("flight");
    wait_state(&l,EPNETWORK_SUSPENDED);
    unlink("flight");
    wait_state(&l,EPNETWORK_LISTENING);
    touch("disconnect");
    wait_state(&l,EPNETWORK_WAIT_NETWORK);
    wait_state(&l,EPNETWORK_LISTENING);
    assert(!epnetwork_set_keep(false));
    wait_state(&l,EPNETWORK_WAIT_NETWORK);
    assert(!epnetwork_tcp_listener_close(&l));
    assert(!epnetwork_release(&follow));
    puts("shared leases, crash cleanup, accept/poll, short I/O, EOF, flight and resume passed");
}
