/* (longshot, macOS) The process sandbox (host/sandbox.h, docs/dev/reference/sandbox.md) has no macOS form yet. Whatever
   HOS_SANDBOX asks (read by the shared parser, host/sandbox_plan.h sbx_mode_of, so any case of a word is the same as on
   Linux): unset, 0 or 1, the game runs unconfined, the log says so, and a player's script mods are held (they start only
   confined), so asking for the sandbox with 1 does not confine the game; strict refuses to start, as on a Linux that
   cannot confine, and says why on stderr before it ends (the log is not open yet). */
#if defined(__APPLE__)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hos.h"
#include "sandbox.h"
#include "sandbox_plan.h"
#include "../gpu/vk/compat/longshot_env.h"   /* (env_value_off: the switches' one rule) */

int hos_sandbox_start(int argc, char **argv) {
    (void)argc, (void)argv;
    if (sbx_mode_of(getenv("HOS_SANDBOX")) != SBX_MODE_STRICT) return 0;
    fprintf(stderr, "sandbox: HOS_SANDBOX=strict and macOS has no sandbox for the game yet, so it cannot be confined: it "
                    "does not start (docs/dev/reference/sandbox.md)\n");
    return -1;
}
void hos_sandbox_log(void) { hos_log("sandbox: not confined (no macOS sandbox yet): player script mods are held"); }
int hos_sandbox_confined(void) { return 0; }
int hos_sandbox_lets_scripts(void) { return 0; }
const char *hos_sandbox_held_why(void) { return "the game is not confined on macOS"; }
const char *hos_sandbox_note(void) {
    /* (asked off, by the switches' words for it, any case: nothing to note) */
    const char *v = getenv("HOS_SANDBOX");
    return v && *v && env_value_off(v) ? "" : "not confined: macOS has no sandbox for the game yet";
}
#endif
