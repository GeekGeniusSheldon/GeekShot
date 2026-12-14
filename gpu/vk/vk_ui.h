// (longshot) UI's renderer (game/DESIGN.md "The mods' UI in Rust"): each present the input
// handed to the game side's UI thread (MkwVkHost.ui_present, version 63) and the newest frame it finished drawn over the
// game, on the renderer's painter (vk_paint.h): its changed atlas pages and new images uploaded as
// the painter's textures, its batches drawn as anti-aliased rounded rects, images and triangles. The draw list is a contract
// (gpu/vk/ui_draw.h; docs/dev/reference/ui-draw-list.md). With the switch off nothing here runs past one load of a flag a
// present.
#pragma once
#include <atomic>

#include <cstdint>
#include <string>

#include "vk_internal.h"

namespace mkwvk::paint {
class List;
}

namespace mkwvk {

/// Once a present, on the thread that presents: the game told the present starts (MkwVkHost.ui_begin: what it hosts and
/// which keys are its own), this present's input gathered and handed over, and the newest frame taken (the host's until
/// the next call)
void ui_tick();
/// The game's screen has every input (MKW_UI_SHELL_MODAL, as of this present's start): the game gets none. Any thread
bool ui_modal();
/// Whether the frame taken has anything to draw (record_overlays begins a painter's frame for it)
bool ui_shown();
/// Pause visit already in the live picture, zero for fallback. During a paired capture,
/// the native visit expected by the clean copy, zero when the picture has no marker.
uint64_t pause_scene_display();
/// The frame taken drawn into dl (the painter's frame list: over the game), the game's page last, its textures' changes taken first. Call it every present the frame was taken, so no change is missed
void ui_draw(paint::List* dl);
void ui_draw_capture(paint::List* dl, uint32_t w, uint32_t h);
/// Headless: the size the shots are drawn at (record_overlays_image), which the UI is laid out for from the next tick
void ui_shot_size(uint32_t w, uint32_t h);
/// The frame taken has the page the game hosts (its settings page, or a mod's debug page)
bool ui_hosted();
/// A UI window has the focus and leaves the game no input: the game gets none. Any thread
bool ui_captures_input();
/// A UI text field is typed into
bool ui_owns_text();

}  // namespace mkwvk
