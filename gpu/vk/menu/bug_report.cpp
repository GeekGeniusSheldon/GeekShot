// The Insert menu's Bug report (#1633), on the Gameplay tab before Restart and Quit: A or Enter saves what an issue needs in
// a new folder, bug-reports in the game folder (vk_bug_report.h: written on a thread of its own). The report is gathered
// from the whole menu (the options changed, this PC, the logs, the picture: vk_menu.cpp bug_report_save, menu_module.h);
// this is the row, how the last report went and where it is. Fenced from a layout-only build (MENU_LAYOUT_ONLY, MENU_HOOK).
#include "menu_module.h"

#ifndef MENU_LAYOUT_ONLY
#include "menu/settings_apply.h"   // (#2434: MENU_PRESS)
#include "vk_bug_report.h"
#endif

#include <string>

namespace mkwvk {

namespace {
#ifndef MENU_LAYOUT_ONLY
#endif
} // namespace


#ifndef MENU_LAYOUT_ONLY
// (#2434: its buttons by their keys, apart from the rows: the game's typed press)
MENU_PRESS(bug_report, "bug_report", false) { bug_report_save(); }
#endif

} // namespace mkwvk
