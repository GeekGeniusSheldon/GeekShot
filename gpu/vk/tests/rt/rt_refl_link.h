// What the traced reflections' link checks share (rt_refl_lamps, rt_refl_lookup_main, rt_refl_quad_live): GLSL compiled
// with glslang, a module's words, and rt_refl_spirv.h's link of a compiled rt_refl_lookup.frag into a lit module.
#pragma once
#include "std_all.h"

#include "check.h"
#include "gpu/vk/rt_refl_spirv.h"

// glslang on a fragment shader (gpu/vk/shaders on the include path); "" when it compiled, else what it said
inline std::string glsl_frag(const std::string& src, const std::string& out, const std::vector<std::string>& defines = {}) {
    std::string cmd = std::string("\"") + LS_GLSLANG + "\" -V --quiet --target-env vulkan1.3 -S frag -I\"" +
                      repo_path("gpu/vk/shaders") + "\"";
    for (const auto& d : defines) cmd += " -D" + d;
    const std::string said = out + ".log";
    cmd += " \"" + src + "\" -o \"" + out + "\" > \"" + said + "\" 2>&1";
    return run_command(cmd) == 0 ? "" : "glslang: " + read_file(said);
}

inline std::vector<uint32_t> spv_words(const std::string& path) {
    const std::string b = read_file(path);
    std::vector<uint32_t> w(b.size() / 4);
    if (!w.empty()) memcpy(w.data(), b.data(), w.size() * 4);
    return w;
}

// The lookup at `lookup` linked into the module at `module` at descriptor set `set`, written to `out`: "" when it linked,
// else why not
inline std::string refl_link(const std::string& lookup, const std::string& module, const std::string& out, uint32_t set = 1,
                             bool early = false) {
    const auto look = spv_words(lookup), in = spv_words(module);
    if (look.empty() || in.empty()) return "not read";
    const rt_refl_spirv::Lookup lk(look.data(), look.size(), early);
    if (!lk.ok) return std::string("the lookup: ") + lk.why;
    std::vector<uint32_t> linked;
    const char* why = "";
    if (!rt_refl_spirv::patch(in, linked, lk, set, &why)) return std::string("not patched: ") + why;
    write_file(out, linked.data(), linked.size() * 4);
    return "";
}

inline std::string write_text(const std::string& path, const std::string& text) {
    write_file(path, text.data(), text.size());
    return path;
}
