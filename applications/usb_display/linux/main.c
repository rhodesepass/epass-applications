#include "cast.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <libusb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_AU (1024u * 1024u)
static libusb_device_handle *device;
static unsigned char out_ep, in_ep, data[MAX_AU+1];
static int interface = -1;
static volatile sig_atomic_t interrupted;
static double last_io, usb_time;

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void stop(int signum) { (void)signum; interrupted = 1; }
bool stopping(void) { return interrupted != 0; }

static bool bulk(unsigned char ep, void *bytes, unsigned size)
{
    int transferred = 0;
    int rc = libusb_bulk_transfer(device, ep, bytes, size, &transferred, 4000);
    if (rc || transferred != (int)size)
        fprintf(stderr, "USB %02x: %s (%d/%u)\n", ep, libusb_error_name(rc), transferred, size);
    return !rc && transferred == (int)size;
}

static bool packet(const char *tag, void *payload, unsigned size)
{
    unsigned char header[8];
    uint32_t length = htole32(size);
    memcpy(header, tag, 4);
    memcpy(header + 4, &length, 4);
    double start = now();
    bool ok = bulk(out_ep, header, sizeof(header)) && (!size || bulk(out_ep, payload, size));
    last_io = now();
    usb_time += last_io - start;
    return ok;
}

bool heartbeat(void) { return now()-last_io < 5 || packet("PING", NULL, 0); }

