// Intel XeSS's rules (xess_rules.h): the preset a render size takes, the menu's names for the Render resolution's stops
// (upscaler_rows.h), where libxess.dll is looked for, RX_VK_XESS; and from the sources: the DLL loaded at run time only,
// never linked or in the repo, every XessWhy said by vk_xess.cpp, the presets xess.h's.
#include "check.h"
#include "src_rules.h"
#include "std_all.h"
#include <filesystem>
#include <regex>
#include "gpu/vk/xess_rules.h"
#include "gpu/vk/upscaler_rows.h"
#define NAMED(what, cond) CHECK_MESSAGE((cond), what)
namespace xr = mkwvk::xess_rules;
namespace ur = mkwvk::upscaler_rows;
static int at(int percent) {   // (the preset for a share of 3840x2160, as the menu's twelfths make it)
    const int k = (int)(percent * 12 / 100.0f + 0.5f);
    return xr::preset_for((3840u * (unsigned)k + 11u) / 12u, 2160u * (unsigned)k / 12u, 3840, 2160, false);
}

TEST_CASE("presets, the menu's names, the library's folders, RX_VK_XESS") {
    NAMED("ratios", xr::min_input(3840, xr::ULTRA_QUALITY) == 2560 && xr::min_input(2160, xr::ULTRA_PERFORMANCE) == 720 &&
                        xr::min_input(2160, xr::BALANCED) == 1080 && xr::min_input(100, xr::NATIVE_AA) == 100 &&
                        xr::min_input(1, xr::ULTRA_PERFORMANCE) == 1);
    NAMED("92% Ultra Quality Plus", at(92) == xr::ULTRA_QUALITY_PLUS);
    NAMED("83% Ultra Quality Plus", at(83) == xr::ULTRA_QUALITY_PLUS);
    NAMED("75% Ultra Quality (past 1.3x)", at(75) == xr::ULTRA_QUALITY);
    NAMED("67% Ultra Quality", at(67) == xr::ULTRA_QUALITY);
    NAMED("58% Balanced", at(58) == xr::BALANCED);
    NAMED("50% Balanced", at(50) == xr::BALANCED);
    NAMED("42% Ultra Performance", at(42) == xr::ULTRA_PERFORMANCE);
    NAMED("33% Ultra Performance", at(33) == xr::ULTRA_PERFORMANCE);
    NAMED("100% scaled: Ultra Quality Plus", xr::preset_for(3840, 2160, 3840, 2160, false) == xr::ULTRA_QUALITY_PLUS);
    NAMED("native", xr::preset_for(3840, 2160, 3840, 2160, true) == xr::NATIVE_AA &&
                        xr::preset_for(2560, 1440, 3840, 2160, true) == -1);
    NAMED("past 3x", xr::preset_for(1279, 719, 3840, 2160, false) == -1 &&
                         xr::preset_for(1280, 720, 3840, 2160, false) == xr::ULTRA_PERFORMANCE);
    NAMED("larger than the output", xr::preset_for(3841, 2160, 3840, 2160, false) == -1 &&
                                        xr::preset_for(0, 2160, 3840, 2160, false) == -1);
    NAMED("each axis", xr::preset_for(3840, 1000, 3840, 2160, false) == xr::PERFORMANCE);
    // the library's own ranges are taken over the rounding
    xr::Range r[xr::kPresets];
    for (int p = 0; p < xr::kPresets; p++) r[p] = {3000, 2000};
    NAMED("library ranges", xr::preset_for(2999, 2100, 3840, 2160, false, r) == -1 &&
                                xr::preset_for(3000, 2000, 3840, 2160, false, r) == xr::ULTRA_QUALITY_PLUS);
    // the menu's names (upscaler_rows.h, which the menu shows) are the presets' for every share it has
    for (int v = 0; v < 16; v++) {
        const int p = ur::percent(v);
        const char* a = ur::xess_mode_name(v);
        const char* b = xr::share_name(p);
        if (p == 100) continue;   // (100%: no stop of XeSS's slider; Native is its Native AA)
        CAPTURE(p);
        CHECK((!a || !b ? a == b : std::strcmp(a, b) == 0));
    }
    const auto& xess_spec = mkwvk::upscaler_spec::spec_of(mkwvk::upscaler_spec::Upscaler::Xess);
    for (int s = mkwvk::scale_twelfth::kMinTwelfth; s < mkwvk::scale_twelfth::kMaxTwelfth; s++)
        if (mkwvk::upscaler_spec::has_twelfth(xess_spec.manual_twelfths, s))
            NAMED("every scaled slider stop has a name", ur::xess_mode_name(s) != nullptr);
    NAMED("Auto has none", !xr::share_name(0) && !ur::xess_mode_name(0));
    // where libxess.dll is looked for
    auto d = xr::library_dirs("C:\\xess", "C:\\ls\\bin", "C:\\game");
    NAMED("dirs with the env", d.size() == 3 && d[0] == "C:\\xess" && d[1] == "C:\\ls\\bin" && d[2] == "C:\\game");
    d = xr::library_dirs(nullptr, "C:\\ls\\bin", "C:\\game");
    NAMED("dirs without", d.size() == 2 && d[0] == "C:\\ls\\bin" && d[1] == "C:\\game");
    d = xr::library_dirs("", "C:\\g", "C:\\g");
    NAMED("dirs once each", d.size() == 1 && d[0] == "C:\\g");
    d = xr::library_dirs("C:\\g", "C:\\g", "");
    NAMED("env equal to the exe's", d.size() == 1);
    NAMED("env mode", xr::env_mode(nullptr) == -1 && xr::env_mode("") == -1 && xr::env_mode("0") == 0 &&
                          xr::env_mode("1") == 1 && xr::env_mode("2") == 2 && xr::env_mode("-3") == -1);
}

