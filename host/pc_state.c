/* (longshot, issue 4440) The PC's own state, read once a second at most (host/pc_state.h). Windows: its performance counters
   (pdh.dll) for the processors' speed and load and the pages read, plain calls for the rest; nothing here needs an administrator.
   Elsewhere: the game's processor time and the memory, the rest not known. */
#include "pc_state.h"
#include "hos.h"
#include <stdio.h>
#include <string.h>
#include <windows.h>   /* (host/posix's elsewhere) */
#ifdef _WIN32
#include <pdh.h>

static uint64_t filetime(FILETIME t) { return ((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime; }
static int64_t game_cpu_ns(void) {
    FILETIME c, e, k, u;
    return GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u) ? (int64_t)((filetime(k) + filetime(u)) * 100) : 0;
}

/* ---- the performance counters: from System32's pdh.dll, by their English names on any Windows language. A PC without them
   (their registry damaged, or refused in the sandbox) leaves their values not known.
   The load comes from the object the speed is in, not GetSystemTimes: each reading of all the processors takes about 15 us from
   every one of them, so there is one. Pages Input, not Page Reads, which counts a read of many pages as one */
typedef PDH_STATUS(WINAPI *Collect)(PDH_HQUERY);
typedef PDH_STATUS(WINAPI *Value)(PDH_HCOUNTER, DWORD, LPDWORD, PPDH_FMT_COUNTERVALUE);
static void counters_open(PcReader *r) {
    HMODULE pdh = LoadLibraryExA("pdh.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!pdh) return;
    PDH_STATUS(WINAPI *open)(LPCWSTR, DWORD_PTR, PDH_HQUERY *) = (void *)GetProcAddress(pdh, "PdhOpenQueryW");
    PDH_STATUS(WINAPI *add)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER *) = (void *)GetProcAddress(pdh, "PdhAddEnglishCounterW");
    r->collect = (void *)GetProcAddress(pdh, "PdhCollectQueryData");
    r->value = (void *)GetProcAddress(pdh, "PdhGetFormattedCounterValue");
    PDH_HQUERY q = NULL;
    if (!open || !add || !r->collect || !r->value || open(NULL, 0, &q)) return;
    PDH_HCOUNTER speed = NULL, busy = NULL, pages = NULL;
    if (!add(q, L"\\Processor Information(_Total)\\% Processor Performance", 0, &speed)) r->speed = speed;
    if (!add(q, L"\\Processor Information(_Total)\\% Processor Time", 0, &busy)) r->busy = busy;
    if (!add(q, L"\\Memory\\Pages Input/sec", 0, &pages)) r->pages_in = pages;
    r->query = q;
}
static double counter(const PcReader *r, void *c) {
    PDH_FMT_COUNTERVALUE v;
    if (!c || ((Value)r->value)((PDH_HCOUNTER)c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, NULL, &v) || v.doubleValue < 0) return PC_UNKNOWN;
    return v.doubleValue;
}

/* ---- the power mode (Settings > Power): Windows calls back with the one now, then at each change. Windows 10 1809 and later;
   version 1 of the call: the player's choice, not the game mode Windows puts over it */
static int power_mode = -1;   /* (atomic relaxed) */
static VOID WINAPI power_mode_changed(int mode, VOID *context) {
    (void)context;
    __atomic_store_n(&power_mode, mode, __ATOMIC_RELAXED);
}
static void power_mode_watch(void) {
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return;
    HMODULE lib = LoadLibraryExA("powrprof.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HRESULT(WINAPI *watch)(ULONG, VOID(WINAPI *)(int, VOID *), VOID *, VOID **) =
        lib ? (void *)GetProcAddress(lib, "PowerRegisterForEffectivePowerModeNotifications") : NULL;
    static VOID *registration;   /* (kept for the whole run) */
    if (watch) watch(1, power_mode_changed, NULL, &registration);
}

static void memory(PcReading *out, uint32_t *faults) {
    typedef struct {   /* (PROCESS_MEMORY_COUNTERS_EX, taken from kernel32 as host/mkw_glue.c does: no psapi) */
        DWORD cb, PageFaultCount;
        SIZE_T PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage,
            QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage, PrivateUsage;
    } Counters;
    BOOL(WINAPI *read)(HANDLE, Counters *, DWORD) = (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo");
    Counters m;
    memset(&m, 0, sizeof m);
    m.cb = sizeof m;
    if (read && read(GetCurrentProcess(), &m, sizeof m)) {
        out->v[PC_GAME_MB] = m.WorkingSetSize / 1048576.0;
        *faults = m.PageFaultCount;
    }
    MEMORYSTATUSEX ms = {.dwLength = sizeof ms};
    if (GlobalMemoryStatusEx(&ms)) out->v[PC_FREE_MB] = ms.ullAvailPhys / 1048576.0;
}

void pc_state_read(PcReader *r, PcReading *out) {
    if (!r->opened) r->opened = 1, counters_open(r), power_mode_watch();
    for (int i = 0; i < PC_VALUES; i++) out->v[i] = PC_UNKNOWN;
    uint32_t faults = r->faults;
    memory(out, &faults);
    if (r->query && !((Collect)r->collect)((PDH_HQUERY)r->query)) {   /* (a first reading has no rates: PdhGetFormattedCounterValue says so) */
        out->v[PC_SPEED] = counter(r, r->speed);
        if (!(out->v[PC_SPEED] > 0)) out->v[PC_SPEED] = PC_UNKNOWN;   /* (a 0 now and then: no reading, not a stopped processor) */
        out->v[PC_BUSY] = counter(r, r->busy);
        const double pages = counter(r, r->pages_in);
        if (pages >= 0) out->v[PC_DISK_IN] = pages * 4096 / 1048576;
    }
    const int64_t at = hos_now_ns();
    out->game_cpu_ns = game_cpu_ns();
    if (r->at_ns && at > r->at_ns) {
        const double s = (at - r->at_ns) / 1e9;
        const DWORD cpus = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        if (cpus) out->v[PC_GAME] = (out->game_cpu_ns - r->game_cpu_ns) / 1e9 / s / cpus * 100;
        if (out->v[PC_GAME_MB] >= 0) out->v[PC_FAULTS] = (uint32_t)(faults - r->faults) / s;   /* (the count wraps at 32 bits) */
    }
    r->at_ns = at, r->game_cpu_ns = out->game_cpu_ns, r->faults = faults;
    SYSTEM_POWER_STATUS p;
    out->plugged_in = GetSystemPowerStatus(&p) && p.ACLineStatus <= 1 ? p.ACLineStatus : -1;
    out->power_mode = __atomic_load_n(&power_mode, __ATOMIC_RELAXED);
}
#else
#include <time.h>
#include <unistd.h>

void pc_state_read(PcReader *r, PcReading *out) {
    for (int i = 0; i < PC_VALUES; i++) out->v[i] = PC_UNKNOWN;
    out->plugged_in = out->power_mode = -1;
    struct timespec ts;
    out->game_cpu_ns = clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts) ? 0 : (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
    const int64_t at = hos_now_ns();
    const long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    if (r->at_ns && at > r->at_ns && cpus > 0) out->v[PC_GAME] = 100.0 * (out->game_cpu_ns - r->game_cpu_ns) / (at - r->at_ns) / cpus;
    r->at_ns = at, r->game_cpu_ns = out->game_cpu_ns;
    FILE *f = fopen("/proc/self/statm", "r");
    long size = 0, res = 0;
    if (f) {
        if (fscanf(f, "%ld %ld", &size, &res) == 2) out->v[PC_GAME_MB] = res * (double)sysconf(_SC_PAGESIZE) / 1048576.0;
        fclose(f);
    }
    f = fopen("/proc/meminfo", "r");
    if (f) {
        char line[128];
        long kb;
        while (fgets(line, sizeof line, f))
            if (sscanf(line, "MemAvailable: %ld kB", &kb) == 1) { out->v[PC_FREE_MB] = kb / 1024.0; break; }
        fclose(f);
    }
}
#endif
