#include "epnetwork_http.h"
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static epnetwork_tcp_listener_t listener;
static int expected;
static const char *response;
static bool secure;
static bool external_client;
static int sink(const void *data, size_t length, void *user)
{
    strncat(user, data, length);
    return 0;
}

static void *serve(void *unused)
{
    (void)unused;
    epnetwork_tcp_pollfd_t f = {.listener=&listener,.events=EPNETWORK_ACCEPT};
    assert(epnetwork_tcp_poll(&f, 1, external_client ? 45000 : 5000) == 1);
    epnetwork_tcp_t tcp = {0};
    assert(!epnetwork_tcp_accept(&listener, &tcp, NULL));
    epnetwork_tls_t tls = {0};
    if (secure) {
        epnetwork_tls_config_t opt = {.cert_file="server.pem", .key_file="server.key",
            .ca_file="ca.pem", .require_client_cert=true, .timeout_ms=5000};
        int rc = epnetwork_tls_accept(&tls,&tcp,&opt);
        if (expected == -EACCES) {
            assert(rc < 0);
            return NULL;
        }
        assert(!rc && !tcp.id);
    }
    char buf[1024] = {0};
    size_t pos=0;
    while (!strstr(buf,"\r\n\r\n")) {
        int n = secure ? epnetwork_tls_read(&tls,buf+pos,sizeof(buf)-pos-1) :
                         epnetwork_tcp_recv(&tcp,buf+pos,sizeof(buf)-pos-1);
        if (n==-EAGAIN) { usleep(5000); continue; }
        assert(n>0);
        pos+=n;
    }
    assert(!strncmp(buf,"GET /test HTTP/1.1\r\n",20));
    size_t off = 0;
    while (off < strlen(response)) {
        int n = secure ? epnetwork_tls_write(&tls,response+off,strlen(response)-off) :
                         epnetwork_tcp_send(&tcp,response+off,strlen(response)-off);
        if (n==-EAGAIN) { usleep(5000); continue; }
        assert(n>0);
        off+=n;
    }
    epnetwork_tls_close(&tls);
    epnetwork_tcp_close(&tcp);
    return NULL;
}

static void run(epnetwork_lease_t *lease, const char *url, const char *text, int code)
{
    response=text;
    expected=code;
    secure=!strncmp(url,"https:",6);
    pthread_t thread;
    assert(!pthread_create(&thread,NULL,serve,NULL));
    char body[128]={0};
    epnetwork_http_request_t req = {.url=url, .max_bytes=sizeof(body)-1, .sink=sink, .user=body, .redirects=2,
        .tls={.ca_file="ca.pem",.cert_file="client.pem",.key_file="client.key",.timeout_ms=5000}};
    epnetwork_http_result_t res;
    int rc=epnetwork_http_request(lease,&req,&res);
    if (rc!=code) fprintf(stderr,"got %d instead of %d, tls=%d flags=%x\n",rc,code,res.tls_error,res.verify_flags);
    assert(rc==code);
    if (!code) assert(res.status==200 && res.bytes==11 && !strcmp(body,"hello world"));
    if (code==-EACCES) assert(res.verify_flags);
    pthread_join(thread,NULL);
    usleep(95000);
}

int main(int argc, char **argv)
{
    if (argc>2) return 2;
    alarm(120);
    epnetwork_lease_t lease={0};
    epnetwork_status_t st;
    external_client=argc==2 && !strcmp(argv[1],"--serve");
    epnetwork_mode_t mode=external_client ? EPNETWORK_FOLLOW : argc==1 ? EPNETWORK_AP : EPNETWORK_STA;
    assert(!epnetwork_acquire(&lease,mode,&st));
    const char *host=argc==1 ? "localhost" : argv[1];
    if (mode==EPNETWORK_STA) assert(!strncmp(st.url,"http://",7) && !strcmp(st.url+7,host));
    unsigned port = external_client ? 23452 : 32000 + getpid()%8000;
    assert(!epnetwork_tcp_listen(&listener,&lease,port,1,NULL));
    char url[96];
    snprintf(url,sizeof(url),"https://%s:%u/test",host,port);
    const char *chunked="HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
        "5;ext=x\r\nhello\r\n6\r\n world\r\n0\r\nTest: ok\r\n\r\n";
    if (external_client) {
        secure=true;
        response=chunked;
        serve(NULL);
        assert(!epnetwork_tcp_listener_close(&listener));
        assert(!epnetwork_release(&lease));
        puts("external mTLS client verified");
        return 0;
    }
    run(&lease,url,chunked,0);
    run(&lease,url,"HTTP/1.1 302 Found\r\nLocation: http://localhost/test\r\n\r\n",-EPERM);
    if (argc==1) {
        snprintf(url,sizeof(url),"https://127.0.0.1:%u/test",port);
        run(&lease,url,chunked,-EACCES);
    }
    snprintf(url,sizeof(url),"http://%s:%u/test",host,port);
    run(&lease,url,"HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\nhello world",0);
    run(&lease,url,"HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\nhello",-EPROTO);
    run(&lease,url,"HTTP/1.1 200 OK\r\nContent-Length: 5000\r\n\r\n",-EFBIG);
    run(&lease,url,"HTTP/1.1 200 OK\r\nContent-Length: 11\r\nTransfer-Encoding: chunked\r\n\r\n",-EPROTO);
    assert(!epnetwork_tcp_listener_close(&listener));
    assert(!epnetwork_release(&lease));
    puts("mTLS, chunked HTTP, truncation, limit and downgrade checks passed");
}
