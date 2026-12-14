// The preparation's journal (prepare_journal.h): written before and after each call into the driver's compiler, read back by
// the builder's supervisor (supervisor.rs) when the run died. Three runs (one dies in a call, one names an entry past its limit,
// one gets through) write exactly the journal the supervisor's tests read; and the source journals the three driver calls.
#include "self_run.h"
#include "source_text.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Interrupt the first journal line after the writer has marked the file busy.
static bool interrupt_run;
static size_t journal_write(const void* ptr, size_t size, size_t count, FILE* f) {
    if (interrupt_run && size == 1 && count >= 4 && !std::memcmp(ptr, "run ", 4)) std::_Exit(17);
    return std::fwrite(ptr, size, count, f);
}
#define fwrite journal_write
#include "gpu/vk/prepare_journal.h"
#undef fwrite
#include <regex>
using namespace prepare_journal;
static int bad;
static void need(bool ok, const char* what) { if (!ok) bad++, std::printf("FAIL: %s\n", what); }

TEST_CASE("identities, the asked list, the test switch, no journal") {
    const uint32_t amd = 0x1002, drv = 0x800161;
    const uint64_t key = 0x6eaa646d07ea4e43ull;
    CHECK_MESSAGE(identity(amd, drv, key) == "1002 00800161 6eaa646d07ea4e43", "an entry's identity");
    CHECK_MESSAGE(identity(amd, drv, key) + "\n" == driver_faults::line(amd, drv, key), "the identity is a line of the faults file");
    CHECK_MESSAGE(driver_faults::parse(identity(amd, drv, key) + "\n", amd, drv).count(key) == 1, "the game reads it as a faulted program");
    CHECK_MESSAGE(driver_faults::parse(identity(amd, drv, key) + "\n", amd, drv + 1).empty(), "another driver version tries it again");
    const Asked a = asked_parse("# a comment\nskip 00000000000000aa\nalone bb\nalone 00000000000000cc\nskip\nskip zz\n"
                                "other 12\nskip 0\nskip dd extra\n\nskip ee");
    CHECK_MESSAGE((a.skip.size() == 2 && a.skip.count(0xaa) && a.skip.count(0xee)), "the programs left out");
    CHECK_MESSAGE((a.alone.size() == 2 && a.alone.count(0xbb) && a.alone.count(0xcc)), "the suspects built one at a time");
    CHECK_MESSAGE((asked_parse("").skip.empty() && asked_parse("").alone.empty()), "an empty list");
    bool wrong = true;
    TestFault t = test_fault_parse("crash:5", &wrong);
    CHECK_MESSAGE((t.mode == 1 && t.every == 5 && !t.key && !wrong), "crash:5");
    CHECK_MESSAGE((test_fault_here(t, 5) && test_fault_here(t, 10)), "a program whose key is a multiple of 5");
    CHECK_MESSAGE((!test_fault_here(t, 4) && !test_fault_here(t, 11)), "not the other programs");
    CHECK_MESSAGE(!test_fault_here(t, 0), "not a shader of the renderer's own");
    t = test_fault_parse("hang:1", &wrong);
    CHECK_MESSAGE((t.mode == 2 && t.every == 1 && !wrong && test_fault_here(t, 7) && !test_fault_here(t, 0)), "hang:1: every program");
    t = test_fault_parse("crash:=6eaa646d07ea4e43", &wrong);
    CHECK_MESSAGE((t.mode == 1 && t.key == key && !t.every && !wrong), "crash:=<key>");
    CHECK_MESSAGE((test_fault_here(t, key) && !test_fault_here(t, key + 1) && !test_fault_here(t, 0)), "that program alone");
    t = test_fault_parse("hang:=ff", &wrong);
    CHECK_MESSAGE((t.mode == 2 && t.key == 0xff && !wrong), "hang:=<key>");
    for (const char* text : {"crash:0", "boom", "crash:5x", "hang:", "crash", "crash:=", "crash:=0", "hang:=xyz", "crash:-5"}) {
        t = test_fault_parse(text, &wrong);
        CHECK_MESSAGE((t.mode == 0 && wrong && !test_fault_here(t, 5)), text);
    }
    t = test_fault_parse(nullptr, &wrong);
    CHECK_MESSAGE((t.mode == 0 && !wrong), "not set");
    t = test_fault_parse("", &wrong);
    CHECK_MESSAGE((t.mode == 0 && !wrong), "set to nothing");
    CHECK_MESSAGE(!test_fault_here(t, 5), "nothing fires when it is not set");
    Writer none;   // (no file: a game run, or a journal that could not be opened)
    CHECK_MESSAGE((!none.on() && none.begin(kGraphics, 1, 0, 0) == 0 && none.overdue(1, 1000) == 0 && none.open_count() == 0), "no journal");
    none.end(0, 0, 0);
    CHECK_MESSAGE(!none.open("", amd, drv, 0), "a file that cannot be opened is no journal");
    CHECK_MESSAGE(kExitEntryLimit == 6, "the exit status of a run that named an entry past its limit");
}

