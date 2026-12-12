// The sandbox checks' source helpers: a span of text between two markers, and text with its comments taken out.
#pragma once
#include "src_rules.h"
#include <regex>

inline std::string span(const std::string& text, const std::string& from, const std::string& to) {
    const size_t a = src_at(text, from);
    if (a == std::string::npos) return "";
    const size_t b = src_at(text, to, a + from.size());
    return text.substr(a, b == std::string::npos ? std::string::npos : b - a);
}
inline std::string no_comments(const std::string& s) {
    static const std::regex c(R"(/\*[\s\S]*?\*/|//[^\n]*)");
    return std::regex_replace(s, c, "");
}
inline size_t at(const std::string& s, const char* n) { return src_at(s, n); }
