/* (longshot) A controller's own gyroscope and accelerometer, read by the builder from its HID device when Steam Input's
   stand-in pad, which has none, is what SDL opens (build_core::hid_imu; the game asks for it on the pads' connection,
   game_builder_hid_imu, and opens no hidraw node). What host/pad_sdl.c needs of it: the families, their USB ids and
   names, and the choice between SDL's pad and the reader's controller. The families' numbers are the wire's (bit n of
   the families wanted, the family read), and the table is build_core::hid_imu's DEVICES.

   - The Steam Deck's built-in controls (HID_IMU_DECK): their sensors turned on, the setting put back at the end.
   - The Steam Controller (2026) (HID_IMU_TRITON), on a cable, over Bluetooth or through its receiver: its sensors turned
     on when Steam's layout leaves them off (HOS_STEAM_CONTROLLER_IMU_ON=0 leaves them), never off again (Steam's).
   - The DualSense (and Edge) (HID_IMU_DUALSENSE): read only.

   Pure (no I/O): host/tests/input/hid_imu.c compiles it as it is. */

#pragma once
#include <stdint.h>

/* the families: the kinds of controller whose report the builder's reader knows */
enum { HID_IMU_DECK, HID_IMU_TRITON, HID_IMU_DUALSENSE, HID_IMU_FAMILIES };

typedef struct {
    uint16_t vendor, product;
    uint8_t family;
} HidImuDevice;

/* The controllers by their USB ids, as SDL's usb_ids.h has them */
static const HidImuDevice hid_imu_devices[] = {
    {0x28DE, 0x1205, HID_IMU_DECK},        /* the Steam Deck's built-in controls (LCD and OLED alike) */
    {0x28DE, 0x1302, HID_IMU_TRITON},      /* the Steam Controller (2026) on a cable */
    {0x28DE, 0x1303, HID_IMU_TRITON},      /* over Bluetooth */
    {0x28DE, 0x1304, HID_IMU_TRITON},      /* through its wireless receiver (Proteus) */
    {0x28DE, 0x1305, HID_IMU_TRITON},      /* through its wireless receiver (Nereid) */
    {0x054C, 0x0CE6, HID_IMU_DUALSENSE},   /* Sony's DualSense, on a cable or over Bluetooth */
    {0x054C, 0x0DF2, HID_IMU_DUALSENSE},   /* the DualSense Edge */
};
#define HID_IMU_DEVICES ((int)(sizeof hid_imu_devices / sizeof hid_imu_devices[0]))

/* The family of a controller by its USB ids, -1 for one the reader does not know */
static inline int hid_imu_family(unsigned vendor, unsigned product) {
    for (int i = 0; i < HID_IMU_DEVICES; i++)
        if (hid_imu_devices[i].vendor == vendor && hid_imu_devices[i].product == product) return hid_imu_devices[i].family;
    return -1;
}

/* the name a family's controller goes by in the log and the menu */
static inline const char *hid_imu_family_name(int family) {
    return family == HID_IMU_DECK ? "the Steam Deck's built-in controls"
         : family == HID_IMU_TRITON ? "the Steam Controller"
         : family == HID_IMU_DUALSENSE ? "the DualSense"
         : "a controller";
}

/* Whether the reader's controller is read over a pad SDL reads the sensors of (host/pad_sdl.c): when the reader has a
   reading and there is no such pad, or the reader's controller had its own buttons or sticks moved after the pad was
   last used (both on the pad poll's clock). A tie stays with the pad: it keeps its motion until another controller is
   picked up. A controller SDL reads too (same: the builder found a pad SDL opened, with its sensors on, on the reader's
   node) is SDL's, so the two don't take turns on one controller. Not by time: the reader's signature has buttons
   SDL's pad doesn't count (a Steam Controller's grips and trackpad clicks), so one controller's grip pressed would read
   as another controller picked up, and back at its next face button. Not by kind either: a second controller of the
   pad's kind on another node is another controller, picked up by its own input as any other. (Windows' SDL opens a
   Steam Controller itself, its gyro its own, beside Steam's stand-in pads; a DualSense picked up then is read by the
   builder.) */
static inline int hid_imu_over_pad(int hid_ok, int pad, int same, int64_t hid_input_ns, int64_t pad_used_ns) {
    return hid_ok && (!pad || (!same && hid_input_ns > pad_used_ns));
}