static int write(const char* path, uint64_t from, const char* how) {
    Writer w;
    if (!w.open(path, 0x1002, 0x800161, from)) return 2;
    need(w.on(), "the journal is open");
    const uint64_t a = w.begin(kModule, 0x11, 0x40, 1000);
    w.end(a, 0, 1007);
    const uint64_t b = w.begin(kGraphics, 0xaaaa, 0x8, 1010);
    const uint64_t c = w.begin(kCompute, 0xbbbb, 0, 1011);
    w.end(c, -77, 1500);
    const uint64_t own = w.begin(kModule, 0, 0x10, 1600);
    w.end(own, 0, 1601);
    need(a == from + 1 && b == from + 2 && c == from + 3 && own == from + 4, "entries are numbered on from the run before");
    need(w.open_count() == 1, "one entry is open");
    if (bad) return 1;
    if (!strcmp(how, "die")) std::_Exit(9);   // (inside entry b: nothing is closed, no buffer of the C library is written out)
    if (!strcmp(how, "limit")) {
        uint64_t program = 0;
        int64_t ms = 0;
        need(w.overdue(5000, 3000) == 0, "not overdue yet");
        need(w.overdue(0, 99000) == 0, "no limit");
        need(w.overdue(5000, 7010, &program, &ms) == b && program == 0xaaaa && ms == 6000, "the entry past its limit");
        if (bad) return 1;
        std::_Exit(kExitEntryLimit);
    }
    w.end(b, 0, 1700);
    w.end(b, 0, 1800);   // (twice: nothing)
    need(w.open_count() == 0 && w.overdue(1, 99000) == 0, "nothing is open");
    return bad ? 1 : 0;
}

static int run_case(const std::string& c) {   // ("<from>:die|limit|ok"; JOURNAL: the file)
    interrupt_run = c == "0:interrupt";
    return write(getenv("JOURNAL"), std::strtoull(c.c_str(), nullptr, 10), c.c_str() + c.find(':') + 1);
}

static int supervisor_exit_entry_limit() {
    std::smatch m;
    const std::string s = read_repo_file("builder/crates/build-driver/src/supervisor.rs");
    REQUIRE(std::regex_search(s, m, std::regex(R"(pub const EXIT_ENTRY_LIMIT: i32 = (\d+);)")));
    return std::stoi(m[1]);
}

TEST_CASE("an interrupted reusable journal write leaves a flushed busy marker") {
    TempDir tmp;
    const std::string journal = tmp / "longshot_prepare_journal.txt";
    ScopedEnv env("JOURNAL", journal.c_str());
    write_file(journal + ".pending", "LSJ1+", 5);
    CHECK(run_self("0:interrupt").status == 17);
    CHECK(read_file(journal + ".pending") == "!BUSY");
}

TEST_CASE("a marker with trailing bytes is not reused") {
    TempDir tmp;
    const std::string journal = tmp / "longshot_prepare_journal.txt";
    ScopedEnv env("JOURNAL", journal.c_str());
    write_file(journal + ".pending", "LSJ1+!", 6);
    CHECK(run_self("0:die").status == 9);
    CHECK_FALSE(std::filesystem::exists(journal + ".pending"));
}

TEST_CASE("three runs write the same journal with either marker protocol") {
    for (const bool reuse : {false, true}) {
        TempDir tmp;
        const std::string journal = tmp / "longshot_prepare_journal.txt";
        ScopedEnv env("JOURNAL", journal.c_str());
        if (reuse) write_file(journal + ".pending", "LSJ1+", 5);
        CHECK(run_self("0:die").status == 9);
        const std::string first = read_file(journal);
        CHECK((!first.empty() && first.back() == '\n' && first.rfind("run 1002 00800161 0\n", 0) == 0));
        if (reuse) CHECK(read_file(journal + ".pending") == "LSJ1+");
        else CHECK_FALSE(std::filesystem::exists(journal + ".pending"));
        CHECK(run_self("4:limit").status == supervisor_exit_entry_limit());
        CHECK(run_self("8:ok").status == 0);
        CHECK(read_file(journal) == read_repo_file("builder/crates/build-driver/tests/data/prepare_journal.txt"));
    }
    const auto keys = driver_faults::parse("# Longshot: programs the graphics driver's compiler faulted on\n# (a comment)\n"
                                           "1002 00800161 000000000000aaaa\n1002 00800161 000000000000cccc\n1002 00800170 000000000000dddd\n",
                                           0x1002, 0x800161);
    CHECK((keys.size() == 2 && keys.count(0xaaaa) && keys.count(0xcccc)));
}

