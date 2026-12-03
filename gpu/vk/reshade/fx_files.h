#pragma once

#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>

namespace ls::reshade {

// A folder that is in memory, not on a disk: a mod's reshade/ folder (fx_packs.h). Its files by their paths below it
// ('/' between parts). Every function below reads a path under its root from it, and nothing else from there. Add a
// root before any compile that names it and remove it once none does; a root's name is used once. Any thread.
using FxMemoryFiles = std::map<std::string, std::string, std::less<>>;
void add_memory_root(const std::filesystem::path& root, FxMemoryFiles files);
void remove_memory_root(const std::filesystem::path& root);

// Canonicalize before opening any asset, including includes produced by a preprocessor macro.
std::filesystem::path fx_asset(const std::filesystem::path& root, const std::filesystem::path& name);
std::filesystem::path fx_shader(const std::filesystem::path& root, const std::filesystem::path& name,
                                bool& ambiguous);
std::filesystem::path resolve_fx_include(const std::filesystem::path& source, const std::filesystem::path& name,
                                        std::span<const std::filesystem::path> includes);
bool read_fx_file(const std::filesystem::path& path, std::string& data, size_t limit = 2 * 1024 * 1024);

class FxFileScope {
public:
    explicit FxFileScope(std::span<const std::filesystem::path> roots);
    ~FxFileScope();
    FxFileScope(const FxFileScope&) = delete;
    FxFileScope& operator=(const FxFileScope&) = delete;

private:
    std::span<const std::filesystem::path> previous_;
};

}  // namespace ls::reshade
