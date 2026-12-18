/* HOS_NVN_SYNC_LOG (host/nvn_native.c sync_log, cut, one copy per setting): unset, a call logs only with the live "!synclog";
   set to 1 or less, the first 30000 calls log; set to n over 1, 400 calls log from the n-th present on. The setting is read
   once, into one word (a second first caller saw it set before its present was, with two: "race" makes that call from
   inside the first one's parse of the setting, atoll). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
volatile int hos_nvn_sync_log_on;
volatile LONG64 hos_present_count;
static const char *env;
static const char *test_getenv(const char *name) { return strcmp(name, "HOS_NVN_SYNC_LOG") == 0 ? env : NULL; }
static int (*nested)(void);   /* (called once from inside the parse) */
static int nested_logged = -1;
static long long test_atoll(const char *s) {
    if (nested) {
        int (*f)(void) = nested;
        nested = NULL;
        nested_logged = f();
    }
    return atoll(s);
}
#define getenv test_getenv
#define atoll test_atoll
#define sync_log log_unset
#include "cut/nvn_sync_log.inc"
#undef sync_log
#define sync_log log_zero
#include "cut/nvn_sync_log.inc"
#undef sync_log
#define sync_log log_one
#include "cut/nvn_sync_log.inc"
#undef sync_log
#define sync_log log_from
#include "cut/nvn_sync_log.inc"
#undef sync_log
#define sync_log log_race
#include "cut/nvn_sync_log.inc"
#undef sync_log
static int fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)
/* (how many of the next k calls log) */
static int logged(int (*f)(void), int k) {
    int n = 0;
    for (int i = 0; i < k; i++) n += f();
    return n;
}
int main(void) {
    env = NULL;
    CHECK(!log_unset());
    hos_nvn_sync_log_on = 1;
    CHECK(log_unset());
    hos_nvn_sync_log_on = 0;
    env = "1";   /* (read once: set after the first call, still unset) */
    CHECK(!log_unset());
    env = "0";   /* (set, whatever its value, as before: from the start) */
    CHECK(log_zero());
    env = "1";
    CHECK(logged(log_one, 30005) == 30000);
    env = "5";
    hos_present_count = 4;
    CHECK(logged(log_from, 10) == 0);
    hos_present_count = 5;
    CHECK(logged(log_from, 405) == 400);
    hos_present_count = 4;   /* (a second caller while the first reads "5": not from the start either) */
    nested = log_race;
    CHECK(!log_race());
    CHECK(nested_logged == 0);
    return fails ? 1 : 0;
}
