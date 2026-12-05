// The Bug report button's work (#1633): the version, the device, the settings changed and a picture of the game, handed to the
// builder, which writes the report (vk_bug_report.h).
#include "settings/internal.h"

#include "settings/settings_apply.h"   // (#2434: RENDERER_ACTION)
#include "vk_bug_report.h"

#include <string>

namespace mkwvk {

namespace {
/// The report's picture: the control bridge's kind of shot, of the next present (vk_replay.cpp shot_ask_next: an image and a
/// buffer of its own, 1280x720, copied from the game's frame, which no overlay is drawn into, read back once the GPU is past it)
bool bug_report_picture(const char* path, uint64_t ticket) {
    return shot_ask_next(path, [](void* asked, int64_t, int ok) { bug_report::picture_written((uint64_t)(uintptr_t)asked, ok != 0); },
                         (void*)(uintptr_t)ticket) != 0;
}
}  // namespace
/// The Bug report button: the game's part gathered here (the version, the device, the settings changed) and sent with the
/// picture to the builder, which writes the report and opens its folder (vk_bug_report.h), on a thread of its own
void bug_report_save() {
    if (bug_report::state() == bug_report::kSaving) return;
    if (host && host->log_flush) host->log_flush();   // (the log's queued lines into the file first: the builder copies it)
    bug_report::Inputs in;
    in.version = LONGSHOT_VERSION;
    in.gpu = device_report_text();
    if (host && host->game_settings_changed) {   // (#2434: the game's settings, every mod's: the game says which changed)
        static char changed[16384];
        host->game_settings_changed(changed, sizeof changed);
        in.options = changed;
    }
    in.log = [](const char* line) { logf("%s", line); };
    in.ask_picture = bug_report_picture;
    if (host) in.send = host->builder_bug_report;
    logf("menu: bug report asked for");
    bug_report::start(std::move(in));
}

// (#2434: its buttons by their keys, apart from the rows: the game's typed press)
RENDERER_ACTION(bug_report, "bug_report", false) { bug_report_save(); }

} // namespace mkwvk
