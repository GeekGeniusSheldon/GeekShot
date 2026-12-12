/* A stand-in for the runtime's a64.h (INCLUDES "${REPO}/tests/support/a64_stub"), for checks that compile host/hos.h's
   users: the guest's memory is the check's test_guest array, its first byte at guest address TEST_GUEST_BASE. */
#ifndef A64_H
#define A64_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#ifndef TEST_GUEST_BASE
#define TEST_GUEST_BASE 0
#endif
typedef struct { uint64_t x[32]; } Ctx;
#ifdef __cplusplus
extern "C" unsigned char test_guest[];
#else
extern unsigned char test_guest[];
#endif
#define A64_PTR(a) (test_guest + ((uint64_t)(a) - (uint64_t)TEST_GUEST_BASE))
#endif
