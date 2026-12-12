// DLSS Frame Generation through Streamline (vk_dlssg.cpp, vk_dlssg_layer.cpp), the places the renderer hands over to it,
// read in their scope and order: the stubs of a build without Streamline; what is checked before sl.interposer.dll is
// loaded; its loader, Longshot's layer under it, its Reflex, the frame chain's inputs, the present and its hold; the
// renderer's own frame generation, NGX's and its Reflex standing aside; the Frame generation by row's restart; the folders
// NGX is told of; the exit. What they do when run: dlssg_hold, dlssg_frame_limit, dlssg_sl_log, dlssg_shutdown.
#include <filesystem>
#include <tuple>
#include <initializer_list>
#include <regex>
#include "std_all.h"
#include "check.h"
#include "source_text.h"
static std::string vk(const std::string& name) { return read_repo_file("gpu/vk/" + name); }

// (each marker found, each after the one before)
static void ordered(const std::string& text, std::initializer_list<const char*> markers, const char* what) {
    size_t last = 0;
    bool first = true, ok = true;
    for (const char* m : markers) {
        const size_t at = text.find(m);
        if (at == std::string::npos || (!first && at < last)) {
            ok = false;
            CHECK_MESSAGE(false, what, " (", m, ")");
            break;
        }
        last = at, first = false;
    }
    (void)ok;
}
// (part defines the function name: at a line's start, with a body)
static bool defined(const std::string& part, const std::string& name) {
    return std::regex_search(part, std::regex(R"((^|\n)\w[^;\n]*\b)" + name + R"(\([^;{]*\)\s*\{)"));
}
struct Parts { std::string sl, stubs; };
static Parts split(const std::string& text, const char* at) {
    const size_t i = text.find(at);
    REQUIRE_MESSAGE(i != std::string::npos, "no ", at);
    return {text.substr(0, i), text.substr(i + std::string(at).size())};
}

TEST_CASE("a build without Streamline has every function as a stub that says it is not there") {
    const std::string dlssg = vk("vk_dlssg.cpp"), layer = vk("vk_dlssg_layer.cpp");
    const Parts d = split(dlssg, "\n#else  // (no Streamline SDK in this build"), l = split(layer, "\n#else  // (no Streamline in this build");
    for (const auto& [header, parts, file] : {std::tuple{vk("vk_dlssg.h"), d, "vk_dlssg.cpp"}, std::tuple{vk("vk_dlssg_layer.h"), l, "vk_dlssg_layer.cpp"}}) {
        CAPTURE(file);
        std::vector<std::string> names;
        const std::regex fn(R"((?:^|\n)[^/\s][^;(]*\b(dlssg_\w+)\()");
        for (std::sregex_iterator m(header.begin(), header.end(), fn), end; m != end; ++m) names.push_back((*m)[1]);
        CHECK_MESSAGE(names.size() >= 6, "the header's functions were not found");
        for (const auto& name : names) {
            CAPTURE(name);
            CHECK_MESSAGE(defined(parts.sl, name), "not in Streamline's part");
            CHECK_MESSAGE(defined(parts.stubs, name), "not in the stubs' part");
        }
        CHECK_MESSAGE((!src_has(parts.stubs, "#include") && !src_has(parts.stubs, "sl::") && !src_has(parts.stubs, "logf(")),
                      "the stubs of a build without Streamline include, name or say something");
    }
    for (const char* stub : {"PFN_vkGetInstanceProcAddr dlssg_load() { return nullptr; }", "bool dlssg_loaded() { return false; }",
                             "bool dlssg_active() { return false; }", "const char* dlssg_instance_layer() { return nullptr; }",
                             "int dlssg_restart_needed() { return 0; }", "bool dlssg_toggles() { return false; }",
                             "int dlssg_upscaler(int row) { return row; }", "bool dlssg_upscaler_keeps_out() { return false; }",
                             "bool dlssg_hudless_wanted() { return false; }"})
        CHECK_MESSAGE(src_has(d.stubs, stub), "vk_dlssg.cpp: a build without Streamline does not say it is not there (", stub, ")");
    for (const char* stub : {"const char* dlssg_layer_prepare() { return nullptr; }", "bool dlssg_layer_toggle_wanted() { return false; }"})
        CHECK_MESSAGE(src_has(l.stubs, stub), "vk_dlssg_layer.cpp: a build without Streamline has a layer (", stub, ")");
    // (and nothing of Streamline's SDK is included outside LONGSHOT_SL)
    for (const auto& [text, file] : {std::pair{dlssg, "vk_dlssg.cpp"}, std::pair{layer, "vk_dlssg_layer.cpp"}}) {
        CAPTURE(file);
        const std::string rest = text.substr(src_at(text, "#include \"vk_dlssg") + std::string("#include \"vk_dlssg").size());
        std::smatch guard;
        REQUIRE_MESSAGE(std::regex_search(rest, guard, std::regex(R"((?:^|\n)#if(?:def LONGSHOT_SL\n| defined\(LONGSHOT_SL\)))")),
                        "no LONGSHOT_SL guard after its own header");
        const std::string before = rest.substr(0, guard.position(0));
        CHECK_MESSAGE((!src_has(before, "#include \"sl") && !src_has(before, "#include <windows.h>")), "Streamline's headers outside LONGSHOT_SL");
    }
}

