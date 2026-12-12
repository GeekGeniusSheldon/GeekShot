// MkwVkHost's members (gpu/vk/vk_api.h) and what host/rx_backend.c's vk_host sets each to, read as text.
#pragma once
#include "source_text.h"

#include <map>
#include <regex>
#include <string>
#include <vector>

// MkwVkHost's function members in order
inline std::vector<std::string> host_members(const std::string& api) {
    const size_t a = src_at(api, "typedef struct MkwVkHost {"), b = src_at(api, "} MkwVkHost;", a);
    const std::string host = api.substr(a, b - a);
    std::vector<std::string> out;
    static const std::regex m(R"(\(\*(\w+)\))");
    for (std::sregex_iterator i(host.begin(), host.end(), m), end; i != end; ++i) out.push_back((*i)[1]);
    return out;
}

// {member: function} of vk_host, comments left out: its Windows side (an #ifdef _WIN32's first branch) or the others' (#else)
inline std::map<std::string, std::string> host_table(const std::string& backend, bool windows = true) {
    const size_t a = src_at(backend, "static const MkwVkHost vk_host = {"), b = src_at(backend, "};", a);
    std::string t = std::regex_replace(backend.substr(a, b - a), std::regex(R"(/\*[\s\S]*?\*/)"), "");
    t = std::regex_replace(t, std::regex(R"(#ifdef _WIN32\s*\n([\s\S]*?)#else\s*\n([\s\S]*?)#endif)"), windows ? "$1" : "$2");
    std::map<std::string, std::string> out;
    static const std::regex m(R"((?:^|\n)\s*\.(\w+)\s*=\s*(\w+)\s*,)");
    for (std::sregex_iterator i(t.begin(), t.end(), m), end; i != end; ++i) {
        CHECK_MESSAGE(!out.count((*i)[1]), "vk_host sets ." , (*i)[1].str(), " twice");
        out[(*i)[1]] = (*i)[2];
    }
    return out;
}

// Whether run is in names together, in its order
inline bool in_order(const std::vector<std::string>& names, const std::vector<std::string>& run) {
    for (size_t i = 0; i + run.size() <= names.size(); i++)
        if (std::equal(run.begin(), run.end(), names.begin() + (long)i)) return true;
    return false;
}

inline int api_version(const std::string& api) {
    std::smatch m;
    return std::regex_search(api, m, std::regex(R"(#define MKWVK_API_VERSION (\d+))")) ? std::stoi(m[1]) : -1;
}
