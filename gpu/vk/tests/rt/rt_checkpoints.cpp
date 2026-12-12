// RX_VK_CHECKPOINTS names the ray tracing work in a lost device's report: every dispatch and build in gpu/vk/vk_rt_*.cpp
// has a marker of its own in front of it, on its command buffer (a build's before the boundary that hands it the thread's
// recording), and the report (vk_draw.cpp, over a stand-in GPU writing AMD's buffer markers) names each kind and name.
#include "check.h"
#include "source_text.h"
#include "std_all.h"
#include <filesystem>
#include <regex>

typedef struct VkCommandBuffer_T* VkCommandBuffer;
static VkCommandBuffer const CMD = reinterpret_cast<VkCommandBuffer>(uintptr_t{0x1000});
static std::vector<std::string> lines;   // (what the report logged)
static void logf(const char* f, ...) {
    char s[1024];
    va_list a;
    va_start(a, f);
    vsnprintf(s, sizeof s, f, a);
    va_end(a);
    lines.push_back(s);
}
namespace mkwvk {
static uint64_t texture_frame_no() { return 7; }
static std::vector<uint32_t> set;   // (the markers recorded, by slot: the stand-in GPU's command buffer)
static bool checkpoints_on() { return true; }
static void set_checkpoint(VkCommandBuffer, uint32_t i, uint32_t) { set.push_back(i); }
volatile uint32_t* marker_words = nullptr;
namespace {
#include "cut/rcp_ring.inc"
#include "cut/rcp_kind.inc"
}   // namespace
#include "cut/rcp_mark.inc"
namespace {
#include "cut/rcp_report.inc"
}   // namespace
}   // namespace mkwvk
using namespace mkwvk;
static uint32_t words[2 << 16];

// a draw finished, the marker under test, then a draw reached and never finished: the report's RUNNING after line is the marker's
template <class F> static std::string running_after(F mark, int torn = 0) {
    std::memset(words, 0, sizeof words);
    marker_words = words;
    checkpoint_n = 0, set.clear(), lines.clear();
    checkpoint_mark(CMD, 0x1111, 'd');
    mark();
    checkpoint_mark(CMD, 0x2222, 'd');
    REQUIRE(set.size() == 3);
    for (size_t k = 0; k < set.size(); k++) {
        words[2 * set[k]] = static_cast<uint32_t>(k + 1);
        if (k < 2) words[2 * set[k] + 1] = static_cast<uint32_t>(k + 1);
    }
    if (torn) checkpoints[set[1]].kind = 'R';   // (a ring entry read while a thread writes it: R's kind over a draw's key)
    buffer_markers_report();
    for (const std::string& l : lines)
        if (l.find("RUNNING after") != std::string::npos) return l;
    return "";
}

// ---- the sources: comments blanked in `code`, literals' insides blanked too in `bare`, both of the same length ----
static void blank(const std::string& t, std::string& code, std::string& bare) {
    code = bare = t;
    for (size_t i = 0; i < t.size();) {
        if (t.compare(i, 2, "//") == 0 || t.compare(i, 2, "/*") == 0) {
            const size_t end = t[i + 1] == '/' ? std::min(t.find('\n', i), t.size()) : std::min(t.find("*/", i + 2), t.size() - 2) + 2;
            for (size_t j = i; j < end; j++) code[j] = bare[j] = t[j] == '\n' ? '\n' : ' ';
            i = end;
        } else if (t[i] == '"' || t[i] == '\'') {
            size_t j = i + 1;
            while (j < t.size() && t[j] != t[i]) j += t[j] == '\\' ? 2 : 1;
            for (size_t k = i + 1; k < j && k < t.size(); k++) bare[k] = ' ';
            i = j + 1;
        } else {
            i++;
        }
    }
}
static std::vector<std::string> args_of(const std::string& code, size_t paren) {   // (the top-level arguments of a call)
    std::vector<std::string> out;
    int depth = 0;
    size_t start = paren + 1;
    const auto trim = [](std::string s) { return std::regex_replace(s, std::regex(R"(^\s+|\s+$)"), ""); };
    for (size_t j = paren; j < code.size(); j++) {
        const char c = code[j];
        if (c == '(' || c == '[' || c == '{') depth++;
        else if (c == ')' || c == ']' || c == '}') {
            if (--depth == 0) return out.push_back(trim(code.substr(start, j - start))), out;
        } else if (c == ',' && depth == 1) out.push_back(trim(code.substr(start, j - start))), start = j + 1;
    }
    return out;
}
static size_t enclosing_brace(const std::string& bare, size_t at) {
    std::vector<size_t> stack;
    for (size_t j = 0; j < at; j++)
        if (bare[j] == '{') stack.push_back(j);
        else if (bare[j] == '}' && !stack.empty()) stack.pop_back();
    return stack.empty() ? 0 : stack.back();
}
static bool literal(const std::string& s) { return s.size() >= 2 && s.front() == '"' && s.back() == '"' && s.find('"', 1) == s.size() - 1; }
// a helper's rt_mark(cmd, what), what its const char (&what)[N] parameter: what every call of the helper in the file passes
static std::vector<std::string> forwarded(const std::string& code, const std::string& bare, const std::string& what, size_t brace) {
    if (!std::regex_match(what, std::regex(R"([A-Za-z_]\w*)"))) return {};
    const size_t from = std::max(bare.rfind(';', brace), bare.rfind('}', brace));
    const std::string head = bare.substr(from == std::string::npos ? 0 : from + 1, brace - (from == std::string::npos ? 0 : from + 1));
    std::smatch sig;
    if (!std::regex_search(head, sig, std::regex(R"((\w+)\s*\(([^()]*\(&\s*)" + what + R"(\s*\)[^()]*)\)\s*(?:const\s*)?$)"))) return {};
    std::vector<std::string> params;
    std::stringstream ps(sig[2].str());
    for (std::string p; std::getline(ps, p, ',');) params.push_back(p);
    size_t at = 0;
    while (at < params.size() && !std::regex_search(params[at], std::regex(R"(\(&\s*)" + what + R"(\s*\))"))) at++;
    std::vector<std::string> passed;
    const std::regex call(R"((?:\.|->))" + sig[1].str() + R"(\s*\()");
    for (std::sregex_iterator c(bare.begin(), bare.end(), call), e; c != e; ++c) {
        const auto a = args_of(code, c->position() + c->length() - 1);
        passed.push_back(at < a.size() ? a[at] : "");
    }
    return passed;
}

