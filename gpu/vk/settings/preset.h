// The Quality preset module's (gpu/vk/settings/preset.cpp, #1633) facts that the rest of the menu uses (gpu/vk/settings/): Auto
// (this PC)'s choice for this PC and its hardware's fingerprint (auto_for_gpu, the capabilities), and what is measured in
// play (auto_tune_measure, the status). The rules are the game's (longshot-game engine_rules).
#pragma once

#include "auto_settings.h"

#include <cstdint>

namespace mkwvk {
void drs_publish_snapshot();   // (gpu/vk/settings/: publish synchronized (upscaler, effective_resolution) snapshot)
extern ::auto_settings::Choice auto_choice;   // (the profile auto_for_gpu chose for this PC; tier 0: none yet)
extern uint64_t auto_fp;      // (this PC's hardware: LsCapabilities.auto_fingerprint)
extern ::auto_settings::Tuning auto_tuning;   // (the play windows measured since the last verdict)
} // namespace mkwvk
