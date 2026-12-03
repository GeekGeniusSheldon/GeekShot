#include "fx_compile.h"
#include "fx_files.h"
#include "fx_preset.h"
#include "fx_texture.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

using reshadefx::shader_type;
static constexpr ls::reshade::FxCompileOptions options{1920, 1080, 60000, 1, 28, 8};

static int probe_pack(const std::filesystem::path& folder) {
    using namespace ls::reshade;
    namespace fs = std::filesystem;
    FxMemoryFiles files;
    for (const auto& entry : fs::recursive_directory_iterator(folder)) {
        if (!entry.is_regular_file()) continue;
        std::ifstream in(entry.path(), std::ios::binary);
        files.emplace(entry.path().lexically_relative(folder).generic_string(),
                      std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
    }
    std::vector<std::string> presets;
    for (const auto& [name, data] : files)
        if (name.starts_with("presets/") && name.ends_with(".ini")) presets.push_back(name);
    const fs::path root = "longshot-pack0", shaders = root / "shaders";
    add_memory_root(root, std::move(files));
    for (const auto& name : presets) {
        std::string error;
        const auto preset = load_preset(root, name, error);
        if (!preset || preset->techniques.size() != 1) {
            std::cerr << name << ": " << error << '\n';
            return 1;
        }
        const auto& tech = preset->techniques[0];
        bool ambiguous = false;
        const auto shader = fx_shader(shaders, tech.shader, ambiguous);
        const auto validate = [&](const FxCompileOptions& target) {
            const auto fx = compile_fx(shader, std::span(&shaders, 1), target, error);
            if (!fx) {
                std::cerr << name << ": " << error;
                return false;
            }
            const auto technique = std::ranges::find(fx->module.techniques, tech.name, &reshadefx::technique::name);
            if (technique == fx->module.techniques.end() || technique->passes.size() != 1 || fx->shaders.size() < 2) return false;
            const auto section = preset->shader_options.find(tech.shader);
            if (section == preset->shader_options.end()) return fx->module.uniforms.empty();
            for (const auto& [key, value] : section->second) {
                const auto uniform = std::ranges::find(fx->module.uniforms, key, &reshadefx::uniform::name);
                if (uniform == fx->module.uniforms.end() || uniform->type.rows != 1 + std::ranges::count(value, ',')) return false;
            }
            return true;
        };
        if (supports_color_space(true, *preset) && !validate({1920, 1080, 60000, 2, 10, 16})) return 1;
        if (supports_color_space(false, *preset) && !validate(options)) return 1;
        std::cout << "preset " << name << (preset->any_space ? " any" : preset->linear_hdr ? " hdr" : " sdr") << '\n';
    }
    // (nothing outside the folder in memory: a path up or onto the disk is no file)
    bool ambiguous = false;
    std::string data;
    const FxFileScope scope(std::span(&root, 1));
    if (!fx_shader(shaders, "../presets/warm.ini", ambiguous).empty() || read_fx_file(root / ".." / "x", data) ||
        read_fx_file(fs::absolute(folder) / "presets" / "warm.ini", data)) return 1;
    return 0;
}

static int probe(const std::filesystem::path& path, const std::filesystem::path& folder = {}) {
    // --pack <a reshade/ folder>: its files given from memory, as the game gives the renderer a mod's, and every preset
    // compiled for the color spaces it takes
    if (path == "--pack") return probe_pack(folder);
    if (path.extension() == ".png") {
        std::string diagnostics;
        const auto pixels = ls::reshade::load_png(path.parent_path(), path.filename(), diagnostics);
        if (!pixels) {
            std::cerr << diagnostics;
            return 1;
        }
        std::cout << pixels->width << 'x' << pixels->height;
        for (auto i : pixels->rgba) std::cout << ' ' << unsigned(i);
        std::cout << '\n';
        return 0;
    }
    if (path.extension() == ".ini") {
        std::string diagnostics;
        const auto preset = ls::reshade::load_preset(path.parent_path(), path.filename(), diagnostics);
        if (!preset) {
            std::cerr << diagnostics << '\n';
            return 1;
        }
        for (const auto& t : preset->techniques) std::cout << t.name << '@' << t.shader << '\n';
        for (const auto& [key, value] : ls::reshade::preset_definitions(*preset, "one.fx"))
            std::cout << key << '=' << value << '\n';
        for (const auto& [key, value] : preset->shader_options.at("one.fx"))
            if (key != "PreprocessorDefinitions") std::cout << key << '=' << value << '\n';
        return 0;
    }
    const std::filesystem::path includes[] = {path.parent_path()};
    std::string diagnostics;
    const auto effect = ls::reshade::compile_fx(path, includes, options, diagnostics);
    std::cerr << diagnostics;
    if (!effect) return 1;

    const auto has_shader = [&](const std::string& name, shader_type stage) {
        return std::ranges::any_of(effect->shaders, [&](const auto& shader) {
            return shader.name == name && shader.stage == stage && shader.spirv.size() > 5 &&
                   shader.spirv.front() == 0x07230203;
        });
    };

    for (const auto& technique : effect->module.techniques) {
        std::cout << "technique " << technique.name << ' ' << technique.passes.size() << '\n';
        for (const auto& pass : technique.passes) {
            const bool valid = pass.cs_entry_point.empty()
                ? has_shader(pass.vs_entry_point, shader_type::vertex) && has_shader(pass.ps_entry_point, shader_type::pixel)
                : has_shader(pass.cs_entry_point, shader_type::compute);
            if (!valid) {
                std::cerr << "Missing SPIR-V entry point for " << technique.name << '\n';
                return 1;
            }
            std::cout << "bindings " << pass.texture_bindings.size() << ' ' << pass.sampler_bindings.size() << '\n';
        }
    }
    for (const auto& uniform : effect->module.uniforms) std::cout << "uniform " << uniform.name << '\n';
    for (const auto& texture : effect->module.textures) std::cout << "texture " << texture.name << '\n';
    return 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    if (argc != 2 && argc != 3) {
        std::cerr << "Usage: fx_probe <effect.fx>\n";
        return 2;
    }
    return probe(argv[1], argc == 3 ? argv[2] : std::filesystem::path{});
}