TEST_CASE("every dispatch and build of the ray tracing has a marker of its own, and the report names each") {
    std::set<char> kinds;
    std::set<std::string> names;
    int files = 0;
    const std::regex work(R"(\b(vkCmdDispatchIndirect|vkCmdDispatch|as_build|mm_build)\s*\()"), mark(R"(\b(rt_mark|checkpoint_mark)\s*\()");
    for (const auto& f : std::filesystem::directory_iterator(repo_path("gpu/vk"))) {
        const std::string name = f.path().filename().string();
        if (name.rfind("vk_rt_", 0) != 0 || f.path().extension() != ".cpp") continue;
        files++;
        std::string code, bare;
        blank(read_file(f.path().string()), code, bare);
        size_t prev = 0;
        for (std::sregex_iterator m(bare.begin(), bare.end(), work), e; m != e; prev = m->position() + m->length(), ++m) {
            const std::string where = name + ":" + std::to_string(std::count(code.begin(), code.begin() + m->position(), '\n') + 1) + ": " + (*m)[1].str();
            CAPTURE(where);
            const size_t start = std::max(enclosing_brace(bare, m->position()), prev);
            std::smatch last;
            bool found = false;
            for (std::sregex_iterator k(bare.begin() + start, bare.begin() + m->position(), mark), ke; k != ke; ++k) last = *k, found = true;
            if (!found) { FAIL_CHECK("no marker in front of it, in its block, after the GPU work before it"); continue; }
            const size_t mark_at = start + last.position();
            const auto margs = args_of(code, mark_at + last.length() - 1), wargs = args_of(code, m->position() + m->length() - 1);
            CHECK((!margs.empty() && !wargs.empty() && margs[0] == wargs[0]));   // (the same command buffer)
            if (last[1] == "rt_mark") {
                const auto passed = margs.size() == 2 && !literal(margs[1]) ? forwarded(code, bare, margs[1], enclosing_brace(bare, mark_at)) : std::vector<std::string>{};
                if (margs.size() == 2 && literal(margs[1])) names.insert(margs[1].substr(1, margs[1].size() - 2));
                else if (!passed.empty() && std::all_of(passed.begin(), passed.end(), literal))
                    for (const auto& p : passed) names.insert(p.substr(1, p.size() - 2));
                else FAIL_CHECK("rt_mark's name is not a string literal: the report reads it after the frame that set it");
            } else if (margs.size() == 3 && std::regex_match(margs[2], std::regex("'.'"))) {
                kinds.insert(margs[2][1]);
            } else {
                FAIL_CHECK("checkpoint_mark's kind is not a character literal");
            }
            if ((*m)[1] == "as_build" || (*m)[1] == "mm_build")   // (the marker goes through vk_work.h: before the boundary)
                CHECK(std::regex_search(bare.substr(mark_at, m->position() - mark_at), std::regex(R"(\brec::boundary\s*\()")));
        }
    }
    CHECK(files > 0);
    for (const char k : kinds) {
        CAPTURE(k);
        const std::string l = running_after([k] { checkpoint_mark(CMD, 0x3, k); });
        CHECK((src_has(l, "(rt ") && !src_has(l, "(?")));
    }
    static std::vector<std::string> kept(names.begin(), names.end());   // (the report reads a name after the frame)
    for (const std::string& n : kept) {
        CAPTURE(n);
        const std::string l = running_after([&n] { checkpoint_name_mark(CMD, n.c_str()); });
        CHECK((src_has(l, n) && !src_has(l, "(?")));
    }
    for (const uint64_t key : {0x2222ull, 0xdeadbeef00ull, 0x1ull, ~0ull})   // (a torn entry: the report still whole)
        CHECK_FALSE(running_after([key] { checkpoint_mark(CMD, key, 'd'); }, 1).empty());
}
