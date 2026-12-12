// The scaling rows (the Upscaler, Render resolution, the Window scaling filter ...): their declarations and tabs, the keys
// saved before, and the renderer's wiring of each Upscaler choice (Off, MAKO, FSR 3.1 on the chain, #1829).
// upscaler_rows.h's values are checked here (ls_test upscaler_rows_values).
#include "check.h"
#include "menu_sources.h"
#include "mod_toml.h"
#include "src_rules.h"

static std::string setting(const std::string& id) {   // (the declaration in whichever mod has it)
    for (const auto& e : std::filesystem::directory_iterator(repo_path("game/mods")))
        if (std::filesystem::exists(e.path() / "mod.toml")) {
            const std::string s = mod_setting(read_file((e.path() / "mod.toml").string()), id);
            if (!s.empty()) return s;
        }
    return "";
}

TEST_CASE("the scaling rows: declared, placed in the picture's order, saved under their old keys") {
    for (const char* k : {"output_res", "upscaling", "nvidia_reflex", "frame_generation", "frame_generation_by", "dlss", "dlss_model",
                          "resolution", "sharpness"}) {   // (the order within a tab is the menu mod's own test's)
        CAPTURE(k);
        const bool display = std::string(k).find("dlss") != 0 && std::string(k) != "resolution" && std::string(k) != "sharpness";
        CHECK(src_has(setting(k), std::string("place = { tab = \"") + (display ? "display" : "graphics") + "\""));
    }
    CHECK(setting("nvidia_dlss").empty());
    CHECK(setting("amd_fsr_4").empty());
    for (auto [key, label] : {std::pair{"resolution", "Render resolution"}, {"upscaling", "Window scaling filter"}, {"dlss", "Upscaler"}}) {
        CAPTURE(key);
        CHECK(toml_line(setting(key), "label") == std::string("\"") + label + "\"");
        CHECK(toml_line(setting(key), "store") == "\"options\"");
    }
    CHECK(setting("dlss").find("needs = \"") != std::string::npos);   // (an option's capability: in its table)
    CHECK(toml_line(setting("dlss_model"), "needs") == "\"dlss\"");
    CHECK(toml_line(setting("nvidia_reflex"), "needs") == "\"reflex\"");
    CHECK(toml_line(setting("amd_anti-lag_2"), "needs") == "\"antiLag\"");
    const std::string hdr = read_repo_file("game/mods/hdr/mod.toml");
    for (const char* k : {"hdr_paper_white", "hdr_peak_brightness", "hdr_contrast"}) CHECK(toml_line(mod_setting(hdr, k), "shownIf") == "\"hdr\"");
    CHECK(toml_line(setting("dlss_model"), "presetExempt") == "true");
    CHECK((toml_line(setting("dlss_model"), "restart").empty() || toml_line(setting("dlss_model"), "restart") == "false"));
}
