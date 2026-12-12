/* On Windows the test mode's start (game_start_args: --mod-tests, HOS_MOD_TESTS) reads its folder inside the container
   only once the broker's file layer is in (after hos_sandbox_start), outside before it: host/hos_main.c's Windows start,
   cut, over stand-ins that record the order; a start that ends the run ends it inside too. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#define _WIN32
#endif
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL (%s): %s\n", scenario, #x); exit(1); } } while (0)
static const char *scenario = "";
static int container, sandbox_on, layer, start_code;
static int args_calls, args_layer, args_order, sandbox_order, order;
void hos_sandbox_probe(void) {}
void hos_start_mark(const char *what) { (void)what; }
static int started_by_builder(void) { return 1; }
static void wait_for_debugger(void) {}
int game_mod_tool(int argc, char **argv) { (void)argc; (void)argv; return -1; }
static int game_module_first(int argc, char **argv) { (void)argc; (void)argv; return 1; }
static int narrow_paths_ok(int argc, char **argv) { (void)argc; (void)argv; return 1; }
static void hand_over(int argc, char **argv) { (void)argc; (void)argv; }
static void bc_claim(void) {}
void hos_game_layout(void) {}
void hos_relaunch_keep_env(void) {}
static void load_longshot_env(void) {}
static void profile_start_slot(void) {}
static void hos_profiling_env(void) {}
static void win_steam_driver_env_choose(void) {}
void hos_options_choose(void) {}
static void user_dir_early(void) {}
int hos_save_dir_choose(void) { return 1; }
int hos_sandbox_in_container(void) { return container; }
/* (the test mode's start: it reads its folder, which inside the container only the broker's file layer reaches) */
int game_start_args(int argc, char **argv) {
    (void)argc; (void)argv;
    args_calls++, args_layer = layer, args_order = ++order;
    return start_code;
}
/* outside: a game the builder did not confine ends the start (-1), or HOS_SANDBOX=0 (0); inside: the file layer in, 0 */
int hos_sandbox_start(int argc, char **argv) {
    (void)argc; (void)argv;
    sandbox_order = ++order;
    if (container) { layer = 1; return 0; }
    return sandbox_on ? -1 : 0;
}
int hos_sandbox_exit_code(void) { return 7; }
static int start(int argc, char **argv) {
#include "cut/sandbox_windows_start.inc"
    return 0;
}
static int run(const char *name, int in_container, int on, int code) {
    scenario = name, container = in_container, sandbox_on = on, start_code = code;
    layer = args_calls = args_layer = args_order = sandbox_order = order = 0;
    char *argv[] = {"longshot", "--mod-tests", "C:\\mods\\nav-probe", NULL};
    return start(3, argv);
}
int main(void) {
    CHECK(run("outside, sandboxed, not confined by the builder", 0, 1, -1) == 1);
    CHECK(args_calls == 1 && args_order < sandbox_order);
    CHECK(run("inside the container", 1, 1, -1) == 0);
    CHECK(args_calls == 1);
    CHECK(args_order > sandbox_order);
    CHECK(args_layer);
    CHECK(run("the sandbox off", 0, 0, -1) == 0);
    CHECK(args_calls == 1 && args_order < sandbox_order);
    CHECK(run("a path too long, outside", 0, 1, 2) == 2);
    CHECK(sandbox_order == 0);
    CHECK(run("a path too long, inside the container", 1, 1, 2) == 2);
    CHECK(args_calls == 1);
    return 0;
}
