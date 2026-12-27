#include "gadget.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef SYSFS_ROOT
#define SYSFS_ROOT "/sys"
#endif
#define CONFIGFS SYSFS_ROOT "/kernel/config"
#define UDC_ROOT SYSFS_ROOT "/class/udc"
#define GROOT CONFIGFS "/usb_gadget/g1"
#define STRINGS GROOT "/strings/0x409"
#define CONFIG GROOT "/configs/c.1"
#define FUNCTION GROOT "/functions/ffs.ble"

static bool created, mount_dir_created, mounted, bound;
static int frame_fd = -1;

static int write_attr(const char *path, const char *value) {
    FILE *f = fopen(path, "w");
    if (f) {
        int rc = fputs(value, f);
        if (fclose(f) == 0 && rc >= 0) return 0;
    }
    perror(path);
    return -1;
}

static int make_dir(const char *path) {
    if (!mkdir(path, 0755)) return 0;
    perror(path);
    return -1;
}

int gadget_prepare(void) {
    if (access(CONFIGFS "/usb_gadget", F_OK) &&
        mount("none", CONFIGFS, "configfs", 0, NULL) && errno != EBUSY) {
        perror("ble: mount configfs");
        return -1;
    }
    /* The manager removes its gadget before granting the lock holder access.
     * Never take over or tear down an existing g1. */
    if (make_dir(GROOT)) return -1;
    created = true;
    if (write_attr(GROOT "/idVendor", "0x1D6B") ||
        write_attr(GROOT "/idProduct", "0x0207") ||
        write_attr(GROOT "/bcdUSB", "0x0200") ||
        write_attr(GROOT "/bcdDevice", "0x0100") ||
        write_attr(GROOT "/bDeviceClass", "0xe0") ||
        write_attr(GROOT "/bDeviceSubClass", "1") ||
        write_attr(GROOT "/bDeviceProtocol", "1") ||
        make_dir(STRINGS) ||
        write_attr(STRINGS "/manufacturer", "Rhodes Island") ||
        write_attr(STRINGS "/product", "ePass BLE Adapter") ||
        write_attr(STRINGS "/serialnumber", "\n") ||
        make_dir(CONFIG) ||
        make_dir(CONFIG "/strings/0x409") ||
        write_attr(CONFIG "/strings/0x409/configuration", "Conf 1") ||
        write_attr(CONFIG "/MaxPower", "120") ||
        make_dir(FUNCTION)) goto fail;

    if (symlink(FUNCTION, CONFIG "/ffs.ble")) {
        perror("ble: link ffs.ble");
        goto fail;
    }
    if (!access(GROOT "/os_desc", F_OK) && write_attr(GROOT "/os_desc/use", "0"))
        goto fail;
    mount_dir_created = !mkdir(BLE_FFS_MOUNT, 0755);
    if (!mount_dir_created && errno != EEXIST) {
        perror(BLE_FFS_MOUNT);
        goto fail;
    }
    if (mount("ble", BLE_FFS_MOUNT, "functionfs", 0, NULL)) {
        perror("ble: mount functionfs");
        goto fail;
    }
    mounted = true;
    return 0;

fail:
    gadget_teardown_all();
    return -1;
}

int gadget_bind_udc(void) {
    if (!mounted || bound) return -1;
    for (int i = 0; i < 3; ++i) {
        DIR *d = opendir(UDC_ROOT);
        if (!d) {
            perror(UDC_ROOT);
            return -1;
        }
        struct dirent *e;
        do {
            e = readdir(d);
        } while (e && e->d_name[0] == '.');
        if (!e) {
            closedir(d);
            fprintf(stderr, "ble: no UDC in " UDC_ROOT "\n");
            return -1;
        }
        if (!write_attr(GROOT "/UDC", e->d_name)) {
            char path[sizeof(UDC_ROOT "//frame_number") + sizeof(e->d_name)];
            snprintf(path, sizeof(path), UDC_ROOT "/%s/frame_number", e->d_name);
            frame_fd = open(path, O_RDONLY | O_CLOEXEC);
            bound = true;
        }
        closedir(d);
        if (bound) return 0;
        if (i < 2) usleep(200000);
    }
    return -1;
}

int gadget_frame_number(void) {
    if (frame_fd < 0) return -1;
    char text[32];
    ssize_t n = pread(frame_fd, text, sizeof(text) - 1, 0);
    if (n <= 0) return -1;
    text[n] = '\0';
    int frame;
    return sscanf(text, "%d", &frame) == 1 ? frame : -1;
}

void gadget_unbind_udc(void) {
    if (frame_fd >= 0) close(frame_fd);
    frame_fd = -1;
    /* Unbinding wakes blocked endpoint reads and writes with ESHUTDOWN. */
    if (bound && !write_attr(GROOT "/UDC", "\n")) bound = false;
}

void gadget_teardown_all(void) {
    if (!created) return;
    gadget_unbind_udc();
    if (mounted && umount(BLE_FFS_MOUNT)) perror("ble: unmount functionfs");
    if (mount_dir_created) rmdir(BLE_FFS_MOUNT);
    unlink(CONFIG "/ffs.ble");
    rmdir(FUNCTION);
    rmdir(CONFIG "/strings/0x409");
    rmdir(CONFIG);
    rmdir(STRINGS);
    if (rmdir(GROOT)) perror("ble: remove " GROOT);
    created = mount_dir_created = mounted = bound = false;
}
