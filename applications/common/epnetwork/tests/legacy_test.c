#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "../epnetwork.h"

int main(void)
{
    alarm(8);
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {.sin_family=AF_INET, .sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof(addr);
    assert(listener >= 0 && !bind(listener,(struct sockaddr *)&addr,len));
    assert(!getsockname(listener,(struct sockaddr *)&addr,&len) && !listen(listener,1));
    epnetwork_lease_t lease = {0};
    epnetwork_tcp_t tcp = {0}, other = {0};
    memset(lease.token,'b',32);
    assert(epnetwork_tcp_open(&tcp,&lease,"127.0.0.1",ntohs(addr.sin_port)) == -EACCES);
    memset(lease.token,'a',32);
    assert(!epnetwork_tcp_open(&tcp,&lease,"127.0.0.1",ntohs(addr.sin_port)));
    assert(epnetwork_tcp_open(&other,&lease,"127.0.0.1",ntohs(addr.sin_port)) == -EBUSY);
    int peer = accept(listener,NULL,NULL);
    assert(peer >= 0);
    unsigned char tx[1920], rx[1920];
    for (unsigned i = 0; i < sizeof(tx); ++i) tx[i] = (unsigned char)i;
    assert(epnetwork_tcp_recv(&tcp,rx,sizeof(rx)) == -EAGAIN);
    assert(epnetwork_tcp_send(&tcp,tx,sizeof(tx)) == 84);
    assert(recv(peer,rx,84,MSG_WAITALL) == 84 && !memcmp(tx,rx,84));
    assert(send(peer,tx,sizeof(tx),0) == sizeof(tx));
    close(peer);
    size_t at = 0;
    while (at < sizeof(rx)) {
        int rc = epnetwork_tcp_recv(&tcp,rx+at,sizeof(rx)-at);
        if (rc == -EAGAIN) continue;
        assert(rc > 0);
        at += rc;
    }
    assert(!memcmp(tx,rx,sizeof(tx)));
    int rc;
    do rc = epnetwork_tcp_recv(&tcp,rx,sizeof(rx)); while (rc == -EAGAIN);
    assert(rc == 0);
    other = tcp;
    assert(!epnetwork_tcp_close(&tcp));
    assert(epnetwork_tcp_recv(&other,rx,sizeof(rx)) == -ENOENT);
    assert(epnetwork_tcp_send(&tcp,tx,sizeof(tx)) == -ENOTCONN);
    close(listener);
    return 0;
}
