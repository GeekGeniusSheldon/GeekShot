// AMD Windows RDNA 2 (Navi 21-23) runs mesh-only and task + mesh draws through the compute fallback, with Native, the setting
// and the switches over it, and the program cache's stamp keeps them apart (vk_main.cpp, vk_internal.h, vk_shader.cpp, cut;
// TEST_WINDOWS 0/1 for each side). And RADV keeps the optimizer on task and mesh programs (#1000).
#include "check.h"
#include "source_text.h"
#include "mesh_mode.h"
#include "settings_stand_in.h"
thread_local bool mesh_fallback_forced = false;
struct Device {
    struct { unsigned vendorID, deviceID; } props;
    bool mesh_shader = true, mesh_fallback = false, task_mesh_fallback = false, mesh_only_fallback = false;
#include "cut/mesh_uses_fallback.inc"
};
Device choose(unsigned vendor, unsigned device, int mesh_mode, const char* setting, bool can_address = true, bool no_fallback = false) {
    Device dev{{vendor, device}};
    const struct { bool bufferDeviceAddress; } f12{can_address};
    const auto env_on = [no_fallback](const char*) { return no_fallback; };
    mkwvk::test_settings().task_mesh_fallback = !setting ? 0 : setting[0] == '1' ? 2 : 1;
#include "cut/mesh_rdna2_setup.inc"
    return dev;
}
struct Profile { bool need_mesh_num_workgroups = false; } the_profile;
const Profile& profile() { return the_profile; }
uint32_t cache_mesh_key(const Device& dev) {
#include "cut/mesh_stamp.inc"
    ;
    return mesh;
}

TEST_CASE("RDNA 2's mesh routing and the cache's stamp") {
    constexpr unsigned amd = 0x1002, nvidia = 0x10de, rx6800xt = 0x73bf, rx6500xt = 0x743f;
    for (const unsigned id : {rx6800xt, 0x73dfu, 0x73ffu}) {
        CAPTURE(id);
        for (bool task : {false, true}) {
            CHECK(choose(amd, id, 0, nullptr).uses_mesh_fallback(task) == bool(TEST_WINDOWS));
            CHECK_FALSE(choose(amd, id, 1, nullptr).uses_mesh_fallback(task));   // Native
            CHECK_FALSE(choose(amd, id, 0, "0").uses_mesh_fallback(task));       // the setting Off
        }
        CHECK_FALSE(choose(amd, id, 0, nullptr, false).uses_mesh_fallback(false));        // no buffer addresses
        CHECK_FALSE(choose(amd, id, 0, nullptr, true, true).uses_mesh_fallback(false));   // RX_VK_NO_MESH_FALLBACK
    }
    const Device other = choose(nvidia, rx6800xt, 0, "1");
    CHECK_FALSE(other.uses_mesh_fallback(false));   // forced elsewhere: task draws only
    CHECK(other.uses_mesh_fallback(true));
    CHECK_FALSE(choose(amd, rx6500xt, 0, nullptr).uses_mesh_fallback(false));   // Navi 24 keeps native mesh-only
    const Device rdna2 = choose(amd, rx6800xt, 0, "1");
    CHECK((cache_mesh_key(rdna2) != cache_mesh_key(other)) == bool(TEST_WINDOWS));
    const uint32_t plain = cache_mesh_key(rdna2);
    the_profile.need_mesh_num_workgroups = true;   // (RADV's NumWorkgroups workaround)
    CHECK(cache_mesh_key(rdna2) != plain);
    the_profile.need_mesh_num_workgroups = false;
    Device compute = rdna2;
    compute.mesh_fallback = true;
    CHECK(compute.uses_mesh_fallback(false));
}

TEST_CASE("RADV keeps the optimizer on task and mesh programs; RX_VK_MESH_OPT=1 everywhere") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const size_t at = src_at(draw, "static const bool amd =");
    const std::string rule = draw.substr(at, src_at(draw, "told++", at) - at);
    for (const char* n : {"dev.props.vendorID == 0x1002", "dev.driver_id != VK_DRIVER_ID_MESA_RADV", "settings_start().mesh_optimizer",
                          "if (amd && !mesh_opt)", "VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT"})
        CHECK_MESSAGE(src_has(rule, n), n);
}
