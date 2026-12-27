#include "epnetwork_http.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int check_bytes(const void *data, size_t length, void *user)
{
    size_t *count=user;
    const unsigned char *p=data;
    for (size_t i=0;i<length;i++) {
        if (p[i] != (unsigned char)(*count)) return -EBADMSG;
        ++*count;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc<3) return 2;
    int rc;
    char ssid[33];
    if (!strcmp(argv[1],"trial")) {
        if (argc!=4 || epnetwork_saved_name(ssid)!=-ENOENT) return 2;
        rc=epnetwork_trial(argv[2],argv[3]);
    } else if (!strcmp(argv[1],"forget")) {
        if (epnetwork_saved_name(ssid) || strcmp(ssid,argv[2])) return 2;
        rc=epnetwork_forget();
    } else if (!strcmp(argv[1],"get")) {
        epnetwork_lease_t lease={0};
        epnetwork_status_t st;
        rc=epnetwork_acquire(&lease,EPNETWORK_STA,&st);
        if (rc) { printf("acquire %d\n",rc); return 1; }
        size_t count=0;
        epnetwork_http_request_t req={.url=argv[2],.redirects=2,.max_bytes=262144,.sink=check_bytes,.user=&count};
        if (argc==4) req.tls.ca_file=argv[3];
        epnetwork_http_result_t res={0};
        rc=epnetwork_http_request(&lease,&req,&res);
        printf("status=%d bytes=%zu tls=%d verify=%u\n",res.status,count,res.tls_error,res.verify_flags);
        if (!rc && (res.status!=200 || !count)) rc=-EPROTO;
        epnetwork_release(&lease);
    } else return 2;
    printf("%s result=%d\n",argv[1],rc);
    return rc!=0;
}
