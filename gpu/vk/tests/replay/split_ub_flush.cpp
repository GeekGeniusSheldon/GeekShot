// A split submission writes the stream's uniform updates once, at its last part, on Intel without VRAM mirrors (#999's white
// flashes); elsewhere, or with split_ub_flush On, at each part's end. The decision is split_part's (vk_replay.cpp, cut).
#include "check.h"
#include "src_rules.h"
#include "device_policy.h"

static struct { mkwvk::DevicePolicy policy; } dev;

static bool part_flush_for(int value, unsigned vendor, bool mirrored) {
    LsSettings s{};
    s.split_ub_flush = value;
    mkwvk::DeviceFacts f;
    f.vendor_id = vendor;
    f.device_type = mirrored ? VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU : VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    dev.policy = mkwvk::device_policy(f);
    mkwvk::device_policy_settings(dev.policy, f, s);
    REQUIRE(dev.policy.mirrors == mirrored);
#include "cut/split_ub_decision.inc"
    return part_flush;
}

TEST_CASE("Intel without mirrors writes at the last part; elsewhere each part's end; the setting either way") {
    for (int value : {0, 1, 2, 3})   // (Auto, Off, On; a value no choice has is Auto)
        for (unsigned vendor : {0x8086u, 0x1002u, 0x10DEu})
            for (bool mirrored : {false, true}) {
                const bool want = value == 2 || (value != 1 && !(vendor == 0x8086 && !mirrored));
                CAPTURE(value);
                CAPTURE(vendor);
                CAPTURE(mirrored);
                CHECK(part_flush_for(value, vendor, mirrored) == want);
            }
}

TEST_CASE("split_part writes the updates and moves the window only under part_flush; the last part writes them all") {
    const std::string src = read_repo_file("gpu/vk/vk_replay.cpp");
    std::string split = src_block(src, "void split_part(VkCommandBuffer& cmd) {"), code;
    for (size_t at = 0; at < split.size();) {   // (comments out)
        const size_t nl = split.find('\n', at), end = nl == std::string::npos ? split.size() : nl;
        const std::string line = split.substr(at, end - at);
        code += line.substr(0, line.find("//")) + "\n", at = end + 1;
    }
    CHECK(src_count(code, "flush_ub_updates(") == 1);
    CHECK(src_count(code, "ub_first_of_recording =") == 1);
    src_has_all(code, {"if (part_flush) flush_ub_updates(cmd);", "if (part_flush) ub_first_of_recording = ub_updates.size();"});
    src_has_all(src_block(src, "void finish_recording(uint64_t value) {"), {"flush_ub_updates(r.cmd);"});
    src_has_all(src_block(src, "void flush_ub_updates(VkCommandBuffer cmd, size_t end = SIZE_MAX) {"),
                {"for (size_t i = ub_first_of_recording; i < end; i++)"});
}
