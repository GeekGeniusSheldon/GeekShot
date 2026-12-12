/* (longshot, Windows) Decide which Steam Shader Pre-Caching environment overrides should be
   dropped before Vulkan loads (host/hos_main.c win_steam_driver_env_choose).

   On Windows with Shader Pre-Caching enabled, Steam injects:
    - ENABLE_VK_LAYER_VALVE_steam_fossilize_1=1 (loads VK_LAYER_VALVE_steam_fossilize, whose
      ApplicationInfoFilter fails for non-Steam apps and serializes all ~42k pipelines to disk);
    - __GL_SHADER_DISK_CACHE_PATH (.../steamapps/shadercache/<appid>/nvidiav1) and
      __GL_SHADER_DISK_CACHE_APP_NAME / _READ_ONLY_APP_NAME (steamapp_*), both honored by
      NVIDIA's Windows Vulkan driver, bypassing the prepared GLCache and causing a ~15 minute
      cold recompile.

   Each NVIDIA override is classified individually, so player-chosen non-Steam settings (e.g. a
   custom __GL_SHADER_DISK_CACHE_PATH alongside Steam's steamapp_ app name) are preserved.
   Classification uses only the standard library; Windows also checks the live cache files
   before dropping overrides. host/tests/driver/steam_shader_env.cpp tests both decisions. */
#pragma once
#include <ctype.h>
#include <stddef.h>
#include <string.h>
#include <wchar.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

static inline int steam_env_nonempty_on(const char *v) {
    return v && *v && strcmp(v, "0") != 0;
}

static inline int steam_ci_contains(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return 0;
    const size_t nlen = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < nlen && hay[i] && tolower((unsigned char)hay[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return 1;
    }
    return 0;
}

static inline int steam_ci_starts_with(const char *s, const char *prefix) {
    if (!s || !prefix) return 0;
    for (; *prefix; s++, prefix++)
        if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return 0;
    return 1;
}

typedef struct {
    int drop_fossilize;
    int drop_nv_path;
    int drop_nv_app_name;
    int drop_nv_ro_app_name;
    int drop_nv_ro_app_name_2;
} SteamShaderEnvPlan;

static inline int steam_shader_env_has_nv_drops(const SteamShaderEnvPlan *p) {
    return p->drop_nv_path || p->drop_nv_app_name || p->drop_nv_ro_app_name || p->drop_nv_ro_app_name_2;
}

static inline SteamShaderEnvPlan steam_shader_env_classify(
    const char *steam_app_id,
    const char *steam_game_id,
    const char *enable_fossilize,
    const char *nv_cache_path,
    const char *nv_app_name,
    const char *nv_ro_app_name,
    const char *nv_ro_app_name_2) {
    SteamShaderEnvPlan p = {0, 0, 0, 0, 0};
    const int from_steam = (steam_app_id && *steam_app_id) || (steam_game_id && *steam_game_id);
    if (steam_env_nonempty_on(enable_fossilize)) p.drop_fossilize = 1;
    if (from_steam && steam_ci_contains(nv_cache_path, "shadercache")) p.drop_nv_path = 1;
    if (steam_ci_starts_with(nv_app_name, "steamapp_")) p.drop_nv_app_name = 1;
    if (steam_ci_starts_with(nv_ro_app_name, "steamapp_")) p.drop_nv_ro_app_name = 1;
    if (steam_ci_starts_with(nv_ro_app_name_2, "steamapp_")) p.drop_nv_ro_app_name_2 = 1;
    return p;
}

#ifdef _WIN32
/* Walk the Steam-specific folder without following directory links. Return unknown on
   errors or excessive depth, so an inaccessible cache is never discarded. */
static inline int steam_shader_cache_warm(wchar_t *path, size_t len, unsigned long long *bytes, int depth) {
    if (depth >= 64 || len + 3 >= 32768) return -1;
    wcscpy(path + len, L"\\*");
    WIN32_FIND_DATAW entry;
    HANDLE find = FindFirstFileW(path, &entry);
    path[len] = L'\0';
    if (find == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? 0 : -1;
    }
    int result = 0;
    do {
        if (!wcscmp(entry.cFileName, L".") || !wcscmp(entry.cFileName, L"..")) continue;
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            size_t n = wcslen(entry.cFileName);
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || len + n + 2 >= 32768) { result = -1; break; }
            path[len] = L'\\';
            wcscpy(path + len + 1, entry.cFileName);
            result = steam_shader_cache_warm(path, len + 1 + n, bytes, depth + 1);
            path[len] = L'\0';
            if (result) break;
        } else {
            *bytes += ((unsigned long long)entry.nFileSizeHigh << 32) | entry.nFileSizeLow;
            if (*bytes >= 512ULL * 1024 * 1024) { result = 1; break; }
        }
    } while (FindNextFileW(find, &entry));
    if (!result && GetLastError() != ERROR_NO_MORE_FILES) result = -1;
    FindClose(find);
    return result;
}

/* A warm Steam cache may be the only warm copy. Use the same 512 MiB heuristic as
   pcache_load.h for a Steam-specific folder; a single entry can be a cold cache.
   With no Steam path, named files may share a folder with other applications, so
   preserve any populated named cache. On an I/O error keep the overrides too. */
static inline int steam_shader_env_keep_nv(const SteamShaderEnvPlan *p) {
    wchar_t base[32768], file[32768], name[32768];
    DWORD n = GetEnvironmentVariableW(L"__GL_SHADER_DISK_CACHE_PATH", base, 32768);
    if (n >= 32768) return 1;
    if (n) {
        if (n + 11 >= 32768) return 1;
        wcscat(base, L"\\GLCache");
    } else {
        n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, 32768);
        if (!n || n + 17 >= 32768) return 1;
        wcscat(base, L"\\NVIDIA\\GLCache");
    }
    if (p->drop_nv_path) {
        unsigned long long bytes = 0;
        return steam_shader_cache_warm(base, wcslen(base), &bytes, 0) != 0;
    }
    const wchar_t *vars[] = {L"__GL_SHADER_DISK_CACHE_APP_NAME", L"__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME",
                             L"__GL_SHADER_DISK_CACHE_READ_ONLY_APP_NAME_2"};
    const int drops[] = {p->drop_nv_app_name, p->drop_nv_ro_app_name, p->drop_nv_ro_app_name_2};
    for (int i = 0; i < 3; i++) {
        if (!drops[i]) continue;
        n = GetEnvironmentVariableW(vars[i], name, 32768);
        if (!n || n >= 32768 || wcschr(name, L'\\') || wcschr(name, L'/') || wcschr(name, L':')) return 1;
        wchar_t *part = name;
        for (;;) {
            wchar_t *next = i ? wcschr(part, L';') : NULL;
            if (next) *next = L'\0';
            if (!*part || wcschr(part, L';') || wcslen(base) + wcslen(part) + 6 >= 32768) return 1;
            wcscpy(file, base);
            wcscat(file, L"\\");
            wcscat(file, part);
            wcscat(file, L".bin");
            WIN32_FILE_ATTRIBUTE_DATA data;
            if (GetFileAttributesExW(file, GetFileExInfoStandard, &data)) {
                if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || data.nFileSizeHigh || data.nFileSizeLow) return 1;
            } else {
                DWORD error = GetLastError();
                if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return 1;
            }
            if (!next) break;
            part = next + 1;
        }
    }
    return 0;
}
#endif
