// Every program the shader preparation counts as failed is counted on a line by its reason, the ones past the 30 lines that
// name them too (a Mac start's "70 failed" named 31): vk_shader.cpp's catches, seed_stage_failed and shader_fail_lines, cut,
// over stand-ins, with 8 threads failing at once.
#include "check.h"
#include "source_text.h"
#include "std_all.h"
#include <iterator>
#include <regex>
#include <stdexcept>

namespace fx {
enum LogLevel : int { log_error, log_warn, log_info, log_debug, log_trace };
std::mutex log_mu;
std::vector<std::string> lines;
void vlog(LogLevel level, const char* fmt, va_list a) {   // (vk_main.cpp vlogf's tags)
    static const char* const tags[] = {"[error] ", "[warn] ", "", "[debug] ", "[trace] "};
    char b[1024];
    const int n = std::snprintf(b, sizeof b, "%s", tags[level]);
    std::vsnprintf(b + n, sizeof b - n, fmt, a);
    std::lock_guard<std::mutex> lk(log_mu);
    lines.push_back(b);
}
void logf(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vlog(log_info, fmt, a);
    va_end(a);
}
void logf_at(LogLevel level, const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vlog(level, fmt, a);
    va_end(a);
}
void left_out_remember(uint64_t) {}   // (the rejection cache is another test's subject)
#include "cut/fail_counts.inc"
struct Program { uint64_t key = 0; bool failed = false; };
struct Code { int stage = -1; uint64_t key = 0; std::string why; };
struct Forced { std::map<int, int> want; };
Forced* forced = nullptr;

void translate_into(Program& p, const char* what) {
    try {
        throw std::runtime_error(what);
    } catch (const std::exception& e) {
#include "cut/fail_translate_catch.inc"
}
void translate_mesh_into(Program& p, const char* what) {
    try {
        throw std::runtime_error(what);
    } catch (const std::exception& e) {
#include "cut/fail_mesh_catch.inc"
}
std::atomic<int64_t> st_cache_hits;   // (shader_stats's program cache line: not this test's)
#include "cut/fail_lines.inc"
const Program* seed_translate(const Code& c, uint64_t key) {   // (seed_translate's and seed_compute's return)
    return seed_stage_failed(c, key), st_failed++, nullptr;
}
}  // namespace fx

static int count_of(const std::string& line) {   // (the N of ": N program(s) (")
    const size_t at = line.rfind(": ");
    return at == std::string::npos ? 0 : std::atoi(line.c_str() + at + 2);
}

TEST_CASE("no failure: no count line") {
    fx::shader_fail_lines();
    CHECK(fx::lines.empty());
}

TEST_CASE("each reason's count line, the ones past its 30 named lines included") {
    using namespace fx;
    for (uint64_t i = 0; i < 69; i++) {   // (a Mac start's networks: 30 trace lines named 30 of them)
        Program p;
        p.key = 0x1000 + i;
        translate_into(p, network_left_out);
    }
    {   // (answers seed_compute only tries: neither counted nor named)
        Forced f;
        f.want[1] = 2;
        forced = &f;
        Program a, b;
        a.key = 0xa, b.key = 0xb;
        translate_into(a, network_left_out);
        translate_into(b, "a trial");
        forced = nullptr;
    }
    std::vector<std::thread> threads;   // (the preparation's workers fail at once: 8 x 5 other failures)
    for (int t = 0; t < 8; t++)
        threads.emplace_back([t] {
            for (int i = 0; i < 5; i++) {
                Program p;
                p.key = 0x2000 + (uint64_t)(t * 5 + i);
                translate_into(p, "vkCreateShaderModule failed");
            }
        });
    for (std::thread& t : threads) t.join();
    for (uint64_t i = 0; i < 2; i++) {
        Program p;
        p.key = 0x3000 + i;
        translate_mesh_into(p, "Mesh instruction markers not found");
    }
    seed_translate(Code{5, 0x79116b290d46542full, "the branch at instruction 16404 (+0x40140) goes outside the program"},
                   0x79116b290d46542full);
    shader_fail_lines();
    CHECK(st_failed.load() == 112);
    int named = 0, trace = 0;
    for (const std::string& l : lines) {
        if (l.find(" not translated: ") == std::string::npos || l.find("program ") == std::string::npos) continue;
        named++;
        const bool network = src_has(l, "network left out"), at_trace = l.rfind("[trace] ", 0) == 0;
        trace += network;
        CHECK_MESSAGE(network == at_trace, l);   // (the networks' lines at trace level, the rest at the default)
        CHECK_MESSAGE(!(src_has(l, "program 000000000000000a ") || src_has(l, "program 000000000000000b ")), l);
    }
    CHECK(named == 63);
    CHECK(trace == 30);
    REQUIRE(lines.size() >= 4);
    const std::vector<std::string> want = {
        "vk: not translated, a network left out on this card: 69 programs (the first 30 named at trace level)",
        "vk: not translated: 40 programs (the first 30 named above)", "vk: not translated, mesh: 2 programs (named above)",
        "vk: not translated, a seed stage that does not parse: 1 program (named above)"};
    int total = 0;
    for (size_t i = 0; i < 4; i++) {
        const std::string& got = lines[lines.size() - 4 + i];
        CHECK(got == want[i]);
        total += count_of(got.substr(0, got.find(" (")));
    }
    CHECK(total == 112);
    /* the performance summary's program_failed (perf_report.cpp): every failure but the networks left out on purpose */
    int64_t translated = -1, failed = -1, not_translated = -1;
    shader_stats(&translated, &failed, &not_translated);
    CHECK(failed == 112);
    CHECK_MESSAGE(not_translated == 40 + 2 + 1, "a reason's failures left out, or the networks left out taken in");
}

TEST_CASE("each failure counted goes with one count line, logged right after the preparation's") {
    const std::string shader = read_repo_file("gpu/vk/vk_shader.cpp");
    // (longshot: a network left out returns before the throw as well as in its catch, and a non-standard exception has its own
    // catch: macOS's exceptions across two libc++ images)
    CHECK(src_count(shader, "st_failed++") == 6);
    for (const char* n : {"st_left_out++ < kFailNamed", "st_not_translated++ < kFailNamed"}) CHECK_MESSAGE(src_count(shader, n) == 2, n);
    for (const char* n : {"st_mesh_not_translated++ < kFailNamed", "st_stage_failed++ < kFailNamed"}) CHECK_MESSAGE(src_count(shader, n) == 1, n);
    CHECK(src_count(shader, "seed_stage_failed(") == 3);
    const std::regex callers(R"(seed_stage_failed\([^;]*?\), st_failed\+\+)");
    CHECK(std::distance(std::sregex_iterator(shader.begin(), shader.end(), callers), std::sregex_iterator()) == 2);
    const std::string run = src_block(read_repo_file("gpu/vk/vk_draw.cpp"), "bool prepare_run(");
    const size_t head = src_at(run, "logf(\"vk: prepared %zu shader programs");
    const size_t end = run.find(';', run.find("std::chrono::steady_clock::now() - t0).count())", head)) + 1;
    const size_t next = run.find_first_not_of(" \n", end);
    CHECK(run.compare(next, 20, "shader_fail_lines();") == 0);
}
