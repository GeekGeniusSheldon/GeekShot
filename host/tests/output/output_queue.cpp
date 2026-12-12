// The output preview's idle marker (host/nvn_native.c, cut): the window and generation a queue's presentation thread saw are
// believed at its wait only for that queue and its life, so a candidate seen on one queue never authorises another's recovery.
#include <stdint.h>
#include <stddef.h>
#include "check.h"
#define _Thread_local thread_local
typedef struct { int held; } SRWLOCK;
static void AcquireSRWLockExclusive(SRWLOCK *s) { CHECK((!s->held)); s->held = 1; }
static void ReleaseSRWLockExclusive(SRWLOCK *s) { CHECK((s->held)); s->held = 0; }
static uint64_t h2g(uint64_t o) { return o; }
static SRWLOCK detached_idle_lock;
static const int *detached_idle_queue_length;
static SRWLOCK *detached_idle_queue_lock;
static const unsigned *detached_idle_queue_life;
static unsigned detached_idle_queue_instance;
static uint64_t detached_idle_window, detached_idle_generation;
static _Thread_local SRWLOCK *detached_received_queue, *detached_last_present_queue;
static _Thread_local unsigned detached_received_instance, detached_last_present_instance;
static _Thread_local uint64_t detached_last_present_window, detached_last_present_generation;
#include "cut/output_queue_received.inc"
static void observe(uint64_t o, uint64_t preview) {
#include "cut/output_queue_record.inc"
}

TEST_CASE("the native wait marker refuses another queue and a new life of the same one") {
    SRWLOCK a = {0}, b = {0};
    unsigned life_a = 4, life_b = 4;
    int empty = 0;
    // Initial stock authority cannot be borrowed by a second queue.
    nvn_detached_present_received(&a, life_a);
    observe(1280, 0);
    nvn_detached_present_wait(&empty, &a, &life_a);
    CHECK((detached_idle_window == 1280 && !detached_idle_generation));
    CHECK((detached_idle_queue_length == &empty && detached_idle_queue_lock == &a && detached_idle_queue_life == &life_a));
    nvn_detached_present_wait(&empty, &b, &life_b);
    CHECK((!detached_idle_window && !detached_idle_generation));
    // A candidate observed from A cannot authorize recovery under B or a reused A.
    observe(1024, 7);
    nvn_detached_present_wait(&empty, &a, &life_a);
    CHECK((detached_idle_window == 1024 && detached_idle_generation == 7));
    nvn_detached_present_wait(&empty, &b, &life_b);
    CHECK((!detached_idle_window && !detached_idle_generation));
    ++life_a;
    nvn_detached_present_wait(&empty, &a, &life_a);
    CHECK((!detached_idle_window && !detached_idle_generation));
    nvn_detached_present_received(&b, life_b);
    nvn_detached_present_wait(&empty, &b, &life_b);
    CHECK((!detached_idle_window && !detached_idle_generation));
    observe(1024, 7);
    nvn_detached_present_wait(&empty, &b, &life_b);
    CHECK((detached_idle_window == 1024 && detached_idle_generation == 7));
    nvn_detached_present_wait(NULL, NULL, NULL);
    CHECK((!detached_idle_window && !detached_idle_generation));
    CHECK((!detached_idle_queue_length && !detached_idle_queue_lock && !detached_idle_queue_life));
}
