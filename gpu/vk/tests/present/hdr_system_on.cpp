// vk_main.cpp system_hdr_on on Windows: not known with no window, the desktop's display named, and its copy of Windows 11
// 24H2's AdvancedColorInfo2 held against the SDK's layout where the SDK has it.
#define WIN32_LEAN_AND_MEAN
#undef _WIN32_WINNT   // (mingw's own headers, in the precompiled header, set an older one already)
#define _WIN32_WINNT 0x0A00
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A00000F
#include <windows.h>
#include "std_all.h"
#include <cstddef>
#include <cwchar>
static HWND main_window;
#include "cut/hdr_system_on.inc"
#if defined(__MINGW64_VERSION_MAJOR) ? __MINGW64_VERSION_MAJOR >= 15 : defined(NTDDI_WIN11_GE)
static_assert(sizeof(AdvancedColorInfo2) == sizeof(DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2), "the SDK's size");
static_assert(offsetof(AdvancedColorInfo2, active_color_mode) == offsetof(DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2, activeColorMode),
              "the SDK's activeColorMode");
static_assert((int)kGetAdvancedColorInfo2 == (int)DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2, "the SDK's request");
static_assert((int)kAdvancedColorModeHdr == (int)DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR, "the SDK's HDR mode");
static const char* const layout = "held against the SDK's";
#else
static const char* const layout = "not held against the SDK's (these headers lack it)";
#endif
int main() {   // (NO_DOCTEST: its exit status)
    std::string name = "untouched";
    if (system_hdr_on(&name) != -1) return std::fputs("FAIL: system_hdr_on with no window is not 'not known'\n", stderr), 1;
    if (name != "untouched") return std::fputs("FAIL: system_hdr_on named a display with no window\n", stderr), 1;
    main_window = GetDesktopWindow();
    const int on = system_hdr_on(&name);
    if (on < -1 || on > 1) return std::fprintf(stderr, "FAIL: system_hdr_on answered %d\n", on), 1;
    if (on != -1 && (name.empty() || name == "untouched"))
        return std::fputs("FAIL: system_hdr_on answered for a display it did not name\n", stderr), 1;
    if (system_hdr_on(nullptr) != on) return std::fputs("FAIL: system_hdr_on answers otherwise when no name is asked\n", stderr), 1;
    const int calls = 200;
    const auto t0 = std::chrono::steady_clock::now();
    for (int k = 0; k < calls; k++) system_hdr_on(&name);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / calls;
    std::printf("PASS: system_hdr_on: not known with no window; the desktop's display (%s): %d, %.2f ms a call; "
                "AdvancedColorInfo2 %s\n", name.c_str(), on, ms, layout);
}
