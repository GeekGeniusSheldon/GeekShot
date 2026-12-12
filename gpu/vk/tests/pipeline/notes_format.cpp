// The pipeline notes' layout has its own format number (vk_draw.cpp kNotesFormat, notes_stamp): what a note holds as it lies
// in memory (PipeNote, NvnState, the NVN structs in it) is hashed from the source, and the hash recorded for kNotesFormat must
// match. A change fails here until kNotesFormat is raised and the new hash recorded (the failure prints it). And every place
// that keeps a pipeline built from a note under its key checks the key holds (note_key_holds).
#include "check.h"
#include "source_text.h"

#include "std_all.h"
#include <cctype>

static const std::map<int, std::string> kRecorded = {{1, "6391e622ca8a3cb1"}};

static std::string normal(const std::string& t) {   // (comments out, spacing collapsed)
    std::string out;
    bool space = false;
    for (size_t i = 0; i < t.size();) {
        size_t e = std::string::npos;
        if (t.compare(i, 2, "//") == 0) e = t.find('\n', i);
        else if (t.compare(i, 2, "/*") == 0) e = t.find("*/", i + 2), e = e == std::string::npos ? e : e + 2;
        else if (std::isspace((unsigned char)t[i])) e = i + 1;
        else {
            if (space && !out.empty()) out += ' ';
            space = false, out += t[i++];
            continue;
        }
        space = true, i = std::min(e, t.size());
    }
    return out;
}

static std::string typedef_of(const std::string& text, const std::string& name) {
    const std::string tail = "} " + name + ";";
    const size_t end = src_at(text, tail);
    if (end == std::string::npos) return "";
    const size_t start = text.rfind("typedef struct", end);
    return text.substr(start, end + tail.size() - start);
}

TEST_CASE("what a pipeline note holds is kNotesFormat's") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string stamp = src_block(draw, "uint64_t notes_stamp() {");
    for (const char* n : {"kNotesFormat", "sizeof(PipeNote)", "sizeof(NvnState)"}) CHECK_MESSAGE(src_has(stamp, n), n);
    const size_t at = src_at(draw, "constexpr uint32_t kNotesFormat = ");
    const int format = std::atoi(draw.c_str() + at + 34);

    const std::string state = read_repo_file("gpu/vk/vk_state.h"), nvn = read_repo_file("gpu/render/rx_nvn.h"),
                      api = read_repo_file("gpu/render/nvn_api.h");
    std::vector<std::string> parts = {src_block(read_repo_file("gpu/vk/vk_draw.h"), "struct PipeNote {")};
    const size_t stages = src_at(state, "constexpr int kNvnStages = ");
    parts.push_back(state.substr(stages, state.find(';', stages) + 1 - stages));
    parts.push_back(src_block(state, "struct NvnState {"));
    for (const char* n : {"nvn_view", "nvn_stage_data", "nvn_prog", "nvn_p_bind_buf", "nvn_blend_st", "nvn_color_st",
                          "nvn_chmask_st", "nvn_ms_st", "nvn_poly_st", "nvn_ds_st", "nvn_vs_st", "nvn_va_st", "nvn_p_set_rt"})
        parts.push_back(typedef_of(nvn, n));
    parts.push_back(typedef_of(api, "NVNbufferRange"));
    const size_t addr = src_at(api, " NVNbufferAddress;");
    const size_t td = api.rfind("typedef ", addr);
    parts.push_back(api.substr(td, addr + 18 - td));

    uint64_t h = 1469598103934665603ull;   // (FNV-1a of the parts' normal forms, one per line)
    std::string all;
    for (const auto& p : parts) all += (all.empty() ? "" : "\n") + normal(p);
    for (unsigned char c : all) h = (h ^ c) * 1099511628211ull;
    char now[17];
    std::snprintf(now, sizeof now, "%016llx", (unsigned long long)h);
    const auto want = kRecorded.find(format);
    CHECK_MESSAGE((want != kRecorded.end() && want->second == now), "what a note holds changed (fingerprint ", now,
                  "): raise kNotesFormat (", format, ") in vk_draw.cpp and record the new value in notes_format.cpp");
}

TEST_CASE("a pipeline built from a note is kept under its key only if the key holds") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK(src_has(src_block(draw, "void precompile_run(void (*progress)(size_t done, size_t total))"),
                  "if (p && note_key_holds(*p, n)) {"));
    CHECK(src_has(src_block(draw, "void precompile_at_create(void (*progress)(size_t done, size_t total))"),
                  "!note_key_holds(p, *note)) continue;"));
    CHECK(src_has(read_repo_file("gpu/vk/vk_programs.cpp"), "if (!note_key_holds(*p, *note)) continue;"));
}
