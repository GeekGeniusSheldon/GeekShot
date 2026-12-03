#include "fx_packs.h"

#include "fx_files.h"
#include "vk_internal.h"

#include <functional>
#include <mutex>

namespace mkwvk::reshade {

namespace {

size_t pack_hash(const GameReshadePack& pack) {
    size_t hash = pack.count;
    const auto mix = [&hash](std::string_view bytes) {
        hash ^= std::hash<std::string_view>{}(bytes) + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
    };
    for (uint32_t f = 0; f < pack.count; ++f) {
        const GameReshadeFile& file = pack.files[f];
        mix(file.path);
        mix({reinterpret_cast<const char*>(file.data), file.size});
    }
    return hash;
}

// (the game's list copied and given back: nothing of the game's is read after. A pack whose files are as in the list
// before keeps that list's folder; any other gets a name no list had, so a compile that holds the list before reads
// that list's files to its end)
std::shared_ptr<const Packs> take(uint64_t generation, const Packs* before) {
    static uint64_t made = 0;   // (under packs()'s lock)
    auto result = std::make_shared<Packs>();
    result->generation = generation;
    const GameReshadeList* list = host->game_reshade_presets();
    if (!list) return result;
    for (uint32_t p = 0; p < list->pack_count; ++p) {
        const size_t hash = pack_hash(list->packs[p]);
        std::shared_ptr<const PackRoot> kept;
        if (before)
            for (const auto& root : before->roots)
                if (root->hash == hash) kept = root;
        if (!kept) {
            ls::reshade::FxMemoryFiles files;
            for (uint32_t f = 0; f < list->packs[p].count; ++f) {
                const GameReshadeFile& file = list->packs[p].files[f];
                files.emplace(file.path, std::string(reinterpret_cast<const char*>(file.data), file.size));
            }
            std::filesystem::path path("longshot-pack" + std::to_string(++made));
            ls::reshade::add_memory_root(path, std::move(files));
            kept = std::make_shared<const PackRoot>(std::move(path), hash);
        }
        result->roots.push_back(std::move(kept));
    }
    for (uint32_t i = 0; i < list->preset_count; ++i) {
        const GameReshadePreset& preset = list->presets[i];
        result->presets.push_back({preset.name, preset.id,
                                   {result->roots[preset.pack]->path, std::filesystem::u8path(preset.file)}});
    }
    host->game_reshade_release(list);
    return result;
}

}  // namespace

PackRoot::~PackRoot() { ls::reshade::remove_memory_root(path); }

int Packs::last() const { return user_preset + static_cast<int>(presets.size()); }

std::string Packs::name(int choice) const {
    if (choice == 0) return "Off";
    if (choice == user_preset) return "User";
    if (choice < first_preset || choice > last()) return {};
    return presets[choice - first_preset].name;
}

std::string Packs::id(int choice) const {
    if (choice < first_preset || choice > last()) return {};
    return presets[choice - first_preset].id;
}

int Packs::place(std::string_view id) const {
    for (size_t i = 0; i < presets.size(); ++i)
        if (presets[i].id == id) return first_preset + static_cast<int>(i);
    return 0;
}

std::optional<PackedPreset> Packs::packed(int choice) const {
    if (choice < first_preset || choice > last()) return std::nullopt;
    return presets[choice - first_preset].packed;
}

std::shared_ptr<const Packs> packs() {
    static std::mutex mutex;
    // (never destroyed, as the effect runtime's state: no list is taken apart while the process ends)
    static auto& now = *new std::shared_ptr<const Packs>;
    std::lock_guard lock(mutex);
    if (!host || !host->game_reshade_presets) {
        if (!now) return std::make_shared<const Packs>();
        return now;
    }
    // (read before the list: a change between the two is taken at the next call)
    const uint64_t generation = host->game_reshade_generation();
    if (!now || now->generation != generation) now = take(generation, now.get());
    return now;
}

}  // namespace mkwvk::reshade
