// The game's settings as the renderer reads them (game/settings_abi.h): the game owns every setting and every rule, and the
// renderer reads its snapshot where it uses a value. Defined in gpu/vk/settings/. What the renderer does when a value moves is
// settings/settings_apply.h's.
#pragma once

#include "../../../game/game.h"   // (LsSettings, game/settings_abi.h)

namespace mkwvk {
/// The game's settings now: the latest snapshot the game handed over (MkwVkRenderer.settings_apply; the game keeps each
/// one it hands out for the run), read per use and never kept. Before the first (a renderer with no game: a test) every
/// field is 0. Any thread
const LsSettings& settings_now();
/// The game has handed over the start's snapshot (settings_start() is its fields, not the zeros of no snapshot yet)
bool settings_start_ready();
/// The settings as this run started with them: a setting that applies at the next start is read from here. As
/// settings_now before the first snapshot. Any thread
const LsSettings& settings_start();
} // namespace mkwvk
