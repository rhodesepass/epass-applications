#include "epnetwork.h"
#include <signal.h>
#include <stdio.h>
#include <string.h>

static volatile sig_atomic_t done;
static void stop(int sig) { (void)sig; done=1; }

static void show(const epnetwork_status_t *s)
{
    static const char *const modes[]={"off","ap","sta"};
    static const char *const states[]={"down","connecting","ready","failed"};
    printf("mode=%s state=%s address=%s epoch=%u keep=%d error=%d\n",
           modes[s->mode],states[s->state],s->url,s->generation,epnetwork_get_keep(),s->error);
}

int main(int argc, char **argv)
{
    int rc;
    epnetwork_status_t status;
    setbuf(stdout,NULL);
    if (argc==2 && !strcmp(argv[1],"status")) {
        rc=epnetwork_status(&status);
        if (!rc) show(&status);
    } else if (argc==3 && !strcmp(argv[1],"keep") &&
               (!strcmp(argv[2],"on") || !strcmp(argv[2],"off"))) {
        rc=epnetwork_set_keep(!strcmp(argv[2],"on"));
    } else if (argc==3 && !strcmp(argv[1],"hold")) {
        epnetwork_mode_t mode=!strcmp(argv[2],"ap") ? EPNETWORK_AP :
            !strcmp(argv[2],"sta") ? EPNETWORK_STA : !strcmp(argv[2],"any") ? EPNETWORK_ANY :
            !strcmp(argv[2],"follow") ? EPNETWORK_FOLLOW : EPNETWORK_OFF;
        epnetwork_lease_t lease={0};
        signal(SIGINT,stop);
        signal(SIGTERM,stop);
        rc=epnetwork_acquire(&lease,mode,&status);
        if (!rc) {
            show(&status);
            while (!done && (rc=epnetwork_wait_change(&lease,&status,500))>=0)
                if (rc) show(&status);
            int drop=epnetwork_release(&lease);
            if (rc>=0) rc=drop;
        }
    } else {
        fprintf(stderr,"epnetctl status | keep on|off | hold sta|ap|any|follow\n");
        return 2;
    }
    if (rc<0) fprintf(stderr,"epnetctl: %s (%d)\n",strerror(-rc),rc);
    return rc<0;
}
