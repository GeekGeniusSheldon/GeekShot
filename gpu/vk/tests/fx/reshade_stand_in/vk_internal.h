// The renderer's host, as reshade/fx_packs.cpp reads it, for reshade_hot_reload.cpp: the game's preset lists.
#pragma once
#include <cstdint>
#include "cut/rh_game_structs.inc"
} GameReshadeList;
namespace mkwvk {
struct Host {
    const GameReshadeList* (*game_reshade_presets)(void);
    void (*game_reshade_release)(const GameReshadeList*);
    uint64_t (*game_reshade_generation)(void);
};
extern const Host* host;
}