static bool request_access(libusb_device *usb)
{
    char node[48], acl[48];
    snprintf(node, sizeof(node), "/dev/bus/usb/%03u/%03u", libusb_get_bus_number(usb),
             libusb_get_device_address(usb));
    snprintf(acl, sizeof(acl), "u:%lu:rw", (unsigned long)getuid());
    pid_t pid = fork();
    if (!pid) {
        execl("/usr/bin/pkexec", "pkexec", "/usr/bin/setfacl", "-m", acl, "--", node, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) return false;
    int status;
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static int display_interface(libusb_device *usb)
{
    struct libusb_device_descriptor desc;
    if (libusb_get_device_descriptor(usb, &desc) || desc.idVendor != 0x1d6b || desc.idProduct != 0x0205) return -1;
    struct libusb_config_descriptor *cfg;
    if (libusb_get_active_config_descriptor(usb, &cfg)) return -1;
    int number = -1;
    for (unsigned i = 0; i < cfg->bNumInterfaces; i++) {
        const struct libusb_interface_descriptor *d = cfg->interface[i].altsetting;
        if (d->bInterfaceClass != 255 || d->bInterfaceSubClass != 0x45 || d->bInterfaceProtocol != 1) continue;
        in_ep = out_ep = 0;
        for (unsigned j = 0; j < d->bNumEndpoints; j++) {
            const struct libusb_endpoint_descriptor *ep = &d->endpoint[j];
            if ((ep->bmAttributes & 3) != LIBUSB_TRANSFER_TYPE_BULK) continue;
            if (ep->bEndpointAddress & LIBUSB_ENDPOINT_IN) in_ep = ep->bEndpointAddress;
            else out_ep = ep->bEndpointAddress;
        }
        if (out_ep && in_ep) number = d->bInterfaceNumber;
        break;
    }
    libusb_free_config_descriptor(cfg);
    return number;
}

static bool open_display(void)
{
    libusb_device **list;
    ssize_t count = libusb_get_device_list(NULL, &list);
    if (count < 0) return false;
    for (ssize_t idx = 0; idx < count; idx++) {
        int number = display_interface(list[idx]);
        if (number < 0) continue;
        int rc = libusb_open(list[idx], &device);
        if (rc == LIBUSB_ERROR_ACCESS && request_access(list[idx]))
            rc = libusb_open(list[idx], &device);
        if (!rc) rc = libusb_claim_interface(device, number);
        if (!rc) interface = number;
        else fprintf(stderr, "打开副屏: %s\n", libusb_error_name(rc));
        break;
    }
    libusb_free_device_list(list, 1);
    if (interface < 0) { fprintf(stderr, "未找到可用的 USB 副屏接口\n"); return false; }
    if (libusb_set_interface_alt_setting(device, interface, 0)) return false;
    return libusb_control_transfer(device, LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_INTERFACE,
                                   0x45, 0, interface, NULL, 0, 4000) == 0;
}

struct options {
    const char *source, *encoder, *direction;
    unsigned limit;
};

static pid_t encoder(const struct options *o, int remote, uint32_t node, bool kwin_virtual, int stream[2])
{
    /* 普通管道能塞进许多很小的桌面 P 帧。包模式每次写占一个槽，
     * 限到一页后，USB 背压会及时传回编码前的可丢帧队列。 */
    if (pipe2(stream, O_DIRECT | O_CLOEXEC)) return -1;
    if (fcntl(stream[1], F_SETPIPE_SZ, sysconf(_SC_PAGESIZE)) < 0) {
        close(stream[0]);
        close(stream[1]);
        return -1;
    }
    pid_t pid = fork();
    if (pid != 0) { close(stream[1]); return pid; }
    if (dup2(stream[1], STDOUT_FILENO) < 0) _exit(1);
    close(stream[0]);
    close(stream[1]);
    char source[384];
    if (remote >= 0)
        /* KWin 的共享节流器会推迟已经按 vblank 产生的画面；
         * 先接收 damage，再按源时间戳限到 60，避免编码重复更新。 */
        snprintf(source, sizeof(source),
                 "pipewiresrc fd=%d path=%u ! video/x-raw(ANY),framerate=[0/1,60/1],max-framerate=%s",
                 remote, node, kwin_virtual ?
                 "0/1 ! videorate drop-only=true skip-to-first=true ! video/x-raw(ANY),framerate=60/1" : "60/1");
    else if (!strcmp(o->source, "test"))
        strcpy(source, "videotestsrc pattern=ball is-live=true ! video/x-raw,width=720,height=1280,framerate=60/1");
    else
        strcpy(source, "ximagesrc use-damage=false ! video/x-raw,framerate=60/1");

    const char *convert, *raw, *encode;
    if (!strcmp(o->encoder, "va")) {
        convert = "vapostproc add-borders=true";
        raw = "video/x-raw(memory:VAMemory),format=NV12";
        encode = "vah265enc rate-control=vbr target-usage=7 b-frames=0 ref-frames=1 num-slices=1 key-int-max=60";
    } else {
        bool nv = !strcmp(o->encoder, "nv");
        convert = "videoflip";
        raw = nv ? "video/x-raw,format=NV12" : "video/x-raw,format=I420";
        encode = nv ? "nvh265enc gop-size=60 bframes=0 zerolatency=true num-slices=1" :
                      "x265enc speed-preset=ultrafast tune=zerolatency key-int-max=60 option-string=pools=2:frame-threads=1:bframes=0:slices=1";
    }
    char pipeline[1536];
    int length = snprintf(pipeline, sizeof(pipeline),
        "%s ! queue max-size-buffers=1 leaky=downstream ! %s video-direction=%s %s"
        "! %s,width=720,height=1280,pixel-aspect-ratio=1/1 ! %s bitrate=16000 "
        "! h265parse ! video/x-h265,stream-format=hvc1,alignment=au "
        "! gdppay ! fdsink fd=1 sync=false",
        source, convert, o->direction, !strcmp(o->encoder,"va") ? "" : "! videoconvertscale ",
        raw, encode);
    if (length < 0 || (size_t)length >= sizeof(pipeline)) _exit(1);
    char *args[80];
    args[0] = "gst-launch-1.0";
    args[1] = "-q";
    size_t n = 2;
    char *state;
    for (char *part = strtok_r(pipeline, " ", &state); part; part = strtok_r(NULL, " ", &state)) {
        if (n >= sizeof(args)/sizeof(args[0])-1) _exit(1);
        args[n++] = part;
    }
    args[n] = NULL;
    execvp(args[0], args);
    perror(args[0]);
    _exit(127);
}

static bool read_all(int fd, unsigned char *p, size_t len)
{
    static unsigned char partial[PIPE_BUF];
    static size_t offset, used;
    while (len && !stopping()) {
        if (offset < used) {
            size_t n = used - offset;
            if (n > len) n = len;
            memcpy(p, partial + offset, n);
            p += n;
            len -= n;
            offset += n;
            continue;
        }
        struct pollfd pollfd = {.fd=fd, .events=POLLIN};
        int ready = poll(&pollfd, 1, 500);
        if (portal_closed()) { interrupted = 1; return false; }
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0 || !heartbeat()) return false;
        if (!ready) continue;
        /* 包模式短读会丢掉余下字节；GDP 头和负载可以在同一次 writev 中。 */
        bool buffered = len < sizeof(partial);
        ssize_t got = buffered ? read(fd, partial, sizeof(partial)) : read(fd, p, len);
        if (got <= 0) return false;
        if (buffered) {
            offset = 0;
            used = (size_t)got;
        } else {
            p += got;
            len -= (size_t)got;
        }
    }
    return len == 0;
}

static bool configure(void)
{
    const char *key = "codec_data=(buffer)";
    char *hex = strstr((char *)data, key);
    if (!hex) return false;
    hex += strlen(key);
    unsigned n = 0;
    while (isxdigit((unsigned char)hex[0]) && isxdigit((unsigned char)hex[1])) {
        char byte[3] = {hex[0], hex[1], 0};
        data[n++] = strtoul(byte, NULL, 16);
        hex += 2;
    }
    return n >= 23 && packet("CFG1", data, n);
}

static int stream_video(int fd, unsigned limit)
{
    bool configured = false;
    unsigned sent = 0;
    double first = 0;
    while (!stopping() && (!limit || sent < limit)) {
        /* GDP 1.0 用固定的网络字节序头分隔 caps 事件与完整的访问单元。 */
        unsigned char header[62];
        if (!read_all(fd, header, sizeof(header))) break;
        unsigned type = (unsigned)header[4]*256 + header[5];
        uint32_t len;
        memcpy(&len, header+6, sizeof(len));
        len = ntohl(len);
        if (header[0] != 1 || len > MAX_AU || !read_all(fd, data, len)) break;
        if (type == 2 && !configured) {
            data[len] = 0;
            if (!configure()) break;
            configured = true;
        } else if (type == 1) {
            if (!sent) { first = now(); usb_time = 0; }
            if (!configured || !packet("HEV1", data, len)) break;
            sent++;
        }
    }
    uint32_t shown = 0;
    if (!packet("END1", NULL, 0) || !bulk(in_ep, &shown, sizeof(shown))) return 1;
    shown = le32toh(shown);
    double elapsed = now() - first;
    fprintf(stderr, "编码并发送 %u 帧，设备翻页 %u 帧，%.2f fps，USB 写入含背压 %.2f ms/帧\n",
            sent, shown, sent ? shown / elapsed : 0, sent ? usb_time * 1000 / sent : 0);
    return shown != sent || (!stopping() && (!limit || sent != limit));
}

static int usage(void)
{
    puts("epass-cast [--source virtual|monitor|x11|test] [--encoder va|nv|cpu] [--rotate normal|left|right|inverted] [--frames N]");
    return 2;
}

int main(int argc, char **argv)
{
    struct options o = {.source="virtual", .encoder="va", .direction="identity"};
    for (int i=1; i<argc; i++) {
        const char *arg=argv[i];
        if (!strcmp(arg,"--help")) { usage(); return 0; }
        if (++i >= argc) return usage();
        const char *val=argv[i];
        if (!strcmp(arg,"--source") && (!strcmp(val,"virtual") || !strcmp(val,"monitor") || !strcmp(val,"test") || !strcmp(val,"x11"))) o.source=val;
        else if (!strcmp(arg,"--encoder") && (!strcmp(val,"va") || !strcmp(val,"nv") || !strcmp(val,"cpu"))) o.encoder=val;
        else if (!strcmp(arg,"--rotate")) {
            if (!strcmp(val,"left")) o.direction="90l";
            else if (!strcmp(val,"right")) o.direction="90r";
            else if (!strcmp(val,"inverted")) o.direction="180";
            else if (strcmp(val,"normal")) return usage();
            else o.direction="identity";
        } else if (!strcmp(arg,"--frames")) {
            char *end;
            unsigned long n=strtoul(val,&end,10);
            if (!*val || *end || *val=='-' || n>UINT32_MAX) return usage();
            o.limit=n;
        } else return usage();
    }
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    if (libusb_init(NULL)) return 1;
    int rc = 1, remote = -1;
    if (!open_display()) goto done;
    last_io = now();
    uint32_t node = 0;
    bool kwin_virtual = false;
    if (!strcmp(o.source,"virtual") || !strcmp(o.source,"monitor")) {
        remote = open_portal(!strcmp(o.source,"virtual"), o.direction[0]=='9', &node, &kwin_virtual);
        if (remote < 0) { packet("END1", NULL, 0); uint32_t ack; bulk(in_ep,&ack,4); goto done; }
    }
    int stream[2];
    pid_t pid = encoder(&o, remote, node, kwin_virtual, stream);
    if (pid < 0) { perror("encoder"); goto done; }
    rc = stream_video(stream[0], o.limit);
    close(stream[0]);
    kill(pid, SIGTERM);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
done:
    if (remote >= 0) close(remote);
    close_portal();
    if (interface >= 0) libusb_release_interface(device, interface);
    if (device) libusb_close(device);
    libusb_exit(NULL);
    return rc;
}
