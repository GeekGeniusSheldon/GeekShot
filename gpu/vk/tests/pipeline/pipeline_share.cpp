// Save my pipeline list (#14): the game's share (pipeline_share.rs) and the builder's (share.rs) agree with each other and
// with the menu's names; the row saves, opens nothing headless, uploads nothing; and the list holds only pipelines draw()
// made (state_record from pipeline_note from graphics_pipeline from draw; compute records from dispatch alone).
#include "check.h"
#include "source_text.h"
#include "mod_toml.h"
#include <regex>

static std::string rust_const(const std::string& src, const std::string& name) {   // (its value, to the ';')
    std::smatch m;
    REQUIRE_MESSAGE(std::regex_search(src, m, std::regex("const " + name + ": [^=]+= ([^;]*);\n")), name);
    return m[1];
}
static std::vector<std::string> numbers(const std::string& t) {
    std::vector<std::string> out;
    static const std::regex digits("\\d+");
    for (std::sregex_iterator m(t.begin(), t.end(), digits), e; m != e; ++m) out.push_back(m->str());
    return out;
}

TEST_CASE("the game's share and the builder's agree, with the menu's names") {
    const std::string mine = read_repo_file("game/crates/longshot-game/src/pipeline_share.rs"),
                      theirs = read_repo_file("builder/crates/build-assets/src/share.rs");
    for (const auto& [a, b] : {std::pair{"ISSUE_URL", "ISSUE_URL"}, {"LIST_NAME", "LIST"}, {"REPORT_NAME", "REPORT"}, {"FIELDS", "FIELDS"}})
        CHECK_MESSAGE(toml_strings(rust_const(mine, a)) == toml_strings(rust_const(theirs, b)), a);
    // (the game names the upscalers and shares the Render resolution from upscaler_spec and scale_twelfth, not its own tables;
    // the builder's PERCENT stays in the legacy disk order, which the codec's legacy-ID-to-twelfth table decodes)
    CHECK(src_has(mine, "upscaler_spec::"));
    CHECK(src_has(mine, "scale_twelfth::percent_of_twelfth"));
    const std::string codec = read_repo_file("game/crates/host-sys/src/upscaler_legacy_codec.rs");
    const auto percent = numbers(rust_const(theirs, "PERCENT"));
    std::smatch cm;
    REQUIRE_MESSAGE(std::regex_search(codec, cm, std::regex("LEGACY_RESOLUTION_TO_TWELFTH: \\[u8;[^\\]]*\\]\\s*=\\s*\\[([^\\]]*)\\]")),
                    "upscaler_legacy_codec.rs has no LEGACY_RESOLUTION_TO_TWELFTH");
    std::vector<std::string> legacy_percent;   // (each legacy ID's twelfth as its share: percent_of_twelfth, 0 for Auto)
    for (const auto& n : numbers(cm[1])) {
        const int k = std::stoi(n);
        legacy_percent.push_back(std::to_string(4 <= k && k <= 12 ? (k * 100 + 6) / 12 : 0));
    }
    CHECK_MESSAGE(legacy_percent == percent, "the Render resolution's legacy shares differ");
    CHECK(src_has(read_repo_file("gpu/vk/scale_twelfth.h"), "percent_of_twelfth"));
    const std::string graphics = read_repo_file("game/mods/graphics/mod.toml"), hdr = read_repo_file("game/mods/hdr/mod.toml");
    CHECK(toml_options(mod_setting(graphics, "dlss")) == toml_strings(rust_const(theirs, "UPSCALERS")));
    std::vector<std::string> fg = toml_options(mod_setting(graphics, "frame_generation"));
    const std::string mult = mod_setting(graphics, "frame_generation_multiplier");
    REQUIRE(fg.size() == 3);
    CHECK((fg[2] == "Fixed" && toml_line(mult, "unit") == "\"x\""));
    fg.pop_back();
    for (int n = std::stoi(toml_line(mult, "min")); n <= std::stoi(toml_line(mult, "max")); n++) fg.push_back(std::to_string(n) + "x");
    CHECK(fg == toml_strings(rust_const(theirs, "FRAMEGEN")));
    CHECK(toml_options(mod_setting(hdr, "hdr")) == toml_strings(rust_const(theirs, "HDR")));
    const std::string output = read_repo_file("game/crates/api/src/services/output.rs");
    auto outputs = numbers(rust_const(output, "GAME"));   // (the game's size, then the ones offered before)
    for (const auto& n : numbers(rust_const(output, "BEFORE"))) outputs.push_back(n);
    CHECK(outputs == numbers(rust_const(theirs, "OUTPUTS")));
}