TEST_CASE("libxess loaded at run time only; every reason said; the presets xess.h's") {
    const std::string xess = read_repo_file("gpu/vk/vk_xess.cpp");
    CHECK(src_has(xess, "LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS"));
    std::string code;   // (the code, not what its comments say)
    for (size_t i = 0; i < xess.size(); i++) {
        if (xess.compare(i, 2, "//") == 0) i = std::min(xess.find('\n', i), xess.size()) - 1;
        else if (xess.compare(i, 2, "/*") == 0) i = std::min(xess.find("*/", i + 2), xess.size() - 2) + 1;
        else code += xess[i];
    }
    std::string build;
    for (const auto& e : std::filesystem::recursive_directory_iterator(repo_path("builder/crates/build-compile/src")))
        if (e.path().extension() == ".rs") build += read_file(e.path().string());
    CHECK(!std::regex_search(code, std::regex(R"(#\s*define\s+XESS_SHARED_LIB)")));
    CHECK(!std::regex_search(build + code, std::regex(R"(libxess\.lib|-lxess|-llibxess)")));
    for (auto it = std::filesystem::recursive_directory_iterator(repo_path(""), std::filesystem::directory_options::skip_permission_denied); it != std::filesystem::recursive_directory_iterator(); ++it) {
        const std::string name = it->path().filename().string();
        if (it->is_directory() && (name == ".git" || name == ".jj" || name == "build" || name == "target" || name == "node_modules")) {
            it.disable_recursion_pending();
            continue;
        }
        CAPTURE(name);
        CHECK((name != "libxess.dll" && name != "libxess.lib"));
    }
    std::smatch m;
    const std::string header = read_repo_file("gpu/vk/vk_xess.h");
    REQUIRE(std::regex_search(header, m, std::regex(R"(enum XessWhy \{([^}]*)\})")));
    std::vector<std::string> whys;
    const std::string list = m[1];
    const std::regex word(R"(\w+)");
    for (std::sregex_iterator w(list.begin(), list.end(), word), end; w != end; ++w) whys.push_back(w->str());
    REQUIRE(whys.size() >= 2);
    CHECK(whys.back() == "XESS_WHY_COUNT");
    for (size_t i = 1; i + 1 < whys.size(); i++) CHECK_MESSAGE(src_has(xess, whys[i]), "vk_xess.cpp never says ", whys[i]);
    const std::string api = read_repo_file("third_party/xess/inc/xess/xess.h"), rules = read_repo_file("gpu/vk/xess_rules.h");
    std::string want;
    for (const char* n : {"ULTRA_QUALITY_PLUS", "ULTRA_QUALITY", "QUALITY", "BALANCED", "PERFORMANCE", "ULTRA_PERFORMANCE", "AA"}) {
        REQUIRE(std::regex_search(api, m, std::regex(std::string("XESS_QUALITY_SETTING_") + n + R"( = (\d+),)")));
        want += (want.empty() ? "" : ",") + m[1].str();
    }
    REQUIRE(std::regex_search(rules, m, std::regex(R"(constexpr int kQuality\[kPresets\] = \{([^}]*)\})")));
    CHECK(std::regex_replace(m[1].str(), std::regex("\\s"), "") == want);
}
