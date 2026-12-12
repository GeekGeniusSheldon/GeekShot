// The indexed descriptor arrays the programs declare, counted by stage, kind and size, the ones near a limit named
// (gpu/vk/descriptor_array_census.h): host_info() gives the translator no device limits, so a dynamic array is sized up to
// 1024 on every GPU, and Apple's M1/M2 reach 996 samplers a stage. Compiled with windows.h's macros defined (near, far,
// small, interface ...) as vk_programs.cpp includes it. And where the program cache counts and logs it, outside the
// translator's stamp.
#include "check.h"
#include "std_all.h"
#include <utility>
// (what windows.h defines, which vk_programs.cpp has included when it reaches the census header)
#define near
#define far
#define IN
#define OUT
#define small char
#define interface struct
#include "gpu/vk/descriptor_array_census.h"
#undef near
#undef far
#undef IN
#undef OUT
#undef small
#undef interface
using namespace mkwvk;
struct D { unsigned count; };
struct Info {   // (Shader::Info's four lists; each descriptor has a count)
    std::vector<D> texture_descriptors, texture_buffer_descriptors, image_descriptors, image_buffer_descriptors;
};
constexpr uint32_t VERTEX = 0x1, GEOMETRY = 0x8, FRAGMENT = 0x10, COMPUTE = 0x20, TASK = 0x40, MESH = 0x80;
Info make(std::vector<unsigned> t, std::vector<unsigned> tb = {}, std::vector<unsigned> i = {}, std::vector<unsigned> ib = {}) {
    Info info;
    for (unsigned c : t) info.texture_descriptors.push_back({c});
    for (unsigned c : tb) info.texture_buffer_descriptors.push_back({c});
    for (unsigned c : i) info.image_descriptors.push_back({c});
    for (unsigned c : ib) info.image_buffer_descriptors.push_back({c});
    return info;
}
static void run(ArrayCensus& c, bool many, std::vector<std::string>& out) {
    std::vector<std::string> lines;
    c.note(0xa, 0, FRAGMENT, make({1, 1024, 64}, {2}, {3}, {2}), lines);   // (a dynamic array at the cap, a handle table, F1's three)
    c.note(0xa, 0, FRAGMENT, make({1, 1024, 64, 1024}), lines);            // (another variant of the same stage: not counted again)
    c.note(0xa, 1, VERTEX, make({1, 1}), lines);                           // (no array)
    c.note(0xb, 0, COMPUTE, make({996}, {}, {1}), lines);                  // (near the cap; 996 samplers is the M1's and M2's own)
    c.note(0xc, 0, COMPUTE, make({8}), lines);                             // (a mesh fallback's task stage, as compute)
    c.note(0xc, 1, COMPUTE, make({}, {}, {}, {4}), lines);                 // (its mesh stage)
    c.note(0xc, 2, VERTEX, make({}), lines);                               // (its generated vertex stage: no descriptors)
    c.note(0xc, 3, FRAGMENT, make({17}), lines);                           // (17 samplers: past MoltenVK's 16)
    c.note(0xd, 0, TASK, make({2}), lines);
    c.note(0xd, 1, MESH, make({300, 700}), lines);                         // (1000 samplers: past the M1's and M2's 996)
    c.note(0xe, 0, GEOMETRY, make({1024}), lines);                         // (a stage the census does not know: left out)
    if (many)
        for (uint64_t k = 0; k < 40; k++) c.note(0x100 + k, 0, FRAGMENT, make({1000}), lines);
    for (const std::string& line : lines) out.push_back("LOG " + line);
    for (const std::string& line : c.summary("close")) out.push_back("SUMMARY " + line);
}
static std::string f(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static std::string f(const char* fmt, ...) {
    char b[1024];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    return b;
}
static std::string head(unsigned key, const char* stage) {
    return f("LOG vk: indexed descriptor array, program %016x's %s stage: ", key, stage);
}
static const char* kCapLine = "at the translator's cap of 1024 elements, its default limit (the game's may be longer)";
static const char* kNear = "near the translator's cap of 1024 elements";
static std::string apple(int n) { return f("the stage's %d samplers pass the 996 that an Apple M1 or M2 stage reaches through an argument buffer", n); }
static std::string samplers(int n) { return f("the stage's %d samplers pass this GPU's maxPerStageDescriptorSamplers (16)", n); }
static std::string sampled(int n) { return f("the stage's %d sampled images pass this GPU's maxPerStageDescriptorSampledImages (256)", n); }
static std::string join(std::vector<std::string> v) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) s += (i ? "; " : "") + v[i];
    return s;
}
static std::vector<std::string> stages(const std::string& fragment_textures) {
    return {"SUMMARY vk: indexed descriptor arrays (close), fragment stages: " + fragment_textures +
                "1 texture buffer (2-16: 1), 1 storage image (2-16: 1), 1 image buffer (2-16: 1); the longest 1024",
            "SUMMARY vk: indexed descriptor arrays (close), compute stages: 2 texture (2-16: 1, 996-1023: 1), 1 image buffer (2-16: 1); "
            "the longest 996",
            "SUMMARY vk: indexed descriptor arrays (close), task stages: 1 texture (2-16: 1); the longest 2",
            "SUMMARY vk: indexed descriptor arrays (close), mesh stages: 2 texture (257-995: 2); the longest 700"};
}
static void same(const std::vector<std::string>& got, const std::vector<std::string>& want) {
    CHECK(got.size() == want.size());
    for (size_t i = 0; i < std::max(got.size(), want.size()); i++) {
        CAPTURE(i);
        CHECK((i < got.size() ? got[i] : "(none)") == (i < want.size() ? want[i] : "(none)"));
    }
}

