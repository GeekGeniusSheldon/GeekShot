// A hook site's row of game/sites/sites.toml as text, and its place in the supported build.
#pragma once
#include "mod_toml.h"
#include "src_rules.h"

#include <cstdio>

inline std::string site_row(const std::string& name) {
    static const std::string sites = read_repo_file("game/sites/sites.toml");
    const size_t at = sites.find("\nname = \"" + name + "\"\n");
    CHECK_MESSAGE(at != std::string::npos, "no site ", name);
    if (at == std::string::npos) return "";
    const std::string s = sites.substr(at);
    return s.substr(0, s.find("\n[["));
}

// The site at fn+offset in the supported build, of form at ("entry" when the row says none), not returning.
inline void check_site(const char* name, const char* fn, const char* at, unsigned offset) {
    CAPTURE(name);
    const std::string row = site_row(name);
    char place[96];
    std::snprintf(place, sizeof place, "{ fn = \"%s\", offset = 0x%x }", fn, offset);
    CHECK(toml_line(row, "builds.e0f3ccfa") == place);
    CHECK(toml_line(row, "at") == (std::string(at) == "entry" ? "" : "\"" + std::string(at) + "\""));
    CHECK(!src_has(row, "can_return = true"));
}
