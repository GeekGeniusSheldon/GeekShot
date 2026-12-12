/* The game's side of host/tests/settings/options.cpp: host/options_path.c's choice over a stand-in builder hello (T_SAID),
   and host/hos_main.c's recover_writes. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hos_paths.h"
#include "options_path.h"
#include "hos_atomic_file.h"
#ifdef _WIN32
#define SEP '\\'
#define SEP_S "\\"
#else
#define SEP '/'
#define SEP_S "/"
#endif
const char *hos_user_dir;
void hos_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); printf("log: "); vprintf(fmt, ap); printf("\n"); va_end(ap); }
static int asked;
int game_builder_said(const char *key, char *out, size_t cap) {   /* (game/game.h: the hello's "settings", asked once) */
    asked++;
    const char *v = !strcmp(key, "settings") ? getenv("T_SAID") : NULL;
    if (!v || !*v || strlen(v) >= cap) return -1;
    snprintf(out, cap, "%s", v);
    return (int)strlen(out);
}
#include "cut/settings_recover_writes.inc"
int options_main(void) {
    hos_user_dir = getenv("T_USER");
    hos_options_choose();
    hos_options_choose();   /* (once a process) */
    if (getenv("T_RECOVER")) recover_writes();   /* (as the start calls it: after the choice) */
    hos_options_log(), hos_options_log();
    printf("asked: %d\nfile: %s\n", asked, hos_options_file());
    return 0;
}
