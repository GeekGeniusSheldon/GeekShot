/* (longshot, issue 4440) What the PC itself is doing: how fast its processor runs, how busy it is, paging, memory and power
   (host/pc_state.c). For the log's line about a slow stretch (host/slow_stretch.c) and the profiling mode's cpu.csv
   (host/profiling.c). Numbers about the PC only: no names, no paths. */
#ifndef HOS_PC_STATE_H
#define HOS_PC_STATE_H
#include <stdint.h>

enum {
    PC_SPEED,        /* the processors' real speed, % of the nominal one (over 100: boost), Windows' figure for
                        all of them: mostly that of the ones that work; it still falls on a PC with little to do */
    PC_BUSY,         /* all the PC's processors, % busy, every program */
    PC_GAME,         /* the game's part of all the PC's processors, % */
    PC_FAULTS,       /* the game's page faults a second, those served from memory and those from the disk */
    PC_DISK_IN,      /* memory pages read from the disk, MB a second, every program: memory paged back in, and files read */
    PC_FREE_MB,      /* memory free to use, MB */
    PC_GAME_MB,      /* the game's memory that is in RAM, MB */
    PC_VALUES
};
#define PC_UNKNOWN (-1.0)
/* v: the values above, the rates over the time since the reading before; each PC_UNKNOWN where the system does not say, and the
   rates in a first reading. plugged_in: 1, 0 on battery, -1 not known. power_mode: Windows' effective one, -1 not known */
typedef struct PcReading {
    double v[PC_VALUES];
    int64_t game_cpu_ns;   /* the processor time the game has used so far */
    int plugged_in, power_mode;
} PcReading;
/* A reader's own state, zeroed before the first reading; used by one thread */
typedef struct PcReader {
    int opened;
    void *query, *speed, *busy, *pages_in, *collect, *value;   /* (Windows' performance counters and their calls; NULL: not there) */
    int64_t at_ns, game_cpu_ns;
    uint32_t faults;
} PcReader;

/* One reading. The first opens the system's counters, which takes a fifth of a second; the others about a millisecond, under half of it
   processor time (Windows 11): for a thread of its own, about once a second */
void pc_state_read(PcReader *r, PcReading *out);

/* Windows' effective power mode by name (EFFECTIVE_POWER_MODE) */
static inline const char *pc_power_mode_name(int mode) {
    static const char *const names[] = {"battery saver", "better battery", "balanced", "high performance", "best performance"};
    return mode >= 0 && mode < (int)(sizeof names / sizeof names[0]) ? names[mode] : "not known";
}
#endif
