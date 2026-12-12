// How task and mesh programs run is a launch switch (mesh_mode.h): RX_VK_MESH_SHADERS=native or compute (else Automatic),
// RX_VK_FORCE_MESH_FALLBACK over it; and the device line says what the driver offers apart from this run's choice (#2245).
#include "check.h"
#include "gpu/vk/mesh_mode.h"
#include "source_text.h"

#include <cstring>

TEST_CASE("the switch chooses; any other value, or none, is Automatic") {
    using mesh_rule::choose;
    CHECK((choose(nullptr, nullptr).mode == 0 && !strcmp(choose(nullptr, nullptr).why, "the default")));
    CHECK((choose("native", nullptr).mode == 1 && !strcmp(choose("native", nullptr).why, "mesh_program_path (RX_VK_MESH_SHADERS)")));
    CHECK((choose("compute", nullptr).mode == 2 && !strcmp(choose("compute", nullptr).why, "mesh_program_path (RX_VK_MESH_SHADERS)")));
    CHECK((choose("Native", nullptr).mode == 1 && choose("COMPUTE", nullptr).mode == 2));
    CHECK((choose("", nullptr).mode == 0 && !strcmp(choose("", nullptr).why, "the default")));
    for (const char* other : {"1", "2", "0", "automatic", "nativ", "compute2", " native", "fallback"}) {
        CAPTURE(other);
        CHECK(choose(other, nullptr).mode == 0);
        CHECK(strstr(choose(other, nullptr).why, "mesh_program_path"));
    }
    // (RX_VK_FORCE_MESH_FALLBACK, set and not 0, is Compute over it)
    CHECK((choose("native", "1").mode == 2 && !strcmp(choose("native", "1").why, "RX_VK_FORCE_MESH_FALLBACK")));
    CHECK(choose(nullptr, "1").mode == 2);
    CHECK((choose("native", "0").mode == 1 && choose(nullptr, "0").mode == 0));
}

TEST_CASE("the device line: what the driver offers and what this run does") {
    using mesh_rule::device_note;
    CHECK(!strcmp(device_note(true, true, 0, false), "used"));
    CHECK(!strcmp(device_note(true, true, 1, false), "used"));
    CHECK(!strcmp(device_note(false, false, 0, false), "not offered by the driver"));
    CHECK(!strcmp(device_note(false, false, 2, false), "not offered by the driver"));
    const char* deck = device_note(true, false, 0, true);   // (a Steam Deck, Automatic)
    CHECK(!strncmp(deck, "offered by the driver but not used", 34));
    CHECK((strstr(deck, "RADV") && strstr(deck, "RX_VK_MESH_SHADERS=native")));
    const char* chosen = device_note(true, false, 2, false);
    CHECK((!strncmp(chosen, "offered by the driver but not used", 34) && strstr(chosen, "Compute") && !strstr(chosen, "RADV")));
    for (int mode = 0; mode < 3; mode++)   // (its readers take the text before "; mesh shaders": no ';' of its own)
        for (int bits = 0; bits < 8; bits++) {
            const char* note = device_note(bits & 1, (bits & 1) && (bits & 2), mode, bits & 4);
            CHECK((note && *note && !strchr(note, ';') && strcmp(note, "yes") && strcmp(note, "no")));
        }
}

TEST_CASE("create_device takes the mode from the rule and logs where it came from") {
    const std::string main_cpp = read_repo_file("gpu/vk/vk_main.cpp");
    const std::string device = src_block(main_cpp, "bool create_device() {");
    for (const char* n : {"mesh_rule::choose(setting_word(settings_start().mesh_program_path, {nullptr, \"native\", \"compute\"}),",
                          "getenv(\"RX_VK_FORCE_MESH_FALLBACK\"))", "logf(\"vk: mesh shaders: %s, from %s: %s\"",
                          "mesh_choice.why", "mesh_rule::device_note(dev.mesh_capable, dev.mesh_shader, mesh_mode, "})
        CHECK_MESSAGE(src_has(device, n), n);
    // (Automatic picks Compute with RADV alone, decided once the driver said who it is)
    const std::string rule = "if (mesh_mode_used == 0 && fadd_driver.driverID == VK_DRIVER_ID_MESA_RADV) mesh_mode_used = 2;";
    const size_t at = src_at(device, rule);
    CHECK(src_at(device, "p2.pNext = &fadd_driver;") < at);
    const size_t end = src_at(device, "if (mesh_mode_used == 2) dev.mesh_shader = false;");
    CHECK(!src_has(device.substr(at + rule.size(), end - at - rule.size()), "mesh_mode_used = 2"));
    const std::string init = src_block(main_cpp, "static const MkwVkRenderer* init_body(const MkwVkHost* h) {");
    const size_t line = src_at(init, "logf(\"vk: %s, Vulkan %u.%u, driver %#x; mesh shaders %s");
    const std::string log = init.substr(line, init.find(";\n", line) - line);
    CHECK((src_has(log, "mesh_note") && !src_has(log, "dev.mesh_shader ? \"yes\" : \"no\"")));
    // (an old mesh_shaders= line is one of Longshot's own: no mod's setting takes it)
    const std::string service = read_repo_file("game/crates/api/src/settings/service.rs");
    CHECK(src_has(service.substr(src_at(service, "pub const OWN_LINES")), "\"mesh_shaders\","));
}
