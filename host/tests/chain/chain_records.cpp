// HOS_CHAIN's buffer holds HOS_CHAIN_RECORDS records (host/hos_chain.c): 2,097,152 unset, the floor and past the default
// kept and stopped at exactly; bad values, no memory: the default, logged; a short or failed write logged as failed; a
// note under way at the stop waited for; the records freed once after the write; HOS_CHAIN unset reads nothing more.
#include "self_run.h"
#include <cstdio>
#include <regex>
#include <sstream>
#include <vector>
extern "C" int chain_child(int argc, char** argv);
static int run_case(const char* name) {   // ("mode fill")
    std::istringstream in(name);
    std::string mode, fill;
    in >> mode >> fill;
    char* argv[] = {(char*)"chain", mode.data(), fill.data(), nullptr};
    return chain_child(3, argv);
}
LS_SELF_MAIN(run_case)

constexpr long long DEFAULT = 2 << 20, FLOOR = 1 << 20, CEILING = 32 << 20;
struct Run { std::string out, path; };
static Run run(const std::string& mode, long long fill, const char* records, bool chain = true, const char* calloc_max = nullptr,
               const char* fwrite_max = nullptr, bool ferror_set = false, bool stuck = false) {
    static TempDir dir;
    const std::string path = dir / "chain.bin";
    std::remove(path.c_str()), std::remove((path + ".go").c_str());
    ScopedEnv a("HOS_CHAIN", chain ? path.c_str() : nullptr), b("HOS_CHAIN_RECORDS", records), c("TEST_CALLOC_MAX", calloc_max),
        d("TEST_FWRITE_MAX", fwrite_max), e("TEST_FERROR", ferror_set ? "1" : nullptr), g("TEST_STUCK", stuck ? "1" : nullptr);
    const SelfRun r = run_self(mode + " " + std::to_string(fill));
    CHECK(r.status == 0);
    return {r.out, path};
}
static bool has(const std::string& out, const std::string& s) { return out.find(s) != std::string::npos; }
static void exact_file(const std::string& path, long long n) {
    const std::string data = read_file(path);
    std::smatch m;
    REQUIRE(std::regex_search(data, m, std::regex("^HOSCHAIN1\\n(?:thread [^\\n]*\\n)*records (\\d+)\\n")));
    CHECK(std::stoll(m[1]) == n);
    CHECK((long long)(data.size() - m.length(0)) == n * 32);
}

TEST_CASE("a window longer than the buffer stops at exactly its size, every note kept in order, freed once after the write") {
    const std::pair<const char*, long long> sizes[] = {{"2500000", 2500000}, {nullptr, DEFAULT}, {"1048576", FLOOR}};
    for (auto [records, cap] : sizes) {
        CAPTURE(cap);
        const Run r = run("fill", cap + 1000, records);
        const std::string n = std::to_string(cap), written = "LOG: chain: " + n + " records of 1 threads written to";
        CHECK(has(r.out, "STOPPED: " + n + "\n"));
        CHECK(has(r.out, "FILE: records " + n + ", " + n + " in the file, first out of order -1\n"));
        CHECK(has(r.out, written + " " + r.path));
        exact_file(r.path, cap);
        CHECK(has(r.out, "LOG: chain: recording (" + r.path + ", at most " + n + " records)"));
        CHECK(!has(r.out, "POLLED AGAIN\n"));
        CHECK(has(r.out, "SHORT SLEEPS: 0\n"));
        const size_t freed = r.out.find("FREE\n");
        CHECK((freed != std::string::npos && r.out.find("FREE\n", freed + 1) == std::string::npos && r.out.find(written) < freed));
    }
    const Run r = run("fill", 1000, "2500000");   // (a window that ends first)
    CHECK(has(r.out, "STOPPED: -1\n"));
    CHECK(has(r.out, "FILE: records 1000, 1000 in the file, first out of order -1\n"));
}

TEST_CASE("bad values and no memory: the default, logged; HOS_CHAIN unset reads nothing more") {
    const std::string d = std::to_string(DEFAULT);
    for (const char* v : {"0", "lots", "8M", "0x800000", "1048575", "33554433", "-2500000", "99999999999999999999", ""}) {
        CAPTURE(v);
        const Run r = run("size", 0, v);
        CHECK(has(r.out, "CALLOC: " + d + "\n"));
        CHECK(has(r.out, "at most " + d + " records)"));
        CHECK(has(r.out, "ON: 1\n"));
        CHECK(has(r.out, std::string("LOG: chain: HOS_CHAIN_RECORDS=") + v + " is not a number of records from 1048576 to 33554432; " + d +
                             " instead") == (*v != 0));
    }
    Run r = run("size", 0, " 2500000 ");
    CHECK((has(r.out, "CALLOC: 2500000\n") && has(r.out, "at most 2500000 records)")));
    r = run("size", 0, "33554432", true, "4194304");
    CHECK(has(r.out, "CALLOC: 33554432\nLOG: chain: no memory for 33554432 records (HOS_CHAIN_RECORDS); " + d + " instead\nCALLOC: " + d + "\n"));
    CHECK((has(r.out, "at most " + d + " records)") && has(r.out, "ON: 1\n")));
    r = run("size", 0, nullptr, true, "0");
    CHECK(has(r.out, "LOG: chain: no memory for the records\nTHREAD RETURNED\n"));
    CHECK(!has(r.out, "ON:"));
    r = run("size", 0, "lots", false);
    CHECK(r.out == "GETENV: HOS_CHAIN\nRETURNED\n");
}

TEST_CASE("a note under way at the stop; a short or failed write") {
    Run r = run("fill", 1000, "2500000", true, nullptr, nullptr, false, true);
    CHECK(has(r.out, "LOG: chain: a note was still being written after about 1 s; the records are written as they are\n"));
    CHECK(has(r.out, "LOG: chain: 1000 records of 1 threads written to"));
    CHECK(!has(r.out, "FREE\n"));
    CHECK(has(r.out, "SHORT SLEEPS: 100\n"));
    for (bool short_write : {true, false}) {
        CAPTURE(short_write);
        r = run("fill", 1000, "2500000", true, nullptr, short_write ? "10" : nullptr, !short_write);
        CHECK(has(r.out, "LOG: chain: writing " + r.path + " failed after " + (short_write ? "10" : "1000") + " of 1000 records\n"));
        CHECK(!has(r.out, "LOG: chain: 1000 records of 1 threads written to"));
    }
}
