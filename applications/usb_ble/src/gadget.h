#pragma once

#ifndef BLE_FFS_MOUNT
#define BLE_FFS_MOUNT "/dev/ffs-ble"
#endif

/* Hold the plugin lock throughout. Write ep0 descriptors before binding,
 * then unbind before joining endpoint threads and tearing down FunctionFS. */
int gadget_prepare(void);
int gadget_bind_udc(void);
void gadget_unbind_udc(void);
int gadget_frame_number(void); /* -1 when unavailable */
void gadget_teardown_all(void);
