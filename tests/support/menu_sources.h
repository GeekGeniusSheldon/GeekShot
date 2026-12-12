// The renderer's side of the settings read as text (#1633, #2434), for the checks that look for an applier, a tx_ text or a
// lock by its text: renderer_text() the shared files (settings/settings.cpp, caps, actions, tick, bug_report, vk_stats,
// vk_startup, vk_drs, vk_auto), menu_sources() those, settings/module.h, the game's renderer reason codes and every other
// settings/*.cpp.
#pragma once
#include "check.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

inline const std::vector<std::string>& renderer_shared_files() {
    static const std::vector<std::string> f = {"settings/settings.cpp", "settings/caps.cpp", "settings/actions.cpp",
                                               "settings/tick.cpp", "settings/bug_report.cpp", "vk_stats.cpp",
                                               "vk_startup.cpp", "vk_drs.cpp", "vk_auto.cpp"};
    return f;
}

inline std::string renderer_text() {
    std::string out;
    for (const std::string& f : renderer_shared_files()) out += (out.empty() ? "" : "\n") + read_repo_file("gpu/vk/" + f);
    return out;
}

inline std::string menu_sources() {
    std::vector<std::string> others;
    for (const auto& e : std::filesystem::directory_iterator(repo_path("gpu/vk/settings"))) {
        const std::string name = e.path().filename().string();
        if (e.path().extension() != ".cpp") continue;
        const auto& shared = renderer_shared_files();
        if (std::find(shared.begin(), shared.end(), "settings/" + name) == shared.end()) others.push_back(name);
    }
    std::sort(others.begin(), others.end());
    std::string out = renderer_text() + "\n" + read_repo_file("gpu/vk/settings/module.h") + "\n" +
                      read_repo_file("game/crates/api/src/services/renderer_reasons.rs");
    for (const std::string& n : others) out += "\n" + read_repo_file("gpu/vk/settings/" + n);
    return out;
}
