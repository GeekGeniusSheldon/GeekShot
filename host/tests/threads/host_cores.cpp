// The cores the game sees (host/hos_thread.c hos_cores) with host_cores at Auto: 8 on a PC of 8 logical processors or
// more, else a Switch 2 application's 6 (#2876); a game set up for more over either; host_cores 1 to 8 over everything.
// Each case a process of its own (hos_cores reads once).
#include "self_run.h"
#include <sstream>
static int setting, game_cores;
static long nproc;
#define HOS_SETTING_START(field, otherwise) setting
static int hos_game_cores(void) { return game_cores; }
#ifdef _WIN32
#define ALL_PROCESSOR_GROUPS 0xffff
static unsigned long fake_active_processors(unsigned short group) { return group == ALL_PROCESSOR_GROUPS ? (unsigned long)nproc : 0; }
#define GetActiveProcessorCount fake_active_processors
#else
#include <unistd.h>
static long fake_sysconf(int name) { return name == _SC_NPROCESSORS_ONLN ? nproc : -1; }
#define sysconf fake_sysconf
#endif
#include "cut/host_cores.inc"
static int run_case(const char* name) {
    std::istringstream(name) >> setting >> game_cores >> nproc;
    return hos_cores();
}

TEST_CASE("host_cores, the game's count and the PC's processors") {
    const struct { const char* run; int want; } cases[] = {{"0 0 16", 8}, {"0 0 8", 8}, {"0 0 7", 6}, {"0 0 4", 6},
                                                          {"0 7 16", 7}, {"3 0 16", 3}, {"3 7 4", 3}, {"9 0 4", 6}};
    for (auto c : cases) {
        CAPTURE(c.run);
        CHECK(run_self(c.run).status == c.want);
    }
}
LS_SELF_MAIN(run_case)
