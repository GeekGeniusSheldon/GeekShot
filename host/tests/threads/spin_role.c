/* hos_thread.c's hos_spin_ns: HOS_SPIN_US on the frame's serial threads, HOS_SPIN_OTHER_US (5 us, at most HOS_SPIN_US)
   on the others above 6 processors; with 6 or fewer, one spin for all unless HOS_SPIN_OTHER_US is set. */
#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
typedef struct HosThread { int serial; } HosThread;
static HosThread me;
static HosThread *hos_self(void) { return &me; }
static int threads;
static int process_threads(void) { return threads; }
#include "cut/spin_role.inc"

int spin_role_case(int64_t serial_ns, int64_t other_ns, int procs) {
    threads = procs;
    CHECK(serial_name("sead::MainThread") && serial_name("MainThread") && serial_name("Presentation Thread"));
    CHECK(!serial_name("ModuleSystemWorker1") && !serial_name("BaseProcExecutor0") && !serial_name("Presentation"));
    CHECK(!hos_thread_serial(NULL));
    for (int i = 0; i < 2; i++) {   /* (read once: the same answer again) */
        me.serial = 1;
        CHECK(hos_spin_ns() == serial_ns);
        me.serial = 0;
        CHECK(hos_spin_ns() == other_ns);
    }
    return 0;
}
