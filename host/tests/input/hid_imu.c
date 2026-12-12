/* host/hid_imu.h: the device table (the Deck, the Steam Controller, the DualSense, nothing else), the family names, and
   hid_imu_over_pad: the builder's reader of a controller's own sensors or SDL's pad, by whose input is newer. */
#include <stdio.h>
#include <string.h>
#include "hid_imu.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    /* the device table */
    CHECK(hid_imu_family(0x28DE, 0x1205) == HID_IMU_DECK);
    for (unsigned pid = 0x1302; pid <= 0x1305; pid++) CHECK(hid_imu_family(0x28DE, pid) == HID_IMU_TRITON);
    CHECK(hid_imu_family(0x28DE, 0x11FF) < 0);    /* Steam's stand-in pad, when it does not say what it stands for */
    CHECK(hid_imu_family(0x28DE, 0x1102) < 0);    /* the 2015 Steam Controller: another report, not read */
    CHECK(hid_imu_family(0x054C, 0x0CE6) == HID_IMU_DUALSENSE && hid_imu_family(0x054C, 0x0DF2) == HID_IMU_DUALSENSE);
    CHECK(hid_imu_family(0x054C, 0x09CC) < 0);    /* a DualShock 4: not a family yet */
    CHECK(hid_imu_family(0, 0) < 0);
    for (int i = 0; i < HID_IMU_DEVICES; i++)
        CHECK(hid_imu_devices[i].family < HID_IMU_FAMILIES && hid_imu_family_name(hid_imu_devices[i].family)[0] == 't');
    CHECK(!strcmp(hid_imu_family_name(HID_IMU_TRITON), "the Steam Controller"));
    CHECK(!strcmp(hid_imu_family_name(-1), "a controller"));
    /* the builder's numbers: bit n of the families wanted, the family read */
    CHECK(HID_IMU_DECK == 0 && HID_IMU_TRITON == 1 && HID_IMU_DUALSENSE == 2 && HID_IMU_FAMILIES == 3);
    /* the reader's controller or SDL's pad */
    CHECK(!hid_imu_over_pad(0, 0, 0, 0, 0));                    /* no reading: never */
    CHECK(hid_imu_over_pad(1, 0, 0, 0, 0));                     /* no pad with sensors: the reader */
    CHECK(!hid_imu_over_pad(1, 1, 0, 0, 5000));                 /* nothing moved on the reader's yet: the pad */
    CHECK(hid_imu_over_pad(1, 1, 0, 7000, 5000));               /* the reader's controller picked up after the pad */
    CHECK(!hid_imu_over_pad(1, 1, 0, 5000, 7000));              /* the pad used after it */
    CHECK(!hid_imu_over_pad(1, 1, 0, 5000, 5000));              /* a tie: the pad keeps it */
    CHECK(!hid_imu_over_pad(1, 1, 1, 7000, 5000));              /* a pad SDL reads: SDL's, no taking turns */
    CHECK(!hid_imu_over_pad(1, 1, 1, 5000 + 2000000000LL, 5000)); /* a pad SDL reads, a grip pressed 2 s later (a button
                                                                    SDL's pad doesn't count): still SDL's */
    CHECK(hid_imu_over_pad(1, 0, 1, 7000, 5000));               /* (no pad: the reader) */
    puts("ok");
    return 0;
}
