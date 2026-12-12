// What a feature's file of gpu/vk/settings/ includes (#1633, #2434): the options it acts on (settings/options.h's Options,
// opts) and what it asks the renderer. Such a file is one feature's part of the renderer: its applier (ON_SETTINGS,
// settings/settings_apply.h: an effect run when the game's snapshot moves a value, or a value the renderer holds), its
// actions (RENDERER_ACTION), its locks (RENDERER_LOCK) and the capabilities it reports. It reads the game's settings
// where it uses them (settings_now). The settings themselves are the game's (game/mods/*/mod.toml).
#pragma once

#include "settings/options.h"

#include <algorithm>   // (what a module's texts and hints commonly use)
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>



namespace mkwvk {

// ---- what the files here ask the renderer; tests/support/menu_sources.h reads them as text ----
int upscaler();   // (the upscaler that runs now, upscaler_rows.h's: what the Upscaler row shows)
unsigned upscalers_available();   // (one bit per upscaler that runs here: upscaler_rows.h bit)
bool dlss5_offered();   // (DLSS 5 can run here: NVIDIA's nvngx_dlssnr.dll found, an NVIDIA GPU, a build with DLSS)
bool dlss5_model_offered();   // (the DLSS 5 model row shows: an RTX 50 with both files, NVIDIA's and the FP16 one)
void bug_report_save();   // (the Bug report: gathered and written on a thread: vk_bug_report.h)
const char* renderer_version();   // (this build's version: builder/crates/build-compile gives it to gpu/vk/vk_version.cpp alone)
namespace i18n {   // (vk_lang.h: the languages the language rows choose between)
int lang_count();
const char* lang_name(int index);
int game_lang_count();
const char* game_lang_name(int index);
} // namespace i18n
// ---- end of what modules ask the renderer ----

} // namespace mkwvk
