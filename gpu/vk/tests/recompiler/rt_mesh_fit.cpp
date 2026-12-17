// The ray tracing shaders read the mesh fallback's records with the renderer's own line length: the records area's words, which the
// host writes into the records' header (emit_spirv.h MESH_FALLBACK_AREA_WORD) and the fallback's stages divide by a record's words
// (emit_spirv_mesh.cpp FallbackFit). rt_scene_mesh, rt_scene_omm and rt_hit_uvhash read that word as `r.w[N]`. They wrote the
// size out as `(N << 20)`: the buffer was once doubled and they kept the old one, so every captured mesh draw read the wrong words;
// and the area grows past the first MESH_FALLBACK_RECORD_WORDS now. rt_scene_mesh's transform feedback capture, a buffer of the ray
// tracing's own with no area word, keeps the first area's size.
// Where the records start, MESH_FALLBACK_HEADER_WORDS, reaches the shaders as a push constant: the header once grew from 8 to 16
// words and the ray tracing kept an 8 of its own, so each triangle it built took corners of two.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include "check.h"
#include "text_checks.h"

TEST_CASE("the ray tracing shaders read the mesh fallback's records at its line length") {
    const std::string header = read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv.h");
    std::smatch m;
    REQUIRE_MESSAGE(std::regex_search(header, m, std::regex(R"(MESH_FALLBACK_RECORD_WORDS\s*=\s*(\d+)u\s*<<\s*(\d+)\s*;)")),
                    "MESH_FALLBACK_RECORD_WORDS not found in emit_spirv.h");
    const uint64_t first = std::stoull(m[1]) << std::stoi(m[2]);
    REQUIRE_MESSAGE(std::regex_search(header, m, std::regex(R"(MESH_FALLBACK_AREA_WORD\s*=\s*(\d+)\s*;)")),
                    "MESH_FALLBACK_AREA_WORD not found in emit_spirv.h");
    const uint64_t area_word = std::stoull(m[1]);
    for (const char* name : {"rt_scene_mesh.comp", "rt_scene_omm.comp", "rt_hit_uvhash.comp"}) {
        CAPTURE(name);
        const std::string text = read_repo_file(std::string("gpu/vk/shaders/") + name);
        const auto areas = all_matches(text, std::regex(R"(r\.w\[(\d+)u?\]\s*/\s*max\()"));
        CHECK_MESSAGE(areas.size() == 1, "expected 1 fit from the header's area word");
        for (const auto& a : areas) CHECK(std::stoull(a[1]) == area_word);
        CHECK_MESSAGE(text.find("h + l * fit + k") != std::string::npos, "a line after line record read with the draw's fit");
        const bool capture = std::string(name) == "rt_scene_mesh.comp";
        const auto sizes = all_matches(text, std::regex(R"(\((\d+)u\s*<<\s*(\d+)\)\s*/\s*max\()"));
        CHECK_MESSAGE(sizes.size() == (capture ? 1u : 0u), "the first area's size only for the transform feedback capture");
        for (const auto& s : sizes) CHECK((std::stoull(s[1]) << std::stoi(s[2])) == first);
    }
}

