// An Upscaler change keeps the saved Render resolution (#2434 f): the renderer snaps it to the Upscaler only where it
// runs it, and nothing moves the line on an Upscaler change; Auto's tuning moves it as the game's setting, on Auto alone.
#include "check.h"
#include "menu_sources.h"
#include "src_rules.h"

TEST_CASE("the saved Render resolution comes back with the Upscaler that had it") {
    const std::string menu = renderer_text();
    src_has_all(src_block(menu, "int resolution_scale() {"), {"ur::snap_render(upscaler(), opts.resolution)"});
    const std::string applier = repo_block("gpu/vk/settings/upscaler.cpp", "ON_SETTINGS(upscaler, \"dlss\", \"dlss_model\", \"fsr4_model\", \"resolution\") {");
    const size_t dlss = src_at(applier, "if (take_setting(opts.dlss,"), model = src_at(applier, "if (take_setting(opts.dlss_model,");
    CHECK_FALSE(src_has(applier.substr(dlss, model - dlss), "opts.resolution"));
    src_has_all(applier, {"take_setting(opts.resolution, now.resolution)"});
    CHECK_FALSE(src_has(src_block(menu, "void auto_tune_measure(double gpu_ms, double draws, double fps) {"), "opts.resolution"));
    const std::string now = "game/crates/longshot-game/src/settings_now.rs";
    CHECK_FALSE(src_has(repo_block(now, "fn rules_after(&self, key: &str) {"), "key == \"dlss\""));
    src_has_all(repo_block(now, "pub fn take_facts(&self) {"), {"on_auto", "self.put(\"resolution\""});
}