TEST_CASE("the Debug tab's row saves the list, opens nothing headless and uploads nothing") {
    const std::string row = mod_setting(read_repo_file("game/mods/developer/mod.toml"), "save_pipeline_list");
    for (const char* want : {"type = \"button\"", "verb = \"Save\"", "place = { tab = \"debug\", section = \"developer\" }",
                             "{ when = \"status.pipelineList == 2\", text = \"Saved\" },\n  { when = \"status.pipelineList == 3\", text = \"Not saved\" },\n  { text = \"Save\" },"})
        CHECK_MESSAGE(src_has(row, want), want);
    const std::string layout = read_repo_file("game/mods/menu/src/layout.ts");
    CHECK(src_has(layout, "{ key: \"developer\", label: \"Developer\", from: { tab: \"debug\", section: \"developer\" }"));
    CHECK(src_has(layout, "{ link: \"developer\", opens: \"developer\", label: \"Developer\","));
    CHECK(src_has(read_repo_file("game/crates/api/src/services/devices.rs"), "\"save_pipeline_list\" => match SHARE.get()"));
    const std::string mine = read_repo_file("game/crates/longshot-game/src/pipeline_share.rs"),
                      platform = read_repo_file("game/crates/longshot-game/src/pipeline_share/platform.rs");
    const std::string save = mine.substr(src_at(mine, "\nfn save() -> bool {"));
    CHECK(src_at(save, "check_list(") < src_at(save, "let zip = zip("));
    CHECK(src_at(save, "\"HOS_HEADLESS\"") < src_at(save, "platform::open("));
    const size_t press = src_at(mine, "pub fn press()");
    CHECK(src_has(mine.substr(press, src_at(mine, "\nfn check_list(") - press), "std::thread::Builder::new()"));
    CHECK(src_count(platform, "\"your home folder\"") == 2);   // (the user's name is not shown)
    CHECK((src_has(platform, "\"WINDIR\"") && src_has(platform, "CLOSE_RANGE_CLOEXEC")));
    for (const char* word : {"wl-copy", "xclip", "WinHttp", "curl", "POST", "TcpStream"})
        CHECK_MESSAGE(!src_has(mine + platform, word), word);
}

static int calls_of(const std::string& text, const std::string& fn) {   // (calls, not definitions or members: fn( after a non-word)
    int n = 0;
    for (size_t at = text.find(fn + "("); at != std::string::npos; at = text.find(fn + "(", at + 1)) {
        const char b = at ? text[at - 1] : ' ';
        n += !(std::isalnum((unsigned char)b) || b == '_' || b == ':' || b == '*');
    }
    return n;
}

TEST_CASE("only pipelines draw() made reach the list") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    for (const auto& e : std::filesystem::directory_iterator(repo_path("gpu/vk")))
        if (e.path().extension() == ".cpp" && e.path().filename() != "vk_draw.cpp") {
            const std::string t = read_file(e.path().string());
            CHECK_MESSAGE((!src_has(t, "state_record(") && !src_has(t, "state_file")), e.path().filename().string());
            CHECK(!src_has(t, "state_record_compute("));
        }
    CHECK(calls_of(draw, "state_record") - src_count(draw, "\nvoid state_record(") == 1);
    const std::string note = src_block(draw, "bool pipeline_note(");
    CHECK(src_count(note, "if (color_types) state_record(") == 1);
    const std::string gp = src_block(draw, "PipeEntry* graphics_pipeline(");
    CHECK(src_has(gp, "(p.rt_gi || p.rt_refl) ? false : pipeline_note("));   // (a lit variant's pipelines noted in no list)
    const std::string d = src_block(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {");
    CHECK((src_count(d, "graphics_pipeline(*variant, ") == 1 && src_count(d, "graphics_pipeline(") == 4));   // (longshot: the segmented variant's and the retry's too)
    CHECK(calls_of(draw, "graphics_pipeline") - src_count(draw, "PipeEntry* graphics_pipeline(") == 4);
    int six = 0;   // (pipeline_note with the draw's colour types, a 6th argument: graphics_pipeline's alone)
    for (size_t at = draw.find("pipeline_note("); at != std::string::npos; at = draw.find("pipeline_note(", at + 1)) {
        size_t i = at + 14, args = 1;
        for (int depth = 0; i < draw.size() && (depth || draw[i] != ')'); i++) {
            depth += (draw[i] == '(' || draw[i] == '[' || draw[i] == '{') - (draw[i] == ')' || draw[i] == ']' || draw[i] == '}');
            args += !depth && draw[i] == ',';
        }
        const std::string call = draw.substr(at, i + 1 - at);
        if (args >= 6 && !src_has(call, "uint64_t key")) {
            six++;
            CHECK(src_has(gp, call));
        }
    }
    CHECK(six == 1);
    for (const char* fn : {"void precompile_run(", "void state_list_prepare("})
        if (src_has(draw, fn)) CHECK((!src_has(src_block(draw, fn), "state_record(") && !src_has(src_block(draw, fn), "graphics_pipeline(")));
    const std::string writers = src_block(draw, "\nvoid state_record(const Program& p, const NvnState& s, const Targets& at, VkPrimitiveTopology topo, const uint8_t color_types[8]) {") + src_block(draw, "\nvoid state_open_locked() {") +
                                src_block(draw, "\nvoid state_record_compute(uint64_t key) {");
    const std::regex write("fwrite\\([^;]*state_file");
    const auto writes = [&](const std::string& t) { return std::distance(std::sregex_iterator(t.begin(), t.end(), write), std::sregex_iterator()); };
    CHECK((writes(draw) > 0 && writes(draw) == writes(writers)));
    CHECK(src_has(src_block(draw, "\nvoid state_record(const Program& p, const NvnState& s, const Targets& at, VkPrimitiveTopology topo, const uint8_t color_types[8]) {"), "fwrite(&r, sizeof r, 1, state_file)"));
    CHECK(calls_of(draw, "state_record_compute") == 2);
    CHECK(src_count(src_block(draw, "void dispatch(VkCommandBuffer cmd, NvnState& s, uint32_t x, uint32_t y, uint32_t z, uint64_t indirect,"),
                    "state_record_compute(p.key)") == 1);
}