TEST_CASE("the census: counted by stage, kind and size, near a limit named, summed up") {
    CHECK(ArrayCensus::kCap == 1024u);
    const std::vector<std::pair<std::string, uint32_t>> vk = {{"vertex", 0x1}, {"fragment", 0x10}, {"compute", 0x20}, {"task", 0x40}, {"mesh", 0x80}};
    REQUIRE(ArrayCensus::kStages == (int)vk.size());
    for (int s = 0; s < ArrayCensus::kStages; s++) {
        CHECK(std::string(ArrayCensus::kStageNames[s]) == vk[s].first);
        CHECK(ArrayCensus::kStageBits[s] == vk[s].second);
    }
    SUBCASE("none") {
        ArrayCensus none;
        std::vector<std::string> lines, out;
        none.note(0x1, 0, VERTEX, make({1}, {1}), lines);
        none.note(0x1, 1, FRAGMENT, make({1, 1}), lines);
        for (const std::string& line : lines) out.push_back("LOG " + line);
        for (const std::string& line : none.summary("the preparation")) out.push_back("SUMMARY " + line);
        same(out, {"SUMMARY vk: indexed descriptor arrays (the preparation): none in 2 program stages"});
    }
    SUBCASE("any GPU") {
        ArrayCensus any;
        std::vector<std::string> out;
        run(any, false, out);
        std::vector<std::string> want = {
            head(0xa, "fragment") + "texture[1024]: " + kCapLine + "; " + apple(1089),
            head(0xa, "fragment") + "texture[64]: " + apple(1089),
            head(0xb, "compute") + "texture[996]: " + kNear,
            head(0xd, "mesh") + "texture[300]: " + apple(1000),
            head(0xd, "mesh") + "texture[700]: " + apple(1000),
            "SUMMARY vk: indexed descriptor arrays (close): 12 in 7 of 9 program stages, 5 of them near a limit (named above)"};
        for (const auto& s : stages("3 texture (17-64: 2, 1024 and more: 1), ")) want.push_back(s);
        same(out, want);
    }
    SUBCASE("MoltenVK") {
        ArrayCensus mvk;
        mvk.limits = {16, 256, 256};   // (maxPerStageDescriptorSamplers, ...SampledImages, ...StorageImages: MoltenVK 1.4.2)
        std::vector<std::string> out;
        run(mvk, true, out);
        std::vector<std::string> want = {
            head(0xa, "fragment") + "texture[1024]: " + join({kCapLine, apple(1089), samplers(1089), sampled(1091)}),
            head(0xa, "fragment") + "texture[64]: " + join({apple(1089), samplers(1089), sampled(1091)}),
            head(0xa, "fragment") + "texture buffer[2]: " + sampled(1091),
            head(0xb, "compute") + "texture[996]: " + join({kNear, samplers(996), sampled(996)}),
            head(0xc, "fragment") + "texture[17]: " + samplers(17),
            head(0xd, "mesh") + "texture[300]: " + join({apple(1000), samplers(1000), sampled(1000)}),
            head(0xd, "mesh") + "texture[700]: " + join({apple(1000), samplers(1000), sampled(1000)})};
        for (unsigned k = 0; k < 23; k++)
            want.push_back(head(0x100 + k, "fragment") + "texture[1000]: " + join({kNear, apple(1000), samplers(1000), sampled(1000)}));
        want.push_back("SUMMARY vk: indexed descriptor arrays (close): 52 in 47 of 49 program stages, 47 of them near a limit (the first 30 named "
                       "above)");
        for (const auto& s : stages("43 texture (17-64: 2, 996-1023: 40, 1024 and more: 1), ")) want.push_back(s);
        same(out, want);
    }
}
#include "source_text.h"
#include <filesystem>
#include <regex>
static long constant(const std::string& text, const std::string& name) {
    std::smatch m;
    if (!std::regex_search(text, m, std::regex("\\b" + name + " = (\\d+);"))) return -1;
    return std::stol(m[1]);
}