TEST_CASE("the three driver calls are journalled, outside the guards, and the run's exits are the supervisor's") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), main = read_repo_file("gpu/vk/vk_main.cpp");
    const std::string header = read_repo_file("gpu/vk/prepare_journal.h");
    const struct { const char* fn; const char* begin; const char* call; } calls[] = {
        {"VkResult guarded_graphics_held(", "JournalEntry entry(prepare_journal::kGraphics,", "guarded_graphics(cache, ci, pl)"},
        {"VkResult guarded_compute_held(", "JournalEntry entry(prepare_journal::kCompute,", "guarded_compute(cache, ci, pl)"},
        {"VkResult extern_guarded_shader_module(", "JournalEntry entry(prepare_journal::kModule,", "entry.end(guarded_shader_module(ci, m))"}};
    for (const auto& c : calls) {
        CAPTURE(c.fn);
        const std::string body = src_block(draw, c.fn);
        const size_t call = src_at(body, c.call);
        CHECK(src_at(body, c.begin) < call);
        CHECK(src_at(body, "entry.end(") <= call + std::strlen(c.call));
        CHECK(src_at(body, "if (entry.skip) return") < call);   // (a program the supervisor named is not handed to the driver)
        CHECK(src_has(body, "kPrepareSkip"));   // (a skip is not reported as a driver fault)
    }
    CHECK(src_has(src_block(draw, "bool journal_wanted() {"), "env_on(\"LONGSHOT_PREPARE_ONLY\")"));
    const std::string entry = src_block(draw, "struct JournalEntry {");
    CHECK((src_has(entry, "if (!journal_wanted()) return;") && src_has(entry, "if (!j.asked.alone.empty()) j.alone_mu.lock()")));
    CHECK(src_at(entry, "j.writer.begin(") < src_at(entry, "journal_test_fault("));
    CHECK(src_has(src_block(draw, "bool driver_faulted_program(uint64_t key) {"), "journal_module_program"));
    const std::string put = src_block(header, "void put(const char* line) {");
    CHECK(src_at(put, "fwrite(") < src_at(put, "fflush(f_)"));   // (a line handed to the system before the driver call)
    CHECK(src_has(header, "fopen(path.c_str(), \"ab\")"));
    CHECK(src_has(header, "constexpr int kExitEntryLimit = " + std::to_string(supervisor_exit_entry_limit()) + ";"));
    CHECK(src_has(src_block(main, "void prepare_entry_watch() {"), "if (prepare_journal_overdue()) prepare_end(prepare_journal::kExitEntryLimit);"));
    CHECK(src_has(src_block(main, "void prepare_watchdog() {"), "prepare_end(4);"));
    const std::string supervised = src_block(main, "void prepare_supervised() {");
    for (const char* want : {"if (!prepare_only()) return;", "prepare_entry_watch();", "prepare_restart_forgive();"}) CHECK_MESSAGE(src_has(supervised, want), want);
    const std::string started = main.substr(src_at(main, "bool started_up() {"));
    CHECK(src_at(started, "prepare_supervised();") < src_at(started, "if (prepare_only()) {"));
    const std::string args = read_repo_file("host/prepare_args.h"), supervisor = read_repo_file("builder/crates/build-driver/src/supervisor.rs");
    const std::pair<const char*, const char*> switches[] = {{"--prepare-journal", "LONGSHOT_PREPARE_JOURNAL"}, {"--prepare-from", "LONGSHOT_PREPARE_FROM"},
        {"--prepare-skip", "LONGSHOT_PREPARE_SKIP"}, {"--prepare-entry-limit", "LONGSHOT_PREPARE_ENTRY_S"}};
    for (const auto& [arg, sw] : switches) {
        CAPTURE(arg);
        CHECK(src_has(args, std::string("if (!strcmp(arg, \"") + arg + "\")) return \"" + sw + "\";"));
        CHECK(src_has(supervisor, std::string("\"") + arg + "\""));
        CHECK(src_has(draw, std::string("getenv(\"") + sw + "\")"));
    }
    const std::string stamp = read_repo_file("builder/crates/build-compile/src/generated/shader_stamp.rs");
    std::smatch f;
    REQUIRE(std::regex_search(stamp, f, std::regex(R"(const FILES: \[&str; \d+\] = \[([^\]]*)\];)")));
    const std::string files = f[1];
    for (const char* name : {"prepare_journal.h", "vk_draw.cpp", "vk_main.cpp", "vk_internal.h", "driver_faults.h"})
        CHECK_MESSAGE(!src_has(files, std::string("\"") + name + "\""), name);
    const std::regex quoted("\"([^\"]+)\"");
    for (std::sregex_iterator m(files.begin(), files.end(), quoted), e; m != e; ++m)
        CHECK_MESSAGE(!src_has(read_repo_file("gpu/vk/" + (*m)[1].str()), "prepare_journal"), (*m)[1].str());
}

LS_SELF_MAIN(run_case)
