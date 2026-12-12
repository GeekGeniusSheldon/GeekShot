// (ubo_ssbo_fast check: the game settings as the run started, mirror_heat_cap_kb at its default)
#pragma once
namespace mkwvk {
struct LsSettings { int mirror_heat_cap_kb = 0; };
inline const LsSettings& settings_start() { static const LsSettings s; return s; }
}
