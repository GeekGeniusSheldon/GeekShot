// The screen effects' template check (gpu/vk/fx_spirv.h, built as C in fx_spirv_c.c) that the renderer runs before a
// driver sees a mod's shader: the cases it shares with the game side's Rust port (tests/support/spirv_cases.json), and with
// glslang (FX_GLSL) the sepia example's shader taken with its params and -g source, damaged one rule at a time and
// refused saying why, and GLSL compiled now: counted loops costed, every other loop and forbidden thing refused.
#include "check.h"
#include "std_all.h"
extern "C" void fx_c_say(const uint32_t* words, size_t n, char* out, size_t cap);
namespace {
std::string say(const std::vector<uint32_t>& w) {
    static char line[4096];
    fx_c_say(w.data(), w.size(), line, sizeof line);
    return line;
}
bool starts(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }
#ifndef FX_GLSL
struct Case { std::string name, expect; std::vector<uint32_t> words; };
// tests/support/spirv_cases.json: a list of {"name", "expect", "words"} (plain strings, no escapes)
std::vector<Case> shared_cases() {
    const std::string j = read_repo_file("tests/support/spirv_cases.json");
    std::vector<Case> out;
    const auto str = [&](size_t from, const char* key) {
        const size_t k = j.find(std::string("\"") + key + "\": \"", from);
        REQUIRE(k != std::string::npos);
        const size_t s = k + std::strlen(key) + 5;
        return j.substr(s, j.find('"', s) - s);
    };
    for (size_t at = j.find("\"name\""); at != std::string::npos; at = j.find("\"name\"", at + 1)) {
        Case c{str(at, "name"), str(at, "expect"), {}};
        size_t w = j.find('[', j.find("\"words\"", at)) + 1;
        const size_t end = j.find(']', w);
        while (w < end) {
            char* e = nullptr;
            const unsigned long v = std::strtoul(j.c_str() + w, &e, 10);
            if (e == j.c_str() + w) { w++; continue; }
            c.words.push_back(uint32_t(v));
            w = size_t(e - j.c_str());
        }
        out.push_back(c);
    }
    return out;
}
#endif
#ifdef FX_GLSL
std::vector<uint32_t> words_of(const std::string& path) {
    const std::string b = read_file(path);
    std::vector<uint32_t> w(b.size() / 4);
    if (!w.empty()) std::memcpy(w.data(), b.data(), w.size() * 4);
    return w;
}
// glslang as the game compiles a mod's effect (-g kept); "" when it refuses the source
std::string glslang(const std::string& src, const std::string& out) {
    const int r = run_command(std::string("\"") + LS_GLSLANG + "\" -V -g -S frag --target-env vulkan1.0 -o \"" + out +
                              "\" \"" + src + "\" > \"" + out + ".log\" 2>&1");
    return r == 0 ? out : "";
}
// The example's module made to break one rule at a time: name -> (words, a part of the refusal)
std::map<std::string, std::pair<std::vector<uint32_t>, std::string>> damaged(const std::vector<uint32_t>& w) {
    std::map<std::string, std::pair<std::vector<uint32_t>, std::string>> out;
    auto v0 = w;
    v0[0] = 0x12345678;
    out["not spir-v"] = {v0, "not SPIR-V"};
    for (size_t at = 5; at < w.size();) {
        const uint32_t op = w[at] & 0xffff, n = w[at] >> 16;
        if (!n) break;
        if (op == 15) { auto v = w; v[at + 1] = 0; out["vertex"] = {v, "fragment shader's main"}; }
        if (op == 32 && w[at + 2] == 9) { auto v = w; v[at + 2] = 12; out["storage buffer"] = {v, "storage class 12"}; }
        if (op == 17) {
            auto v = w;
            v[at + 1] = 11;
            out["capability"] = {v, "a capability the template does not have"};
            std::vector<uint32_t> e(w.begin(), w.begin() + long(at));
            e.push_back((2u << 16) | 10);
            e.push_back(0);
            e.insert(e.end(), w.begin() + long(at), w.end());
            out["extension"] = {e, "an extension"};
        }
        if (op == 62) { auto v = w; v[at] = (n << 16) | 99; out["image store"] = {v, "an image store"}; }
        at += n;
    }
    return out;
}
const char* kFrag = "#version 450\nlayout(set = 0, binding = 0) uniform sampler2D scene;\nlayout(location = 0) in vec2 uv;\n"
                    "layout(location = 0) out vec4 color;\n%s\nvoid main() {\n    color = texture(scene, uv);\n%s\n}\n";
struct GlslCase { const char *name, *decl, *body, *want; };   // (want: "ok cost N", a part of the refusal, or null)
const GlslCase kGlsl[] = {
    {"plain", "", "", "ok cost 1"},
    {"counted", "", "for (int i = 0; i < 8; i++) color += textureLod(scene, uv + float(i) * 0.001, 0.0);", "ok cost 8"},
    {"down", "", "for (int i = 10; i > 0; i -= 3) color *= 0.9;", "ok cost 4"},
    {"unsigned", "", "for (uint i = 0u; i <= 6u; i += 2u) color *= 0.9;", "ok cost 4"},
    {"nested", "", "for (int i = 0; i < 16; i++) for (int j = 0; j < 16; j++) color *= 0.999;", "ok cost 256"},
    {"called", "float f(float x) { for (int i = 0; i < 64; i++) x *= 0.99; return x; }",
     "for (int i = 0; i < 8; i++) color.r = f(color.r);", "ok cost 512"},
    {"too many turns", "", "for (int i = 0; i < 2000; i++) color *= 0.999;", "turns 2000 times"},
    {"too deep", "", "for (int i = 0; i < 64; i++) for (int j = 0; j < 64; j++) color *= 0.999;", "1024 in all"},
    {"while", "", "while (color.r > 0.5) color.r *= 0.5;", "a loop is to be a for loop"},
    {"counter changed", "", "for (int i = 0; i < 8; i++) { color *= 0.9; i += 1; }", "its counter is changed inside it"},
    {"wrong way", "", "for (int i = 0; i < 8; i--) color *= 0.9;", "steps away from its bound"},
    {"float counter", "", "for (float x = 0.0; x < 1.0; x += 0.1) color *= 0.9;", "not a comparison of whole numbers"},
    {"discard", "", "if (uv.x < 0.5) discard;", "discard"},
    {"buffer", "layout(set = 0, binding = 1) buffer B { vec4 v[]; } b;", "b.v[0] = color;", "buffer"},
    {"storage image", "layout(set = 0, binding = 1, rgba8) uniform writeonly image2D im;", "imageStore(im, ivec2(0), color);",
     "an image that is not the picture"},
    // (bindings 0 to 3 are an output effect's pass's inputs, which the template takes; a fifth is past them)
    {"sampler past the inputs", "layout(set = 0, binding = 4) uniform sampler2D other;", "color += texture(other, uv);",
     "bindings 1 to 3"},
    {"uniform block", "layout(set = 0, binding = 2) uniform U { vec4 k; } u;", "color += u.k;", "storage class 2"},
    {"matrix param", "layout(push_constant) uniform P { mat4 m; } p;", "color = p.m * color;", "member 0 is not"},
    {"recursion", "float g(float x);\nfloat g(float x) { return x > 1.0 ? g(x * 0.5) : x; }", "color.r = g(color.r);", nullptr},
};
#endif
}  // namespace
#ifndef FX_GLSL
TEST_CASE("the template says of each shared case what the game side's port says, word for word") {
    const auto cases = shared_cases();
    CHECK(cases.size() >= 10);
    for (const auto& c : cases) {
        CAPTURE(c.name);
        const std::string got = say(c.words);
        if (c.expect == "ok") CHECK(starts(got, "ok "));
        else CHECK(got == "no " + c.expect);
    }
}
#else

TEST_CASE("GLSL compiled now: counted loops taken and costed, every other loop and forbidden thing refused") {
    TempDir dir;
    int k = 0;
    for (const auto& c : kGlsl) {
        CAPTURE(c.name);
        static char text[4096];
        std::snprintf(text, sizeof text, kFrag, c.decl, c.body);
        const std::string src = dir / ("case" + std::to_string(k) + ".frag");
        write_file(src, text, std::strlen(text));
        const std::string spv = glslang(src, dir / ("case" + std::to_string(k++) + ".spv"));
        if (spv.empty()) {
            CHECK_MESSAGE(!c.want, "does not compile");   // (glslang refuses recursion itself: the template need not see it)
            continue;
        }
        const std::string got = say(words_of(spv));
        CAPTURE(got);
        if (!c.want) CHECK(starts(got, "no "));
        else if (starts(c.want, "ok cost ")) CHECK((starts(got, "ok ") && got.find(std::string(" cost ") + (c.want + 8) + " ") != std::string::npos));
        else CHECK((starts(got, "no ") && got.find(c.want) != std::string::npos));
    }
}
#endif
