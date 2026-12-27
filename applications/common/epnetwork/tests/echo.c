/* Standalone board smoke test. Stop with SIGTERM. */
#include "epnetwork.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t done;
static void stop(int sig) { (void)sig; done = 1; }

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    int mode = !strcmp(argv[1],"ap") ? EPNETWORK_AP : !strcmp(argv[1],"sta") ? EPNETWORK_STA :
               !strcmp(argv[1],"follow") ? EPNETWORK_FOLLOW : 0;
    if (!mode) return 2;
    signal(SIGINT,stop);
    signal(SIGTERM,stop);
    setbuf(stdout,NULL);
    epnetwork_status_t status;
    epnetwork_lease_t lease = {0};
    epnetwork_tcp_listener_t l[2] = {0};
    epnetwork_tcp_t peers[3] = {0};
    struct pending { unsigned char data[32768]; int at, end; } pending[3] = {0};
    int rc = epnetwork_acquire(&lease,mode,&status);
    if (rc) { printf("acquire failed %d\n",rc); return 1; }
    for (int i=0;i<2;++i) {
        rc = epnetwork_tcp_listen(&l[i],&lease,23450+i,1,NULL);
        if (rc) { printf("listen failed %d\n",rc); goto out; }
    }
    unsigned accepted=0, bytes=0;
    int last=-1;
    while (!done) {
        epnetwork_listener_status_t ls;
        rc=epnetwork_tcp_listener_status(l,&ls);
        if (rc) break;
        if (last != (int)ls.state) {
            printf("state=%d addr=%s epoch=%u error=%d\n",ls.state,ls.local.ip,ls.generation,ls.error);
            last=ls.state;
        }
        epnetwork_tcp_pollfd_t f[5] = {{.listener=l,.events=1},{.listener=l+1,.events=1}};
        size_t n=2;
        for (int i=0;i<3;++i) {
            if (!peers[i].id) continue;
            struct pending *q=&pending[i];
            if (q->at>0 && q->end==(int)sizeof(q->data)) {
                memmove(q->data,q->data+q->at,q->end-q->at);
                q->end-=q->at;
                q->at=0;
            }
            unsigned events=q->end < (int)sizeof(q->data) ? EPNETWORK_READ : 0;
            if (q->end>q->at) events |= EPNETWORK_WRITE;
            f[n++]=(epnetwork_tcp_pollfd_t){.stream=&peers[i],.events=events};
        }
        rc=epnetwork_tcp_poll(f,n,250);
        if (rc<0) break;
        if (!rc) continue;
        for (size_t i=0;i<n;++i) {
            if (!f[i].revents) continue;
            if (i<2) {
                if (f[i].revents & EPNETWORK_ERROR) { usleep(200000); continue; }
                for (int j=0;j<3;++j) {
                    if (peers[j].id) continue;
                    epnetwork_endpoint_t peer;
                    int err=epnetwork_tcp_accept(&l[i],&peers[j],&peer);
                    if (!err) {
                        pending[j].at=pending[j].end=0;
                        epnetwork_endpoint_t p,local;
                        err=epnetwork_tcp_addresses(&peers[j],&local,&p);
                        if (err || local.port!=23450+i || p.port!=peer.port || strcmp(p.ip,peer.ip)) {
                            rc=-EPROTO;
                            goto out;
                        }
                        printf("accepted %u slot=%d\n",++accepted,j);
                    } else if (err!=-EAGAIN) printf("accept failed %d\n",err);
                    break;
                }
            } else {
                epnetwork_tcp_t *p = (epnetwork_tcp_t *)f[i].stream;
                struct pending *q=&pending[p-peers];
                if (f[i].revents & (EPNETWORK_ERROR | EPNETWORK_INVALID)) {
                    epnetwork_tcp_close(p);
                    continue;
                }
                if (f[i].revents & (EPNETWORK_READ | EPNETWORK_HUP)) {
                    int got=epnetwork_tcp_recv(p,q->data+q->end,sizeof(q->data)-q->end);
                    if (got<=0 && got!=-EAGAIN && q->end==q->at) { epnetwork_tcp_close(p); continue; }
                    if (got>0) q->end+=got;
                }
                for (int k=0;k<4 && q->at<q->end;++k) {
                    int len = epnetwork_tcp_send(p,q->data+q->at,q->end-q->at);
                    if (len==-EAGAIN) break;
                    if (len<=0) { epnetwork_tcp_close(p); break; }
                    bytes+=len;
                    q->at+=len;
                }
                if (q->at==q->end) q->at=q->end=0;
            }
        }
        rc=0;
    }
    for (int i=0;i<3;i++) printf("pending %d %d/%d\n",i,pending[i].at,pending[i].end);
    printf("accepted=%u bytes=%u\n",accepted,bytes);
out:
    for (int i=0;i<3;++i) epnetwork_tcp_close(&peers[i]);
    for (int i=0;i<2;++i) epnetwork_tcp_listener_close(&l[i]);
    epnetwork_release(&lease);
    printf("exit %d\n",rc);
    return rc<0;
}
