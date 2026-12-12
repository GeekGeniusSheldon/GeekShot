// What the recompiler's source-text checks share on top of tests/support/source_text.h: a source read whole, a block
// that must be there, whitespace flattened, the line after a needle, and translator_stamp's flag bits.
#pragma once
#include <regex>
#include <set>
#include <string>
#include <vector>
#include "source_text.h"

// From marker to the } closing the first { after it; the check stops when the marker is missing
inline std::string must_block(const std::string& text, const std::string& marker, size_t from = 0) {
    const size_t at = text.find(marker, from);
    REQUIRE_MESSAGE(at != std::string::npos, "not in the source: ", marker);
    return src_block(text.substr(at), marker);
}
// Where needle is (from `from`); the check stops when it is missing
inline size_t must_at(const std::string& text, const std::string& needle, size_t from = 0) {
    const size_t at = text.find(needle, from);
    REQUIRE_MESSAGE(at != std::string::npos, "not in the source: ", needle);
    return at;
}
// text from `start` up to (not with) `end` after it
inline std::string must_between(const std::string& text, const std::string& start, const std::string& end) {
    const size_t a = must_at(text, start);
    const size_t b = must_at(text, end, a + start.size());
    return text.substr(a, b - a);
}
// whitespace runs as one space
inline std::string flat(const std::string& s) {
    std::string out;
    bool space = false;
    for (char c : s) {
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r') { space = !out.empty(); continue; }
        if (space) out += ' ';
        space = false;
        out += c;
    }
    return out;
}
// the line after the one `at` is on ("" at the end)
inline std::string line_after(const std::string& text, size_t at) {
    const size_t nl = text.find('\n', at);
    if (nl == std::string::npos) return "";
    const size_t end = text.find('\n', nl + 1);
    return text.substr(nl + 1, end == std::string::npos ? std::string::npos : end - nl - 1);
}
inline std::vector<std::smatch> all_matches(const std::string& text, const std::regex& re) {
    std::vector<std::smatch> out;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), re); it != std::sregex_iterator(); ++it) out.push_back(*it);
    return out;
}
// translator_stamp's flags (vk_shader.cpp, from `const uint32_t flags` to `add(&flags`): `name`'s bit, which no other
// `? Nu : 0u` and no shifted field (`<< n`, values 0-2: two bits) takes
inline void check_stamp_bit(const std::string& name) {
    CAPTURE(name);
    const std::string shader = read_repo_file("gpu/vk/vk_shader.cpp");
    const std::string body = must_block(shader, "uint64_t translator_stamp(");
    const size_t a = must_at(body, "const uint32_t flags");
    const std::string flags = body.substr(a, must_at(body, "add(&flags", a) - a);
    std::multiset<int> bits;
    for (const auto& m : all_matches(flags, std::regex(R"(\? (\d+)u : 0u)"))) bits.insert(std::stoi(m[1]));
    std::smatch m;
    REQUIRE_MESSAGE(std::regex_search(flags, m, std::regex(name + R"( \? (\d+)u : 0u)")), "translator_stamp does not take ", name);
    const int bit = std::stoi(m[1]);
    CAPTURE(bit);
    CHECK_MESSAGE(bits.count(bit) == 1, name, " shares its stamp bit");
    for (const auto& s : all_matches(flags, std::regex(R"(<< (\d+))")))
        CHECK_MESSAGE(((bit >> std::stoi(s[1])) & 3) == 0, name, "'s stamp bit is under a shifted field's");
}
