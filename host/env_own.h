/* SPDX-License-Identifier: GPL-3.0-or-later */
/* (longshot) The environment variables only the real environment may set (host/hos_main.c env_sandbox_own), and
   the switches whose value is a path, which a player's longshot_env.txt never sets (env_line_allowed).
   Written from builder/crates/build-core/src/env_own.rs (build_core::env_own::c_header): change the list there, then
   copy c_header()'s text here; its test fails while the two differ. */
#pragma once

#define HOS_ENV_OWN_PREFIX "LONGSHOT_SANDBOX_"
static const char *const hos_env_own[] = {
    "HOS_SANDBOX",
    "LONGSHOT_BUILDER_PIPES",
    "LONGSHOT_PADS_FD",
    "LONGSHOT_CRASH_BY_BUILDER",
    "LONGSHOT_CRASH_DUMP",
    "LONGSHOT_SANDBOX_NOTE",
    "LONGSHOT_SANDBOX_USER",
    "LONGSHOT_NUP_HANDLE",
    "LONGSHOT_SANDBOX_NEEDS",
    "LONGSHOT_SANDBOX_BY_BUILDER",
    "LONGSHOT_SANDBOX_PRIVATE",
    "LONGSHOT_LOG_PATH",
    "LONGSHOT_CONTROL_BY_BUILDER",
    0,
};
static const char *const hos_env_path_tails[] = {
    "_FILE",
    "_DIR",
    "_DIRS",
    "_PATH",
    "_STORE",
    "_ROOT",
    "_HOME",
    0,
};
static const char *const hos_env_path_by_name[] = {
    "HOS_AUDIO_DUMP",
    "HOS_AUDIO_WB_DUMP",
    "HOS_SHADER_DUMP",
    "HOS_FS_OVERLAY",
    "HOS_INPUT_LIVE",
    "HOS_INPUT_SCRIPT",
    "HOS_SAMPLE_ALL",
    "HOS_SLOW_FRAMES",
    "HOS_CHAIN",
    "HOS_WATCH",
    "HOS_CRASH_TEST",
    "HOS_MOD_TESTS_OUT",
    "HOS_PRESENT_TRACE",
    "LONGSHOT_BUILDER_HOME",
    "LONGSHOT_BUILDER_CHANNEL",
    "LONGSHOT_DEV_MODS",
    "LONGSHOT_PROFILE",
    "LONGSHOT_SHADER_CACHE",
    "LONGSHOT_SHADER_STORE",
    "LONGSHOT_MOD_STORE",
    "RX_VK_SHOTS",
    "RX_VK_SHOT_GO",
    "RX_VK_FRAMELOG",
    "RX_VK_FRAME_LOG",
    "RX_VK_HANG_DUMP",
    "RX_VK_DUMP",
    "RX_VK_DUMP_SPV",
    "RX_VK_DUMP_MESH_SPV",
    "RX_VK_DUMP_STAGES",
    "RX_VK_DUMP_FAILED",
    "RX_VK_IR",
    "RX_VK_MENU_SCRIPT",
    0,
};
