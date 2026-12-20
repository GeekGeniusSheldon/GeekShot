/* hos.h for host/mouse_native.c (mouse_native.c): a made-up heap. */
#pragma once
#include <stdint.h>
#include <stddef.h>
extern uint8_t *fake_heap;
#define HOS_HEAP_BASE 0x1000000000ULL
#define GP(a) ((void *)(fake_heap + ((uint64_t)(a) - HOS_HEAP_BASE)))
#define G64(a) (*(uint64_t *)GP(a))
#define HOS_GUEST_SPACE (1ULL << 39)
extern uint64_t hos_heap_size;
void hos_log(const char *fmt, ...);
int64_t hos_now_ns(void);
int hos_gyro_aim_take_camera_turn(void);
