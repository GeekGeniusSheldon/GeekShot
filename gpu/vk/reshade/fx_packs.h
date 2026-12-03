#pragma once

// The ReShade presets installed, as the game hands them over (game.h game_reshade_presets): every mod's reshade/ files,
// Longshot's own among them, copied into memory (fx_files.h). The list changes while the game runs (a mod switched, a
// file edited): packs() is the one now, and whoever holds a Packs keeps its files readable until it lets go. The
// setting's number is a place in this list: 0 Off, 1 User (the player's own file in the reshade folder beside the
// settings), then the presets. A preset's id stays the same across lists, its place does not. Any thread.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mkwvk::reshade {

inline constexpr int user_preset = 1;
inline constexpr int first_preset = 2;

struct PackedPreset {
    std::filesystem::path root;   // (its pack's folder in memory: presets, shaders and textures below it)
    std::filesystem::path file;   // (its INI, from root)
    bool operator==(const PackedPreset&) const = default;   // (the same files: equal ones compile to the same effect)
};

/// One pack's folder in memory, there while a list uses it: a pack whose files did not change keeps it from one list to
/// the next.
struct PackRoot {
    std::filesystem::path path;
    size_t hash = 0;   // (of its files' names and bytes)
    PackRoot(std::filesystem::path path, size_t hash) : path(std::move(path)), hash(hash) {}
    PackRoot(const PackRoot&) = delete;
    PackRoot& operator=(const PackRoot&) = delete;
    ~PackRoot();
};

/// One list of presets. Its pack folders are in memory while it lives.
struct Packs {
    struct Preset {
        std::string name, id;
        PackedPreset packed;
    };
    uint64_t generation = 0;
    std::vector<Preset> presets;
    std::vector<std::shared_ptr<const PackRoot>> roots;

    Packs() = default;
    Packs(const Packs&) = delete;
    Packs& operator=(const Packs&) = delete;

    /// The last choice's number (user_preset with no preset installed)
    int last() const;
    /// A choice's name in English ("Off", "User", a preset's own), "" past the list
    std::string name(int choice) const;
    /// A preset's id, "" for Off, User or a number past the list
    std::string id(int choice) const;
    /// The choice a preset's id is at, 0 (Off) when it is not in this list
    int place(std::string_view id) const;
    /// A preset of a mod, nullopt for Off, User or a number past the list
    std::optional<PackedPreset> packed(int choice) const;
};

/// The list now, taken from the game again when its generation moved on
std::shared_ptr<const Packs> packs();

}  // namespace mkwvk::reshade