TEST_CASE("the census is the translator's cap and Shader::Info's lists; the program cache counts every program and logs it") {
    const std::string eden = "gpu/vk/eden/shader_recompiler/";
    const std::string info = read_repo_file(eden + "shader_info.h");
    for (auto [kind, field] : std::vector<std::pair<std::string, std::string>>{{"Texture", "texture_descriptors"},
             {"TextureBuffer", "texture_buffer_descriptors"}, {"Image", "image_descriptors"}, {"ImageBuffer", "image_buffer_descriptors"}}) {
        CAPTURE(field);
        CHECK(std::regex_search(info, std::regex("\\b" + kind + "Descriptors " + field + ";")));
        CHECK(src_has(src_block(info, "struct " + kind + "Descriptor {"), "u32 count;"));
    }
    CHECK(constant(read_repo_file(eden + "host_translate_info.h"), "DEFAULT_DESCRIPTOR_LIMIT") == (long)ArrayCensus::kCap);
    CHECK(constant(read_repo_file(eden + "ir_opt/texture_pass.cpp"), "DESCRIPTOR_MAX_COUNT") == (long)ArrayCensus::kCap);
    const std::string programs = read_repo_file("gpu/vk/vk_programs.cpp");
    const char* bits[] = {"VERTEX_BIT", "FRAGMENT_BIT", "COMPUTE_BIT", "TASK_BIT_EXT", "MESH_BIT_EXT"};
    for (int i = 0; i < 5; i++) {
        CAPTURE(bits[i]);
        CHECK(src_has(programs, "ArrayCensus::kStageBits[" + std::to_string(i) + "] == VK_SHADER_STAGE_" + bits[i]));
    }
    const std::string note = src_block(programs, "void descriptor_arrays_note(const Program& p)");
    CHECK(src_has(note, "array_census.note(p.key, (uint32_t)k, p.stages[k].vk_stage, p.stages[k].info, lines)"));
    CHECK(src_has(note, "{l.maxPerStageDescriptorSamplers, l.maxPerStageDescriptorSampledImages, l.maxPerStageDescriptorStorageImages}"));
    CHECK(src_has(src_block(programs, "void descriptor_arrays_log(const char* when)"), "array_census.summary(when)"));
    const std::string cache = read_repo_file("gpu/vk/vk_progcache.cpp");
    const std::string save = src_block(cache, "void program_cache_save(");
    CHECK(src_at(save, "descriptor_arrays_note(p);") < src_at(save, "disk_init();"));
    for (const char* name : {"void program_cache_read(", "std::unique_ptr<Program> program_cache_read_light("}) {
        CAPTURE(name);
        const std::string body = src_block(cache, name);
        CHECK(src_at(body, "descriptor_arrays_note(*p);") < src_at(body, "p->ready.store(true"));
    }
    const std::string prepare = src_block(read_repo_file("gpu/vk/vk_draw.cpp"), "bool prepare_run(");
    const size_t prepared = src_at(prepare, "logf(\"vk: prepared %zu shader programs"), logged = src_at(prepare, "descriptor_arrays_log(");
    CHECK(prepared < logged);
    CHECK(src_has(prepare.substr(logged, 120), "the preparation"));
    CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_main.cpp"), "void mkwvk_close_asked(void)"), "descriptor_arrays_log(\"close\");"));
}
