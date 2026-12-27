/* Use a private tree for every path. Only kernel-created directories,
 * attribute lifetimes and mount operations need to be simulated. */
#include <assert.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

static int config_mkdir(const char *, mode_t);
static int config_rmdir(const char *);
static int fake_mount(const char *, const char *, const char *, unsigned long, const void *);
static int fake_umount(const char *);

#define SYSFS_ROOT "."
#define BLE_FFS_MOUNT "ffs-ble"
#define mkdir config_mkdir
#define rmdir config_rmdir
#define mount fake_mount
#define umount fake_umount
#include "../src/gadget.c"
#undef mkdir
#undef rmdir
#undef mount
#undef umount

static bool reject_mount, ffs_active;

static void check_attr(const char *path, const char *expected) {
    char buf[64] = { 0 };
    FILE *f = fopen(path, "r");
    assert(f && fread(buf, 1, sizeof(buf), f) == strlen(expected));
    assert(!fclose(f) && !strcmp(buf, expected));
}

static int config_mkdir(const char *path, mode_t mode) {
    if (mkdir(path, mode)) return -1;
    if (!strcmp(path, GROOT)) {
        assert(!mkdir(GROOT "/strings", mode));
        assert(!mkdir(GROOT "/configs", mode));
        assert(!mkdir(GROOT "/functions", mode));
        assert(!mkdir(GROOT "/os_desc", mode));
    }
    if (!strcmp(path, CONFIG)) assert(!mkdir(CONFIG "/strings", mode));
    return 0;
}

static int config_rmdir(const char *path) {
    assert(!ffs_active);
    DIR *d = opendir(path);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d))) {
        struct stat st;
        assert(!fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW));
        if (S_ISREG(st.st_mode)) assert(!unlinkat(dirfd(d), e->d_name, 0));
    }
    closedir(d);
    if (!strcmp(path, CONFIG)) assert(!rmdir(CONFIG "/strings"));
    if (!strcmp(path, GROOT)) {
        assert(!rmdir(GROOT "/strings") && !rmdir(GROOT "/configs"));
        assert(!rmdir(GROOT "/functions") && !config_rmdir(GROOT "/os_desc"));
    }
    return rmdir(path);
}

static int fake_mount(const char *src, const char *dest, const char *type,
                      unsigned long flags, const void *data) {
    assert(!flags && !data);
    if (!strcmp(type, "configfs")) {
        assert(!strcmp(src, "none") && !strcmp(dest, CONFIGFS));
        return mkdir(CONFIGFS "/usb_gadget", 0755);
    }
    assert(!strcmp(type, "functionfs") && !strcmp(src, "ble"));
    assert(!strcmp(dest, BLE_FFS_MOUNT) && !access(dest, F_OK) && !ffs_active);
    char target[128] = { 0 };
    assert(readlink(CONFIG "/ffs.ble", target, sizeof(target)) == sizeof(FUNCTION) - 1);
    assert(!strcmp(target, FUNCTION) && !access(FUNCTION, F_OK));
    if (reject_mount) {
        errno = EBUSY;
        return -1;
    }
    ffs_active = true;
    return 0;
}

static int fake_umount(const char *dest) {
    assert(ffs_active && !strcmp(dest, BLE_FFS_MOUNT));
    if (!access(GROOT "/UDC", F_OK)) check_attr(GROOT "/UDC", "\n");
    ffs_active = false;
    return 0;
}

static void session(void) {
    assert(!gadget_prepare() && ffs_active);
    check_attr(GROOT "/idVendor", "0x1D6B");
    check_attr(GROOT "/idProduct", "0x0207");
    check_attr(GROOT "/bcdUSB", "0x0200");
    check_attr(GROOT "/bcdDevice", "0x0100");
    check_attr(GROOT "/bDeviceClass", "0xe0");
    check_attr(GROOT "/bDeviceSubClass", "1");
    check_attr(GROOT "/bDeviceProtocol", "1");
    check_attr(STRINGS "/manufacturer", "Rhodes Island");
    check_attr(STRINGS "/product", "ePass BLE Adapter");
    check_attr(STRINGS "/serialnumber", "\n");
    check_attr(CONFIG "/strings/0x409/configuration", "Conf 1");
    check_attr(CONFIG "/MaxPower", "120");
    check_attr(GROOT "/os_desc/use", "0");
    assert(gadget_frame_number() == -1 && gadget_bind_udc() == -1);
    assert(!mkdir(UDC_ROOT "/mock", 0755));
    const char *frame = UDC_ROOT "/mock/frame_number";
    assert(!write_attr(frame, "123\n") && !gadget_bind_udc());
    check_attr(GROOT "/UDC", "mock");
    assert(gadget_frame_number() == 123);
    assert(!write_attr(frame, "0\n") && gadget_frame_number() == 0);
    assert(!write_attr(frame, "invalid") && gadget_frame_number() == -1);
    gadget_unbind_udc();
    check_attr(GROOT "/UDC", "\n");
    assert(!unlink(frame) && gadget_frame_number() == -1);
    assert(!gadget_bind_udc() && gadget_frame_number() == -1);
    gadget_teardown_all();
    assert(!ffs_active && access(GROOT, F_OK) && access(BLE_FFS_MOUNT, F_OK));
    assert(!rmdir(UDC_ROOT "/mock"));
}

int main(void) {
    char tmp[] = "/tmp/usb-ble-gadget.XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    assert(!mkdir("kernel", 0755) && !mkdir(CONFIGFS, 0755));
    assert(!mkdir("class", 0755) && !mkdir(UDC_ROOT, 0755));
    for (int i = 0; i < 3; ++i) {
        session();
        /* A failed mount must not unmount or delete a pre-existing path. */
        assert(!mkdir(BLE_FFS_MOUNT, 0755));
        reject_mount = true;
        assert(gadget_prepare() == -1);
        gadget_teardown_all();
        assert(access(GROOT, F_OK) && !rmdir(BLE_FFS_MOUNT));
        reject_mount = false;
        /* Another owner's gadget must survive even unconditional cleanup. */
        assert(!mkdir(GROOT, 0755) && !write_attr(GROOT "/UDC", "other"));
        assert(gadget_prepare() == -1);
        gadget_teardown_all();
        check_attr(GROOT "/UDC", "other");
        assert(!unlink(GROOT "/UDC") && !rmdir(GROOT));
    }
    assert(!rmdir(UDC_ROOT) && !rmdir("class"));
    assert(!rmdir(CONFIGFS "/usb_gadget") && !rmdir(CONFIGFS) && !rmdir("kernel"));
    assert(!chdir("/") && !rmdir(tmp));
    puts("PASS: BLE gadget descriptors, binding, frame polling, cleanup and ownership");
    return 0;
}
