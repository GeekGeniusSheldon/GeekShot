// MFG Unlocker, a community mod (made neither by NVIDIA nor by Longshot) that lets NVIDIA's DLSS Frame Generation run on
// RTX 20 and 30 GPUs, and make more frames on RTX 40 GPUs, in a game that runs it through NVIDIA Streamline. Longshot
// neither ships nor loads it: the player adds their own file in the Longshot Launcher, which places it beside the game's
// program as winmm.dll (LongshotLauncher#464), so Windows loads it with the program. The renderer only tells the FPS
// counter that the DLSS FG it shows runs with it (vk_stats.cpp, LsFrameStats.framegen_with, longshot/stats'
// frameGenerationWith): it finds it among the program's DLLs by its version resource and its folder, and never calls it.
// The menu's Frame gen. multiplier help names the multipliers only the mod makes as experimental (experimental_from,
// caps.cpp's LS_ROW_MFG_UNLOCKER_FROM_*). Tested without Windows: gpu/vk/tests/fps/mfg_unlocker.cpp
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "gpu_arch.h"
#ifdef _WIN32
#include <windows.h>   // (CompareStringOrdinal: same_folder)
#endif

namespace mkwvk::mfg_unlocker_rules {

/// LsFrameStats.framegen_with's values: what the frame generation shown runs with
inline constexpr uint32_t kNothing = 0, kMfgUnlocker = 1;

/// a and b the same in any case of the ASCII letters, a slash either way
inline bool same_name(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        wchar_t x = a[i] == L'/' ? L'\\' : a[i], y = b[i] == L'/' ? L'\\' : b[i];
        if (x >= L'a' && x <= L'z') x = wchar_t(x - L'a' + L'A');
        if (y >= L'a' && y <= L'z') y = wchar_t(y - L'a' + L'A');
        if (x != y) return false;
    }
    return true;
}

/// Whether a DLL's version resource's ProductName is MFG Unlocker's (its source/native/single_version.rc: "MFG Unlocker"):
/// in any case, the blanks around it and a NUL the value's length counts left out
inline bool is_product(std::wstring_view name) {
    while (!name.empty() && (name.front() == L' ' || name.front() == L'\t')) name.remove_prefix(1);
    while (!name.empty() && (name.back() == L' ' || name.back() == L'\t' || name.back() == L'\0')) name.remove_suffix(1);
    return same_name(name, L"MFG Unlocker");
}

/// A path in one spelling, for comparing folders: \ for /, a long path's \\?\ left out, and a network path's long form
/// \\?\UNC\server\share written as \\server\share (GetModuleFileNameW keeps the spelling each file was loaded by)
inline std::wstring plain_path(std::wstring_view path) {
    std::wstring plain(path);
    for (wchar_t& ch : plain)
        if (ch == L'/') ch = L'\\';
    if (plain.size() >= 8 && same_name(std::wstring_view(plain).substr(0, 8), L"\\\\?\\UNC\\"))
        plain.erase(2, 6);   // (\\?\UNC\server: \\server)
    else if (plain.compare(0, 4, L"\\\\?\\") == 0)
        plain.erase(0, 4);
    return plain;
}

/// The folder of a path, in plain_path's spelling: what is before its last \; empty for a bare name
inline std::wstring folder_of(std::wstring_view path) {
    const std::wstring plain = plain_path(path);
    const std::size_t at = plain.find_last_of(L'\\');
    return at == std::wstring::npos ? std::wstring{} : plain.substr(0, at);
}

/// Two folders' names the same as Windows' file system compares them: on Windows ordinal, in any case by Windows' own
/// table (a folder named with É and é too), as vk_progcache.cpp compares; elsewhere (the tests) the ASCII letters'
inline bool same_folder(std::wstring_view a, std::wstring_view b) {
#ifdef _WIN32
    return a.size() <= 0x7fffffffu && b.size() <= 0x7fffffffu &&
           CompareStringOrdinal(a.data(), int(a.size()), b.data(), int(b.size()), TRUE) == CSTR_EQUAL;
#else
    return same_name(a, b);
#endif
}

/// Whether module's file is in program's own folder, as Windows compares names (either slash, any case, a long or a
/// network path in either spelling)
inline bool beside_program(std::wstring_view module, std::wstring_view program) {
    const std::wstring folder = folder_of(module);
    return !folder.empty() && same_folder(folder, folder_of(program));
}

/// LsFrameStats.framegen_with for the frames shown: MFG Unlocker's only while DLSS FG makes them (or holds them, paused),
/// never with FSR 3.1 FG or the built-in one, which do not run NVIDIA's code
inline uint32_t framegen_with(bool framegen, bool dlss_making, bool loaded) {
    return framegen && dlss_making && loaded ? kMfgUnlocker : kNothing;
}

/// The first Frame gen. multiplier only MFG Unlocker makes on a GPU of arch, which the menu names experimental while the
/// mod is loaded and DLSS FG can run: 2 (2x) on an RTX 20 or 30, whose own DLSS FG makes no frames; 3 (3x) on an RTX 40,
/// whose own makes 2x; 0 (none) on an RTX 50, whose own makes them all, and on every other GPU
inline int experimental_from(GpuArch arch) {
    switch (arch) {
    case GpuArch::NvidiaTuring:
    case GpuArch::NvidiaAmpere: return 2;
    case GpuArch::NvidiaAda: return 3;
    default: return 0;
    }
}

/// RX_VK_MFG_UNLOCKER_AS's RTX series: 20, 30, 40 or 50 for exactly that text, else 0 (unset, empty, any other number
/// or text: the GPU's own)
inline int series_of(const char* text) {
    if (!text) return 0;
    for (const int series : {20, 30, 40, 50})
        if (text[0] == char('0' + series / 10) && text[1] == '0' && text[2] == '\0') return series;
    return 0;
}

/// The GPU of an RTX series (20, 30, 40, 50: RX_VK_MFG_UNLOCKER_AS, a test, for experimental_from on another GPU);
/// Unknown for any other number
inline GpuArch arch_of_series(int series) {
    switch (series) {
    case 20: return GpuArch::NvidiaTuring;
    case 30: return GpuArch::NvidiaAmpere;
    case 40: return GpuArch::NvidiaAda;
    case 50: return GpuArch::NvidiaBlackwell;
    default: return GpuArch::Unknown;
    }
}

}  // namespace mkwvk::mfg_unlocker_rules
