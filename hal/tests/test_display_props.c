#include <assert.h>

#include "../src/hal_display.c"

static const char *property_names[] = {
    "FB_ID", "CRTC_ID", "SRC_X", "SRC_Y", "SRC_W", "SRC_H",
    "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H", "alpha", "zpos"
};
static uint32_t alpha_flags, zpos_flags;
static bool written[12];

drmModeObjectPropertiesPtr drmModeObjectGetProperties(int fd, uint32_t id,
                                                     uint32_t type)
{
    (void)fd;
    (void)id;
    assert(type == DRM_MODE_OBJECT_PLANE);
    drmModeObjectPropertiesPtr props = calloc(1, sizeof(*props));
    assert(props);
    props->count_props = 12;
    props->props = calloc(12, sizeof(*props->props));
    props->prop_values = calloc(12, sizeof(*props->prop_values));
    assert(props->props && props->prop_values);
    for (uint32_t i = 0; i < 12; i++)
        props->props[i] = i + 1;
    return props;
}

drmModePropertyPtr drmModeGetProperty(int fd, uint32_t id)
{
    (void)fd;
    assert(id >= 1 && id <= 12);
    drmModePropertyPtr prop = calloc(1, sizeof(*prop));
    assert(prop);
    prop->prop_id = id;
    prop->flags = DRM_MODE_PROP_RANGE |
                  (id == 11 ? alpha_flags : id == 12 ? zpos_flags : 0);
    snprintf(prop->name, sizeof(prop->name), "%s", property_names[id - 1]);
    return prop;
}

int drmModeAtomicAddProperty(drmModeAtomicReqPtr req, uint32_t object_id,
                             uint32_t property_id, uint64_t value)
{
    (void)value;
    assert(req && object_id == 42);
    assert(property_id >= 1 && property_id <= 12);
    written[property_id - 1] = true;
    return 1;
}

int drmModeAtomicCommit(int fd, const drmModeAtomicReqPtr req, uint32_t flags,
                        void *user_data)
{
    (void)fd;
    (void)flags;
    (void)user_data;
    assert(req);
    if (((alpha_flags & DRM_MODE_PROP_IMMUTABLE) && written[10]) ||
        ((zpos_flags & DRM_MODE_PROP_IMMUTABLE) && written[11])) {
        errno = EINVAL;
        return -1;
    }
    for (int i = 0; i < 10; i++)
        assert(written[i]);
    return 0;
}

static void check_mount(uint32_t alpha, uint32_t zpos)
{
    hal_display_t display = {0};
    hal_buffer_t buffer = {.fb_id = 7, .width = 720, .height = 1280};
    bool alpha_writable = !(alpha & DRM_MODE_PROP_IMMUTABLE);
    bool zpos_writable = !(zpos & DRM_MODE_PROP_IMMUTABLE);
    alpha_flags = alpha;
    zpos_flags = zpos;
    display.plane_ids[2] = 42;
    display.crtc_id = 3;
    pthread_mutex_init(&display.commit_mutex, NULL);
    assert(hal_display_discover_plane_props(&display, 2) == 0);
    assert(display.plane_props[2].alpha == (alpha_writable ? 11 : 0));
    assert(display.plane_props[2].zpos == (zpos_writable ? 12 : 0));

    memset(written, 0, sizeof(written));
    assert(hal_display_mount_layer(&display, 2, 0, 0, &buffer) == 0);
    assert(written[11] == zpos_writable);
    assert(!written[10]);

    memset(written, 0, sizeof(written));
    assert(hal_display_mount_layer_alpha(&display, 2, 0, 0, &buffer, 128) == 0);
    assert(written[10] == alpha_writable && written[11] == zpos_writable);
    pthread_mutex_destroy(&display.commit_mutex);
}

int main(void)
{
    check_mount(0, DRM_MODE_PROP_IMMUTABLE);
    check_mount(DRM_MODE_PROP_IMMUTABLE, DRM_MODE_PROP_IMMUTABLE);
    check_mount(DRM_MODE_PROP_IMMUTABLE, 0);
    check_mount(0, 0);
    puts("display property regression passed");
    return 0;
}