namespace {
std::string trimmed(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    if (s.size() > 1 && s.front() == '(' && s.back() == ')') {   // (wrapped whole: unwrap)
        int depth = 0;
        size_t i = 0;
        for (; i < s.size(); i++) {
            depth += s[i] == '(' ? 1 : s[i] == ')' ? -1 : 0;
            if (depth == 0) break;
        }
        if (i == s.size() - 1) return trimmed(s.substr(1, s.size() - 2));
    }
    return s;
}
// expr cut at `sep` outside parentheses and braces (`||` is no `|`)
std::vector<std::string> split_top(const std::string& expr, char sep) {
    std::vector<std::string> out;
    std::string cur;
    int depth = 0;
    for (size_t i = 0; i < expr.size(); i++) {
        const char c = expr[i];
        depth += c == '(' || c == '{' || c == '[' ? 1 : c == ')' || c == '}' || c == ']' ? -1 : 0;
        const bool doubled = sep == '|' && ((i + 1 < expr.size() && expr[i + 1] == '|') || (i > 0 && expr[i - 1] == '|'));
        if (c == sep && depth == 0 && !doubled) {
            out.push_back(trimmed(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(trimmed(cur));
    return out;
}
// Whether expr has, outside parentheses and braces, an operator that binds looser than `|` (`?:`, `||`, `&&`): then its `|`
// terms are not what is pushed. `kMeshRecordsHeader | leaf ? 0x10000000u : 0u` is `(kMeshRecordsHeader | leaf) ? ... : 0u`,
// which pushes the flag alone and the shader reads from word 0
bool looser_than_or(const std::string& expr) {
    int depth = 0;
    for (size_t i = 0; i < expr.size(); i++) {
        const char c = expr[i];
        depth += c == '(' || c == '{' || c == '[' ? 1 : c == ')' || c == '}' || c == ']' ? -1 : 0;
        if (depth != 0) continue;
        if (c == '?') return true;
        if (i + 1 < expr.size() && ((c == '|' && expr[i + 1] == '|') || (c == '&' && expr[i + 1] == '&'))) return true;
    }
    return false;
}
// The bits a term of a pushed header word may set: an integer literal, `cond ? a : b` of two (a term of its own only in
// parentheses: looser_than_or), or `field << n` where the field is a name or a call with no arguments (`m.region.level`,
// `mesh_omm_level()`): an operator beside it (`a ^ b << 16`, `a != b << 16`, `c ? 3u : 1u << 16`) can reach the low bits;
// none for a term this cannot size
std::optional<uint64_t> term_bits(const std::string& t) {
    static const std::string lit = R"((0x[0-9a-fA-F]+|\d+)u?)";
    std::smatch m;
    if (std::regex_match(t, m, std::regex(lit))) return std::stoull(m[1], nullptr, 0);
    if (std::regex_match(t, m, std::regex(R"([^?]+\?\s*)" + lit + R"(\s*:\s*)" + lit)))
        return std::stoull(m[1], nullptr, 0) | std::stoull(m[2], nullptr, 0);
    if (std::regex_match(t, m, std::regex(R"([A-Za-z_][\w.:]*(?:\(\))?\s*<<\s*(\d+)u?)")))
        return (~0ull << std::stoi(m[1])) & 0xffffffffull;
    return std::nullopt;
}
// A header word pushed to a shader that takes the records' start from its bits in `low`: the fallback's header (the constant,
// once) and flags or fields that leave those bits alone, so the shader starts reading where the fallback's stages wrote
void check_header(const std::string& expr, uint64_t low) {
    CAPTURE(expr);
    CHECK_MESSAGE(!looser_than_or(expr), "a ?:, || or && outside parentheses takes the whole header word, not one term");
    int starts = 0;
    uint64_t stray = 0;
    for (const std::string& t : split_top(expr, '|')) {
        CAPTURE(t);
        if (t == "kMeshRecordsHeader" || t == "hit::kMeshRecordsHeader") {
            starts++;
            continue;
        }
        const auto bits = term_bits(t);
        CHECK_MESSAGE(bits.has_value(), "a term of the header word this check cannot size");
        if (bits) stray |= *bits & low;
    }
    CHECK_MESSAGE(starts == 1, "the header word takes the fallback's header once");
    CHECK_MESSAGE(stray == 0, "a term sets bits the shader reads as the header's words: it starts reading elsewhere");
}
// The bits of its push's header word a shader takes as the records' start: `const uint header = pc.header & MASK`
uint64_t header_mask(const std::string& shader) {
    CAPTURE(shader);
    std::smatch m;
    const std::string text = read_repo_file("gpu/vk/shaders/" + shader);
    REQUIRE_MESSAGE(std::regex_search(text, m, std::regex(R"(const uint header = pc\.header & (0x[0-9a-fA-F]+)u[;,])")),
                    "the shader's header mask not found");
    return std::stoull(m[1], nullptr, 16);
}
}   // namespace

TEST_CASE("the ray tracing reads the mesh fallback's records from where its stages write them") {
    std::smatch m;
    const std::string spirv = read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv.h");
    REQUIRE(std::regex_search(spirv, m, std::regex(R"(MESH_FALLBACK_HEADER_WORDS\s*=\s*(\d+)\s*;)")));
    const uint64_t header_words = std::stoull(m[1]);
    CHECK(std::regex_search(read_repo_file("gpu/vk/vk_rt_hit.h"),
                            std::regex(R"(kMeshRecordsHeader\s*=\s*Shader::Backend::SPIRV::MESH_FALLBACK_HEADER_WORDS\s*;)")));
    // (what each shader takes: rt_scene_mesh.comp the low 16 bits, rt_scene_omm.comp the low 8, rt_hit_uvhash.comp the word)
    const uint64_t mesh = header_mask("rt_scene_mesh.comp"), omm = header_mask("rt_scene_omm.comp");
    CHECK(read_repo_file("gpu/vk/shaders/rt_hit_uvhash.comp").find("record_word(pc.header,") != std::string::npos);
    CHECK((header_words <= mesh && header_words <= omm));
    // (vk_rt_hit.cpp's MeshPush is rt_scene_omm.comp's push constants; vk_rt_scene.cpp's MeshPush rt_scene_mesh.comp's, its
    // OmmPush rt_scene_omm.comp's)
    const std::string hit = read_repo_file("gpu/vk/vk_rt_hit.cpp"), scene = read_repo_file("gpu/vk/vk_rt_scene.cpp");
    CHECK(hit.find(R"(static_assert(sizeof(MeshPush) == 48, "rt_scene_omm.comp's push constants"))") != std::string::npos);
    // Every header word the two files push holds the fallback's header where its shader reads it, but the transform feedback
    // capture's (bit 31, rt_scene_mesh.comp's `captured`): a buffer of the ray tracing's own, with its own header
    int from_constant = 0, own = 0;
    const std::regex push(R"(([mo])p\.header\s*=\s*([^,;]+)[,;])");
    // (and nothing changes a header word after it is set: no `header |= ...`, `^=`, `+=` and the like, no `++` or `--`)
    for (const std::string* text : {&scene, &hit})
        CHECK_MESSAGE(!std::regex_search(*text, std::regex(R"([mo]p\.header\s*([|&^+\-*/%<>]+=|\+\+|--)|(\+\+|--)\s*[mo]p\.header)")),
                      "a header word changed after it is set: this check reads only its `=`");
    for (const auto& s : all_matches(scene, push)) {
        const auto terms = split_top(s[2], '|');
        if (std::find(terms.begin(), terms.end(), "0x80000000u") != terms.end()) {
            // (its header: the words before the positions transform feedback writes, at x.at + 32 bytes, not the fallback's)
            CAPTURE(s[2].str());
            CHECK_MESSAGE(!looser_than_or(s[2]), "a ?:, || or && outside parentheses takes the whole header word, not one term");
            uint64_t start = 0;
            for (const std::string& t : terms) {
                const auto bits = term_bits(t);
                CHECK_MESSAGE(bits.has_value(), "a term of the capture's header word this check cannot size: ", t);
                if (bits) start |= *bits & mesh;
            }
            CHECK(scene.find("offset = x.at + " + std::to_string(start * 4) + ",") != std::string::npos);
            own++;
            continue;
        }
        check_header(s[2], s[1] == "m" ? mesh : omm);
        from_constant++;
    }
    for (const auto& s : all_matches(hit, push)) {
        check_header(s[2], omm);
        from_constant++;
    }
    CHECK(from_constant == 6);
    CHECK(own == 1);
    // (rt_hit_uvhash.comp's, HashPush's header: the whole word, set where vk_rt_hit.cpp makes it)
    REQUIRE(std::regex_search(hit, m, std::regex(R"(struct HashPush \{\s*uint64_t ([^;]+);\s*uint32_t ([^;]+);)")));
    const size_t at = split_top(m[1], ',').size();   // (the u64 fields before the u32s)
    const auto words = split_top(m[2], ',');
    const size_t field = at + static_cast<size_t>(std::find(words.begin(), words.end(), "header") - words.begin());
    REQUIRE(std::regex_search(hit, m, std::regex(R"(const HashPush hp\{([^;]*)\};)")));
    const auto values = split_top(m[1], ',');
    REQUIRE(field < values.size());
    check_header(values[field], 0xffffffffull);
}
