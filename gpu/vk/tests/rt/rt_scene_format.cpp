// Ray tracing under Native HDR's RGBA16F scene (rt_scene_format.h): the scene's format per target, no part or shader asking for
// B10G11R11 itself, and each recipe that writes the scene with its RGBA16F twin, included by the renderer.
#include "check.h"
#include "src_rules.h"
#include "gpu/vk/rt_scene_format.h"

#include "std_all.h"
#include <cctype>
#include <filesystem>
#include <regex>

namespace rt = mkwvk::rt;

TEST_CASE("the scene's format: B10G11R11 always, RGBA16F only while the scene is one") {
    constexpr uint32_t kRGBA8 = 37, kRGBA16F = 97, kB10G11R11 = 122, kRGBA32F = 109, kD32 = 126;
    CHECK(rt::scene_format_of(kB10G11R11, false) == rt::kSceneB10G11R11);
    CHECK(rt::scene_format_of(kB10G11R11, true) == rt::kSceneB10G11R11);
    CHECK(rt::scene_format_of(kRGBA16F, true) == rt::kSceneRGBA16F);
    CHECK(rt::scene_format_of(kRGBA16F, false) == rt::kSceneNone);
    for (uint32_t f : {kRGBA8, kRGBA32F, kD32}) CHECK(rt::scene_format_of(f, true) == rt::kSceneNone);
    CHECK((rt::kFormatB10G11R11 == kB10G11R11 && rt::kFormatRGBA16F == kRGBA16F));
    CHECK((rt::kSceneB10G11R11 == 0 && rt::kSceneRGBA16F == 1));
}

// The names in dir that start with prefix and end with ext, sorted.
static std::vector<std::string> files(const char* dir, const std::string& prefix, std::initializer_list<const char*> exts) {
    std::vector<std::string> out;
    for (const auto& e : std::filesystem::directory_iterator(repo_path(dir))) {
        const std::string n = e.path().filename().string();
        for (const char* x : exts)
            if (n.rfind(prefix, 0) == 0 && e.path().extension() == x) out.push_back(n);
    }
    std::sort(out.begin(), out.end());
    return out;
}

TEST_CASE("every ray tracing part and shader takes the scene's format, and each scene build has its RGBA16F twin") {
    std::string renderer;
    for (const std::string& n : files("gpu/vk", "vk_rt", {".cpp"})) {
        const std::string t = read_repo_file("gpu/vk/" + n);
        CAPTURE(n);
        CHECK(!src_has(t, "VK_FORMAT_B10G11R11_UFLOAT_PACK32"));
        renderer += t;
    }
    for (const char* n : {"vk_rt_scene.cpp", "vk_rt_mask.cpp", "vk_rt_gi.cpp", "vk_rt_refl.cpp", "vk_rt_lamps.cpp"})
        CHECK_MESSAGE(src_has(read_repo_file(std::string("gpu/vk/") + n), "scene_color(at.color_format[0])"), n);
    std::set<std::string> users;
    for (const std::string& n : files("gpu/vk/shaders", "rt_", {".comp", ".frag"})) {
        const std::string t = read_repo_file("gpu/vk/shaders/" + n);
        CAPTURE(n);
        CHECK(!src_has(t, "r11f_g11f_b10f"));
        if (!src_has(t, "#include \"rt_scene_format.glsl\"")) continue;
        users.insert(n);
        CHECK(src_has(t, "RT_SCENE_FORMAT"));
    }
    for (const char* n : {"rt_gi_apply.comp", "rt_lamps.comp", "rt_refl_debug.comp", "rt_scene_debug.comp"}) CHECK(users.count(n));
    // recipes.toml's builtin list: { name, source, defines }; a twin is the same with SCENE_RGBA16F, named <name>_rgba
    const std::string recipes = read_repo_file("gpu/vk/shaders/recipes.toml");
    const std::string list = recipes.substr(recipes.find("\nbuiltin = ["));
    std::map<std::string, std::pair<std::string, std::string>> by_name;   // name -> (source, defines)
    const std::regex row(R"re(\{ name = "(\w+)", source = "([\w.]+)")re");
    for (size_t at = 0, nl; at < list.size(); at = nl + 1) {
        nl = list.find('\n', at);
        if (nl == std::string::npos) nl = list.size();
        const std::string line = list.substr(at, nl - at);
        std::smatch m;
        if (!std::regex_search(line, m, row)) continue;
        const size_t d = line.find("defines = [");
        by_name[m[1]] = {m[2], d == std::string::npos ? "" : line.substr(d, line.find(']', d) - d)};
    }
    int twins = 0;
    for (const auto& [name, r] : by_name) {
        if (!users.count(r.first) || src_has(r.second, "SCENE_RGBA16F")) continue;
        const std::string twin = name.substr(0, name.rfind("_comp")) + "_rgba_comp";
        CAPTURE(name);
        REQUIRE(by_name.count(twin));
        CHECK(by_name[twin].first == r.first);
        CHECK(src_has(by_name[twin].second, "SCENE_RGBA16F"));
        for (const std::string& n : {name, twin}) {
            CHECK(src_has(renderer, "#include \"shaders/" + n + "_spv.h\""));
            std::string up = n;
            for (char& c : up) c = (char)toupper(c);
            CHECK(src_has(renderer, up + "_SPV"));
        }
        twins++;
    }
    CHECK(twins >= 10);
    CHECK(src_count(read_repo_file("gpu/vk/shaders/rt_refl_debug.comp"), "was.a)") == 2);
}
