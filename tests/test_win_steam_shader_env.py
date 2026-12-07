"""Steam's Fossilize layer and Steam-injected NVIDIA GLCache overrides are dropped on Windows before
Vulkan loads (host/hos_main.c win_steam_driver_env_choose, host/steam_shader_env.h).

On Windows with Shader Pre-Caching enabled, Steam injects:
 - ENABLE_VK_LAYER_VALVE_steam_fossilize_1=1, which loads VK_LAYER_VALVE_steam_fossilize; its
   ApplicationInfoFilter rejects non-Steam apps and serializes all ~42k pipelines to disk;
 - __GL_SHADER_DISK_CACHE_PATH (.../steamapps/shadercache/<appid>/nvidiav1) and
   __GL_SHADER_DISK_CACHE_APP_NAME / _READ_ONLY_APP_NAME (steamapp_*), both honored by NVIDIA's
   Windows Vulkan driver, bypassing the prepared GLCache (<hash>.bin in %LOCALAPPDATA%/NVIDIA/GLCache)
   and forcing a ~15 minute cold recompile.

This checks:
 - host/steam_shader_env.h's per-variable classification rules (on every platform);
 - host/hos_main.c's wiring (called on Windows after hos_profiling_env and before hos_options_choose / Vulkan);
 - on Windows, win_steam_driver_env_choose cut out of host/hos_main.c and executed against real
   Win32 + CRT environment variables:
   - full Steam launch -> disables Fossilize and removes Steam NVIDIA cache overrides;
   - mixed Steam + player-selected custom path / app-name settings -> only Steam vars removed;
   - non-Steam player custom NVIDIA cache settings -> completely untouched;
   - Fossilize-only Steam launch (e.g. AMD/Intel) -> disables Fossilize only;
   - case-insensitive test env scrubbing so inherited Windows UPPERCASE env keys never leak into cases.
python -I -B tests/test_win_steam_shader_env.py [--cxx clang++]
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

DROP_ENV_PREFIXES = (
    "__GL_SHADER_DISK_CACHE",
    "ENABLE_VK_LAYER_VALVE_STEAM_FOSSILIZE",
    "DISABLE_VK_LAYER_VALVE_STEAM_FOSSILIZE",
    "STEAMAPPID",
    "STEAMGAMEID",
)

TABLE_HARNESS = r"""
#include "steam_shader_env.h"
#include <cstdio>
static int fails;
#define NEED(c, what) do { if (!(c)) { fails++; std::printf("FAIL: %s\n", what); } } while (0)
int main() {
    // Full Steam Shader Pre-Caching environment on Windows + NVIDIA
    SteamShaderEnvPlan p = steam_shader_env_classify(
        "3383754356", nullptr, "1",
        "C:\\Program Files (x86)\\Steam\\steamapps\\shadercache\\3383754356\\nvidiav1",
        "steamapp_shader_cache0", "steamapp_merged_shader_cache", "steamapp_merged_2");
    NEED(p.drop_fossilize == 1 && p.drop_nv_path == 1 && p.drop_nv_app_name == 1 &&
         p.drop_nv_ro_app_name == 1 && p.drop_nv_ro_app_name_2 == 1 && steam_shader_env_has_nv_drops(&p),
         "full Steam env classifies all Steam vars for removal");

    // Mixed Steam + player-selected custom path: drops ONLY steamapp_ app names, preserves custom path
    p = steam_shader_env_classify(
        "3383754356", nullptr, "1",
        "D:\\MyNvCache", "steamapp_shader_cache0", "my_ro_cache", nullptr);
    NEED(p.drop_fossilize == 1 && p.drop_nv_path == 0 && p.drop_nv_app_name == 1 &&
         p.drop_nv_ro_app_name == 0 && p.drop_nv_ro_app_name_2 == 0,
         "mixed Steam app name + player custom path drops only Steam app name");

    // Mixed Steam shadercache path + player custom app name: drops ONLY path, preserves custom app name
    p = steam_shader_env_classify(
        nullptr, "12345", nullptr,
        "D:\\SteamLibrary\\steamapps\\ShaderCache\\12345\\nvidiav1", "my_custom_app", nullptr, nullptr);
    NEED(p.drop_fossilize == 0 && p.drop_nv_path == 1 && p.drop_nv_app_name == 0 &&
         p.drop_nv_ro_app_name == 0 && p.drop_nv_ro_app_name_2 == 0,
         "mixed Steam path + player custom app name drops only Steam path");

    // Fossilize only (e.g. Steam on AMD/Intel)
    p = steam_shader_env_classify("3383754356", nullptr, "1", nullptr, nullptr, nullptr, nullptr);
    NEED(p.drop_fossilize == 1 && !steam_shader_env_has_nv_drops(&p), "Fossilize-only Steam env drops Fossilize only");

    // Fossilize explicitly 0 or empty is left alone
    p = steam_shader_env_classify("3383754356", nullptr, "0", nullptr, nullptr, nullptr, nullptr);
    NEED(p.drop_fossilize == 0 && !steam_shader_env_has_nv_drops(&p), "Fossilize=0 does nothing");
    p = steam_shader_env_classify("3383754356", nullptr, "", nullptr, nullptr, nullptr, nullptr);
    NEED(p.drop_fossilize == 0 && !steam_shader_env_has_nv_drops(&p), "empty Fossilize does nothing");

    // Case-insensitive steamapp_ read-only name alone drops only that var
    p = steam_shader_env_classify(nullptr, nullptr, nullptr, nullptr, nullptr, "SteamApp_merged_shader_cache", nullptr);
    NEED(!p.drop_fossilize && !p.drop_nv_path && !p.drop_nv_app_name && p.drop_nv_ro_app_name == 1,
         "case-insensitive steamapp_ read-only name drops only _READ_ONLY_APP_NAME");

    // User's own non-Steam NVIDIA cache settings are never touched
    p = steam_shader_env_classify(nullptr, nullptr, nullptr, "D:\\MyNvCache", "my_custom_cache", "my_ro_cache", "my_ro2");
    NEED(!p.drop_fossilize && !steam_shader_env_has_nv_drops(&p), "non-Steam custom NVIDIA cache settings stay untouched");

    // Non-Steam path containing "shadercache" without SteamAppId/SteamGameId is left alone
    p = steam_shader_env_classify(nullptr, nullptr, nullptr, "D:\\ShaderCache\\nv", nullptr, nullptr, nullptr);
    NEED(!p.drop_fossilize && !steam_shader_env_has_nv_drops(&p), "non-Steam shadercache path without Steam id stays untouched");

    // Clean environment
    p = steam_shader_env_classify(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    NEED(!p.drop_fossilize && !steam_shader_env_has_nv_drops(&p), "clean environment does nothing");

    if (!fails) std::printf("ok\n");
    return fails != 0;
}
"""

WIN_HARNESS = r"""
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "steam_shader_env.h"
static char driver_env_said[1024];
%s
%s
int main() {
    win_steam_driver_env_choose();
    const char *names[] = {
        "DISABLE_VK_LAYER_VALVE_steam_fossilize_1",
        "ENABLE_VK_LAYER_VALVE_steam_fossilize_1",
        "__GL_SHADER_DISK_CACHE_PATH",
        "__GL_SHADER_DISK_CACHE_APP_NAME",
        "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME",
        "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2",
    };
    for (const char *name : names) {
        const char *crt = getenv(name);
        char wbuf[512];
        DWORD wn = GetEnvironmentVariableA(name, wbuf, sizeof wbuf);
        printf("CRT_%%s=%%s\n", name, crt ? crt : "(unset)");
        printf("WIN_%%s=%%s\n", name, wn ? wbuf : "(unset)");
    }
    printf("SAID=%%s\n", driver_env_said);
    return 0;
}
"""


def function(source, signature):
    start = source.index(signature)
    first = source.index("{", start)
    depth, at = 1, first + 1
    while depth:
        depth += {"{": 1, "}": -1}.get(source[at], 0)
        at += 1
    return source[start:at]


def scrub_env(environ):
    return {k: v for k, v in environ.items() if not k.upper().startswith(DROP_ENV_PREFIXES)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++") or "c++")
    args = parser.parse_args()
    cxx = shutil.which(args.cxx) or (args.cxx if Path(args.cxx).is_file() else None)
    if not cxx:
        raise SystemExit("C++ compiler not found: " + args.cxx)

    # Verify case-insensitive scrubbing strips Windows-normalized UPPERCASE keys
    dirty = {
        "PATH": "x",
        "ENABLE_VK_LAYER_VALVE_STEAM_FOSSILIZE_1": "1",
        "DISABLE_VK_LAYER_VALVE_STEAM_FOSSILIZE_1": "1",
        "STEAMAPPID": "3383754356",
        "STEAMGAMEID": "3383754356",
        "__GL_SHADER_DISK_CACHE_PATH": "C:\\x",
    }
    if scrub_env(dirty) != {"PATH": "x"}:
        raise SystemExit("FAIL: scrub_env did not strip uppercase inherited env keys: %r" % scrub_env(dirty))

    header = ROOT / "host" / "steam_shader_env.h"
    if not header.is_file():
        raise SystemExit("FAIL: host/steam_shader_env.h is missing")

    src = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
    problems = []
    if '#include "steam_shader_env.h"' not in src:
        problems.append('host/hos_main.c does not include "steam_shader_env.h"')
    if "static void win_steam_driver_env_choose(void) {" not in src:
        problems.append("host/hos_main.c has no win_steam_driver_env_choose")
    else:
        win_main = src[src.index("int main(int argc, char **argv) {"):src.index("hos_options_choose();")]
        if "win_steam_driver_env_choose();" not in win_main:
            problems.append("Windows main does not call win_steam_driver_env_choose before hos_options_choose / Vulkan")
        elif win_main.index("win_steam_driver_env_choose();") < win_main.index("hos_profiling_env();"):
            problems.append("win_steam_driver_env_choose runs before hos_profiling_env")
        fn = function(src, "static void win_steam_driver_env_choose(void) {")
        if "driver_env_said" not in fn:
            problems.append("win_steam_driver_env_choose does not record its note in driver_env_said for driver_env_log")
        if "SetEnvironmentVariableA" not in src or "_putenv" not in fn:
            problems.append("win_steam_driver_env_choose does not update both Win32 and CRT environments")

    flags = ["-std=c++17", "-O0", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "host")]
    if os.name == "nt":
        flags += ["-D_CRT_SECURE_NO_WARNINGS"]

    with tempfile.TemporaryDirectory(prefix="longshot-win-steam-env-") as folder:
        tmp = Path(folder)
        t_cpp, t_exe = tmp / "table.cpp", tmp / ("table.exe" if os.name == "nt" else "table")
        t_cpp.write_text(TABLE_HARNESS, encoding="utf-8")
        r = subprocess.run([cxx, *flags, str(t_cpp), "-o", str(t_exe)], capture_output=True, text=True, timeout=120)
        if r.returncode:
            raise SystemExit("FAIL: steam_shader_env.h table does not compile\n" + r.stdout + r.stderr)
        r = subprocess.run([str(t_exe)], capture_output=True, text=True, timeout=30)
        if r.returncode or r.stdout.strip() != "ok":
            raise SystemExit("FAIL: steam_shader_env.h table\n" + r.stdout + r.stderr)

        if os.name == "nt" and not problems:
            unset_fn = function(src, "static void win_unset_env(const char *name) {")
            choose_fn = function(src, "static void win_steam_driver_env_choose(void) {")
            w_cpp, w_exe = tmp / "win.cpp", tmp / "win.exe"
            w_cpp.write_text(WIN_HARNESS % (unset_fn, choose_fn), encoding="utf-8")
            r = subprocess.run([cxx, *flags, str(w_cpp), "-o", str(w_exe)], capture_output=True, text=True, timeout=120)
            if r.returncode:
                raise SystemExit("FAIL: win_steam_driver_env_choose does not compile\n" + r.stdout + r.stderr)

            def run(env):
                out = subprocess.run([str(w_exe)], env=env, capture_output=True, text=True, timeout=30)
                if out.returncode:
                    raise SystemExit("FAIL: win harness exited %d\n%s" % (out.returncode, out.stderr))
                return dict(line.split("=", 1) for line in out.stdout.splitlines()), out.stderr

            base = scrub_env(os.environ)
            base["LOCALAPPDATA"] = str(tmp / "local")

            # Case 1: Full Steam launch -> drops Fossilize and all Steam NVIDIA cache overrides
            steam_path = str(tmp / "empty" / "shadercache" / "3383754356" / "nvidiav1")
            got, _ = run(dict(
                base,
                SteamAppId="3383754356",
                ENABLE_VK_LAYER_VALVE_steam_fossilize_1="1",
                __GL_SHADER_DISK_CACHE_PATH=steam_path,
                __GL_SHADER_DISK_CACHE_APP_NAME="steamapp_shader_cache0",
                __GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME="steamapp_merged_shader_cache",
                __GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2="steamapp_merged_2",
            ))
            for pfx in ("CRT_", "WIN_"):
                if got[pfx + "DISABLE_VK_LAYER_VALVE_steam_fossilize_1"] != "1":
                    problems.append("case1: %sDISABLE_VK_LAYER_VALVE_steam_fossilize_1 != 1" % pfx)
                for var in ("ENABLE_VK_LAYER_VALVE_steam_fossilize_1", "__GL_SHADER_DISK_CACHE_PATH",
                            "__GL_SHADER_DISK_CACHE_APP_NAME", "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME",
                            "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2"):
                    if got[pfx + var] != "(unset)":
                        problems.append("case1: %s%s kept: %r" % (pfx, var, got[pfx + var]))
            if "Fossilize" not in got["SAID"] or "dropped" not in got["SAID"]:
                problems.append("case1 SAID wrong: %r" % got["SAID"])

            # Case 2: Mixed Steam app name + player custom path/RO -> drops ONLY Steam app name.
            # (the player's folder is the test's own, not there: a fixed drive letter can be an empty disc or card drive,
            # whose "not ready" is an I/O error, which keeps the overrides)
            player_path = str(tmp / "player" / "nvcache")
            got, _ = run(dict(
                base,
                SteamAppId="3383754356",
                ENABLE_VK_LAYER_VALVE_steam_fossilize_1="1",
                __GL_SHADER_DISK_CACHE_PATH=player_path,
                __GL_SHADER_DISK_CACHE_APP_NAME="steamapp_shader_cache0",
                __GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME="player_ro_cache",
            ))
            for pfx in ("CRT_", "WIN_"):
                if got[pfx + "__GL_SHADER_DISK_CACHE_PATH"] != player_path:
                    problems.append("case2 mixed: player custom path was dropped: %r" % got[pfx + "__GL_SHADER_DISK_CACHE_PATH"])
                if got[pfx + "__GL_SHADER_DISK_CACHE_APP_NAME"] != "(unset)":
                    problems.append("case2 mixed: Steam app name was not dropped: %r" % got[pfx + "__GL_SHADER_DISK_CACHE_APP_NAME"])
                if got[pfx + "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME"] != "player_ro_cache":
                    problems.append("case2 mixed: player RO app name was dropped: %r" % got[pfx + "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME"])

            # Case 3: Mixed Steam shadercache path + player custom app name -> drops ONLY Steam path
            got, _ = run(dict(
                base,
                SteamGameId="3383754356",
                __GL_SHADER_DISK_CACHE_PATH=steam_path,
                __GL_SHADER_DISK_CACHE_APP_NAME="player_custom_app",
            ))
            for pfx in ("CRT_", "WIN_"):
                if got[pfx + "__GL_SHADER_DISK_CACHE_PATH"] != "(unset)":
                    problems.append("case3 mixed: Steam path was not dropped: %r" % got[pfx + "__GL_SHADER_DISK_CACHE_PATH"])
                if got[pfx + "__GL_SHADER_DISK_CACHE_APP_NAME"] != "player_custom_app":
                    problems.append("case3 mixed: player app name was dropped: %r" % got[pfx + "__GL_SHADER_DISK_CACHE_APP_NAME"])
            if "GLCache" not in got["SAID"] or "Fossilize" in got["SAID"]:
                problems.append("case3 SAID wrong: %r" % got["SAID"])

            # Case 4: Non-Steam user custom cache stays completely untouched
            got, _ = run(dict(base, __GL_SHADER_DISK_CACHE_PATH=player_path, __GL_SHADER_DISK_CACHE_APP_NAME="custom_app"))
            for pfx in ("CRT_", "WIN_"):
                if got[pfx + "__GL_SHADER_DISK_CACHE_PATH"] != player_path or got[pfx + "__GL_SHADER_DISK_CACHE_APP_NAME"] != "custom_app":
                    problems.append("case4 custom user cache touched: %r" % got)
                if got[pfx + "DISABLE_VK_LAYER_VALVE_steam_fossilize_1"] != "(unset)":
                    problems.append("case4 custom user env unexpectedly set DISABLE fossilize: %r" % got)
            if got["SAID"]:
                problems.append("case4 custom user env logged unexpectedly: %r" % got["SAID"])

            # Case 5: Fossilize-only Steam launch (no NVIDIA vars, e.g. AMD/Intel)
            got, _ = run(dict(base, SteamAppId="3383754356", ENABLE_VK_LAYER_VALVE_steam_fossilize_1="1"))
            if got["WIN_DISABLE_VK_LAYER_VALVE_steam_fossilize_1"] != "1" or got["WIN_ENABLE_VK_LAYER_VALVE_steam_fossilize_1"] != "(unset)":
                problems.append("case5 Fossilize-only Steam launch did not disable Fossilize: %r" % got)
            if "Fossilize" not in got["SAID"] or "GLCache" in got["SAID"]:
                problems.append("case5 Fossilize-only Steam launch SAID wrong: %r" % got["SAID"])

            # A Steam-only player may have no prepared default cache. Preserve the entire
            # override set, including read-only names, while disabling Fossilize.
            steam_dir = tmp / "steamapps" / "shadercache" / "123" / "nvidiav1"
            (steam_dir / "GLCache").mkdir(parents=True)
            cache = steam_dir / "GLCache" / "steamapp_shader_cache0.bin"
            with cache.open("wb") as f:
                f.truncate(512 * 1024 * 1024)
            env = dict(base, SteamAppId="123", ENABLE_VK_LAYER_VALVE_steam_fossilize_1="1",
                       __GL_SHADER_DISK_CACHE_PATH=str(steam_dir),
                       __GL_SHADER_DISK_CACHE_APP_NAME="steamapp_shader_cache0",
                       __GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME="steamapp_merged_shader_cache")
            got, _ = run(env)
            for pfx in ("CRT_", "WIN_"):
                for var in ("__GL_SHADER_DISK_CACHE_PATH", "__GL_SHADER_DISK_CACHE_APP_NAME",
                            "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME"):
                    if got[pfx + var] != env[var]:
                        problems.append("warm Steam cache: %s%s was not preserved" % (pfx, var))
                if got[pfx + "DISABLE_VK_LAYER_VALVE_steam_fossilize_1"] != "1":
                    problems.append("warm Steam cache: Fossilize still enabled")
            nested = steam_dir / "GLCache" / "nested"
            nested.mkdir()
            nested_cache = nested / "entry.bin"
            cache.rename(nested_cache)
            got, _ = run(env)
            if got["WIN___GL_SHADER_DISK_CACHE_PATH"] != str(steam_dir):
                problems.append("nested warm Steam cache was not preserved")
            nested_cache.rename(cache)
            # A partial Steam cache must not hide the prepared default cache.
            default_dir = tmp / "local" / "NVIDIA" / "GLCache"
            default_dir.mkdir(parents=True)
            prepared = default_dir / "prepared.bin"
            with prepared.open("wb") as f:
                f.truncate(512 * 1024 * 1024)
            cache.write_bytes(b"partial")
            got, _ = run(env)
            for pfx in ("CRT_", "WIN_"):
                if got[pfx + "__GL_SHADER_DISK_CACHE_PATH"] != "(unset)":
                    problems.append("partial Steam cache hides prepared cache: %s" % pfx)
            prepared.unlink()
            cache.unlink()
            got, _ = run(env)
            if got["WIN___GL_SHADER_DISK_CACHE_PATH"] != "(unset)":
                problems.append("removed Steam cache still keeps overrides")

            # An app-name-only override uses the default folder but a different file.
            default_dir = tmp / "local" / "NVIDIA" / "GLCache"
            default_dir.mkdir(parents=True, exist_ok=True)
            named_cache = default_dir / "steamapp_shader_cache0.bin"
            named_cache.write_bytes(b"warm")
            got, _ = run(dict(base, __GL_SHADER_DISK_CACHE_APP_NAME="steamapp_shader_cache0"))
            if got["WIN___GL_SHADER_DISK_CACHE_APP_NAME"] != "steamapp_shader_cache0":
                problems.append("warm Steam app-name cache was not preserved")
            named_cache.unlink()
            got, _ = run(dict(base, __GL_SHADER_DISK_CACHE_APP_NAME="steamapp_shader_cache0"))
            if got["WIN___GL_SHADER_DISK_CACHE_APP_NAME"] != "(unset)":
                problems.append("removed app-name cache still keeps override")

            # Each read-only name is a separate cache, including the second name.
            ro_cache = default_dir / "steamapp_b.bin"
            ro_cache.write_bytes(b"warm")
            for var in ("__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME", "__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2"):
                ro_env = dict(base, **{var: "steamapp_a;steamapp_b"})
                got, _ = run(ro_env)
                for pfx in ("CRT_", "WIN_"):
                    if got[pfx + var] != ro_env[var]:
                        problems.append("read-only list cache was not preserved: %s%s" % (pfx, var))
                ro_cache.unlink()
                got, _ = run(ro_env)
                if got["WIN_" + var] != "(unset)":
                    problems.append("empty read-only list still keeps override: %s" % var)
                ro_cache.write_bytes(b"warm")
            ro_cache.unlink()

    if problems:
        raise SystemExit("FAIL:\n- " + "\n- ".join(problems))
    print("win_steam_driver_env_choose: per-var Steam overrides and user overrides verified")


if __name__ == "__main__":
    main()
