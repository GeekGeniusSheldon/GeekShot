// The Insert menu's rows for Intel graphics (#1633), in the Debug tab's Developer section, shown only on Intel graphics on
// Windows, the one place IntelDriverGate holds the compiler (vk_internal.h): how many shaders Intel's compiler is given at
// once (a run's LONGSHOT_SET=system/developer:intel_shader_compiles=... holds it), and quick compute builds first (vk_draw.cpp compute_optimize). What the
// renderer asks of them (intel_compiles_side_by_side, intel_quick_compute) is here too, fenced from a layout-only build
// (MENU_LAYOUT_ONLY, MENU_HOOK).
#include "menu_module.h"

#ifndef MENU_LAYOUT_ONLY
#include "menu/settings_apply.h"   // (#2434: MENU_SETTINGS)
#include "intel_compiles.h"   // (intel_side_by_side_chosen)
#include "vk_internal.h"   // (dev: the device's vendor, model and driver)
#endif

#include <string>

namespace mkwvk {

#ifndef MENU_LAYOUT_ONLY
/// (longshot) The Intel shader compiles row: Intel graphics on Windows, the only place IntelDriverGate holds the compiler.
/// Outside the anonymous namespace: vk_menu.cpp's menu_capabilities asks it too (LS_CAP_INTEL)
bool intel_compiler_row() {
#ifdef _WIN32
    return dev.props.vendorID == 0x8086;
#else
    return false;
#endif
}
#endif

#ifndef MENU_LAYOUT_ONLY
// (what the renderer asks: vk_internal.h)
bool intel_compiles_side_by_side() {   // (the row as the run started: menu_init. Asked once the device is made)
    return intel_side_by_side_chosen(opts.intel_compiles, dev.props.deviceID, dev.props.driverVersion);
}
// (the shader preparation's graphics builds: Auto is side by side there from driver 101.9175 too, intel_compiles.h)
bool intel_prepare_side_by_side() {
    return intel_prepare_side_by_side_chosen(opts.intel_compiles, dev.props.deviceID, dev.props.driverVersion);
}
// (Intel's Windows driver only, where the row shows: Mesa's ANV ignores DISABLE_OPTIMIZATION, same instructions, spills and
// compile time on an Iris Xe, its slow part register allocation at SIMD32)
bool intel_quick_compute() { return opts.intel_quick != 0 && intel_compiler_row(); }
#endif

#ifndef MENU_LAYOUT_ONLY
// (#2434: these rows' values from the game's snapshot, a restart row's from the start's; they have no effect of their own, the renderer reads them where it uses them)
MENU_SETTINGS(intel_rows, "intel_shader_compiles", "intel_quick_compute_builds") {
    take_setting(opts.intel_compiles, at_start.intel_shader_compiles, 0, 2);
    take_setting(opts.intel_quick, now.intel_quick_compute_builds, 0, 1);
}
#endif

} // namespace mkwvk