TEST_CASE("the present: held with the queue's lock let go, then told to Streamline, before vkQueuePresentKHR; the HUD-less picture") {
    const std::string sl = split(vk("vk_dlssg.cpp"), "\n#else  // (no Streamline SDK in this build").sl;
    const std::string replay = vk("vk_replay.cpp");
    const std::string image = src_block(replay.substr(src_at(replay, "void present_image(VkImage src")), "void present_image_with_trial(");
    ordered(image, {"if (present_defer_into) {", "dlssg_hold("}, "present_image: a deferred present is held too (it is not shown yet)");
    const size_t held = image.rfind("\n    if (", src_at(image, "dlssg_hold("));
    REQUIRE(held != std::string::npos);
    ordered(image.substr(held), {"qk.unlock();", "dlssg_hold(present_shown_at, present_shown_wait);", "qk.lock();",
                                 "dlssg_before_present(src != VK_NULL_HANDLE);", "present_out(index, qk, trial, preview_path);"},
            "present_image: Streamline is not told about each present in its place, or the hold keeps the queue's lock");
    // (present_commit is the display threads' alone, and neither runs while Streamline makes the frames)
    CHECK_MESSAGE(!src_has(src_block(replay, "bool present_commit("), "dlssg_"), "present_commit: a call to Streamline where none runs");
    CHECK_MESSAGE(src_has(src_block(replay, "static bool present_out(uint32_t index, std::unique_lock<decltype(dev.present_mu)>& qk, "
                                            "OutputTrialSource trial, bool preview_path) {"), "vkQueuePresentKHR("),
                  "present_out no longer presents: Streamline's hook may not be before vkQueuePresentKHR");
    CHECK_MESSAGE(src_has(src_block(replay, "bool present_thread_on() {"), "static const bool on = !dlssg_loaded();"),
                  "present_thread_on: presents leave the render thread under Streamline's loader");
    CHECK_MESSAGE(src_has(image, "if (src) dlssg_backbuffer(rect.x, rect.y, rect.w, rect.h, dev.swap_extent.width, dev.swap_extent.height);"),
                  "present_image: DLSS-G is not told where the game's picture is in the swapchain image");
    // (#1075: the HUD-less colour made after the picture's own copy, before the painter's overlays and the present's word)
    ordered(image, {"blit_crop_to_rect(f.cmd, src, sw, sh, crop, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, rect);",
                    "if (src && dlssg_active() && dlssg_hudless_wanted()) {",
                    "framegen_hudless_for_dlssg(f.cmd, source_srgb ? VK_NULL_HANDLE : view, sw, sh, crop,",
                    "dlssg_hudless(f.cmd, hudless, hudless_view, dev.swap_format, dev.swap_extent.width, dev.swap_extent.height,",
                    "record_overlays(f.cmd,", "dlssg_before_present(src != VK_NULL_HANDLE);"},
            "present_image: Streamline's HUD-less picture is not made after the picture's copy, before the overlays");
    const std::string hudless = src_block(sl, "void dlssg_hudless(VkCommandBuffer cmd,");
    CHECK_MESSAGE(src_has(hudless, "if (!runs(s) || !dlssg_rules::asked(rows_now(s))) return;"),
                  "dlssg_hudless: goes to Streamline whether it runs, and the rows ask DLSS FG, or not");
    ordered(hudless, {"sl::ResourceTag none(nullptr, sl::kBufferTypeHUDLessColor", "(void)s.set_tag(*t, viewport, &none, 1, nullptr);",
                      "sl::ResourceTag(&r, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eOnlyValidNow,",
                      "sl::ResourceTag(nullptr, sl::kBufferTypeBackbuffer, sl::ResourceLifecycle{}, &extent)",
                      "s.set_tag(*t, viewport, tags, s.rect ? 2 : 1, reinterpret_cast<sl::CommandBuffer*>(cmd))", "if (on) s.hudless_given++;"},
            "dlssg_hudless: a present without a HUD-less picture keeps the last one's, or the one given is not copied in the present's command buffer");
    CHECK_MESSAGE((src_has(hudless, "const bool sub = s.rect && (x || y || w != full_w || h != full_h);") &&
                   src_has(hudless, "sl::Extent{y, x, w, h} : sl::Extent{0, 0, full_w, full_h}")),
                  "dlssg_hudless: the HUD-less extent is not the back buffer's (RX_VK_DLSSG_RECT: the picture's place; else all)");
    const std::string doit = src_block(replay, "void do_present(const nvn_tex* t, const int crop[4], uint64_t native_generation = 0) {");
    CHECK_MESSAGE((src_has(doit, "const bool hudless_view = tex && dlssg_hudless_wanted() && dlssg_making() == 1;") &&
                   src_has(doit, "if (tex && !dev.offscreen && (direct_scale || hudless_view)) {")),
                  "do_present: no sampled view of the picture for Streamline's HUD-less picture in a present without the scale pass");
    CHECK_MESSAGE(src_has(image, "framegen_hudless_for_dlssg(f.cmd, source_srgb ? VK_NULL_HANDLE : view,"),
                  "present_image: a HUD-less picture copied through an sRGB view (decoded, not encoded as the picture)");
    CHECK_MESSAGE(src_has(src_block(sl, "bool dlssg_hudless_wanted() {"), "static const bool on = env_switch(\"RX_VK_DLSSG_HUDLESS\") != 0;"),
                  "dlssg_hudless_wanted: RX_VK_DLSSG_HUDLESS is not its switch, read once");
    // (the frame chain's depth and motion, once its engine drew them, copyable by Streamline)
    const std::string temporal = vk("vk_temporal.cpp");
    const std::string engine = src_block(temporal, "bool draw_engine(");
    ordered(engine, {"engine.e->evaluate(cmd, f)", "dlssg_inputs(cmd, f, cam.projection, cam.current, cam.jitter, motion);", "s.last_frame = now;"},
            "draw_engine: Streamline's inputs are not the chain's frame");
    CHECK_MESSAGE((src_has(engine, "const VkImageUsageFlags copied = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;") && src_has(engine, "iw, ih, copied)") &&
                   src_has(engine, "| copied)")),
                  "draw_engine: the depth and the motion cannot be copied by Streamline (TRANSFER_SRC)");
    CHECK_MESSAGE(src_has(src_block(temporal, "void temporal_note_scene_draw("), "std::memcpy(k.projection, c + 0x70 / 4"),
                  "temporal_note_scene_draw: the scene camera's projection (0x70) is not kept for DLSS Frame Generation");
    // (no invalid motion value of 0, which marked every pixel that did not move as invalid)
    CHECK_MESSAGE(!std::regex_search(src_block(sl, "void dlssg_inputs("), std::regex(R"(motionVectorsInvalidValue\s*=)")),
                  "dlssg_inputs: motionVectorsInvalidValue set (0 marked every still pixel invalid)");
}
