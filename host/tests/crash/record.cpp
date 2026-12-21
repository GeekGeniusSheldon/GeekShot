// The crash record: the game's half (host/hos_crash_record.c in record_child.c, this binary when given a mode) started,
// waited for and read by the builder's own code (builder/crates/crash/examples/record_child.rs), and the source rules
// that keep every exit of the game classified. The runs are Linux only (Windows' half is the builder's).
#define DOCTEST_CONFIG_IMPLEMENT
#include "src_rules.h"
#include <future>
#include <map>
#include <regex>

extern "C" int child_main(int argc, char** argv);

TEST_CASE("the report, fatal errors and the start keep their order") {
    const std::string glue = read_repo_file("host/mkw_glue.c"), threads = read_repo_file("host/hos_thread.c");
    const std::string report = src_block(glue, "static LONG WINAPI report_crash(");
    src_in_order(report, {"record_exception(info);", "const int log_report = hos_log_crash_begin();", "hos_log(",
                          "GetModuleHandleExA("});
    CHECK(report.rfind("hos_log(") < report.find("if (log_report) hos_log_crash_end();"));
    src_has_all(report, {"CRASH: exception %#lx (%s %#llx, guest %#llx) at %s+%#llx", "CRASH: host backtrace:",
                         "CRASH: thread %s, sp %#llx", "CRASH: guest backtrace: lr %#llx",
                         "CRASH: [x%d+%#05x] %016llx %016llx %016llx %016llx"});
    const std::string fatal = src_block(threads, "void hos_fatal(");
    src_in_order(fatal, {"hos_crash_record_fatal(", "vsnprintf("});
    src_has_all(fatal, {"log_flush();"});
    const std::string record = read_repo_file("host/hos_crash_record.c");   // (numbers and a wait: nothing that allocates)
    src_lacks(src_block(record, "int hos_crash_record_write("), {"hos_log(", "printf(", "malloc(", "fopen(", "open("});
    src_lacks(record, {"process_vm_readv"});   // (the seccomp filter refuses it)
    src_in_order(src_block(read_repo_file("gpu/vk/vk_replay.cpp"), "[[noreturn]] void replay_fatal(const char* why) {"),
                 {"logf(\"vk: FATAL:", "std::_Exit(3)"});
    const std::string logger = src_block(threads, "static void hos_vlog(");
    src_in_order(logger, {"hos_crash_record_fatal(", "snprintf(line,"});
    src_lacks(logger, {"redact"});   // (the builder redacts each line)
    for (const char* m : {"void hos_log(", "void hos_log_at("}) {
        const std::string w = src_block(threads, m);
        CHECK((src_has(w, "hos_vlog(") && !src_has(w, "hos_crash_record_fatal(")));
    }
    const std::string main_c = read_repo_file("host/hos_main.c");
    const size_t banner = src_at(main_c, "    hos_log(\"longshot %s\", LONGSHOT_VERSION);");
    CHECK(src_at(main_c, "hos_crash_record_start(LONGSHOT_VERSION);") < banner);
    src_in_order(main_c.substr(banner, src_at(main_c, "    void hos_control_start(const char *version);") - banner),
                 {"hos_log(\"longshot %s\"", "hos_log(\"run_id: %s\",", "hos_game_layout_log();"});
    src_in_order(main_c.substr(main_c.rfind("int main(int argc, char **argv) {")), {"hos_game_layout();", "hos_display_init();"});
    src_in_order(main_c, {"if (!reserve_guest()) {", "hos_crash_test_arm();"});   // (armed once the handlers are set)
    CHECK(src_has(src_block(main_c, "static DWORD WINAPI game_thread("), "hos_crash_clean_end();"));
    CHECK(std::regex_search(main_c, std::regex(
        "if \\(!hos_save_dir_choose\\(\\)\\) \\{\\n\\s+hos_log\\(\"fatal: the save folder can't be used")));
    const std::string finish = src_block(read_repo_file("host/hos_close.c"), "void hos_close_finish(");
    CHECK(src_count(finish, "hos_crash_clean_end();") == 1);
    src_in_order(finish, {"hos_log_flush();", "hos_crash_clean_end();"});
    const std::string stop = read_repo_file("host/windows_stop.c");
    src_in_order(src_block(stop, "static DWORD WINAPI stop_worker("), {"hos_close_finish();", "TerminateProcess(GetCurrentProcess(), 0);"});
    src_lacks(src_block(stop, "static DWORD WINAPI stop_messages("), {"hos_close_finish(", "hos_crash_clean_end("});
}

TEST_CASE("every exit of the game is classified: a normal one marks a clean end first") {
    const std::map<std::string, std::vector<std::string>> expected = {
        {"control.c", {"ExitProcess(0);"}},
        {"display.c", {"ExitProcess(1);", "ExitProcess(1);"}},   // (a window or the renderer that did not start, #2102)
        {"hos_main.c", {"ExitProcess(1);", "ExitProcess(result);", "ExitProcess(0);"}},   // (first: a mod's module refused)
        {"hos_close.c", {"ExitProcess((UINT)quit_code);", "ExitProcess((UINT)code);", "ExitProcess(0);"}},
        {"hos_svc.c", {"ExitProcess(0);"}},
        {"hos_thread.c", {"ExitProcess(3);"}},   // (fatal: a record, not a clean end)
        {"posix/display_sdl.c", {"ExitProcess(1);", "ExitProcess(1);", "ExitProcess(1);", "ExitProcess(1);"}},
        {"posix/darwin_fault.c", {"_exit(128 + sig);"}},   // (longshot: a fault while one is dispatched: fatal, a record)
        {"windows_stop.c", {"TerminateProcess(GetCurrentProcess(), 0);", "TerminateProcess(GetCurrentProcess(), STOP_TIMEOUT_EXIT);"}},
        {"posix/win32_posix.c", {"_exit((int)code);", "ExitProcess(code);"}},
        {"sandbox_windows.c", {"TerminateProcess(GetCurrentProcess(), SBXW_NEED_EXIT);"}},
    };
    const std::regex comments("/\\*[\\s\\S]*?\\*/|//[^\\n]*"), call("\\b(?:ExitProcess|TerminateProcess|_exit|_Exit)\\s*\\([^;{}\\n]*\\);"),
        decl("\\bvoid\\s*$");
    std::map<std::string, std::vector<std::string>> seen;
    namespace fs = std::filesystem;
    for (const char* base : {"host", "game"})
        for (const auto& e : fs::recursive_directory_iterator(repo_path(base))) {
            std::string rel = fs::relative(e.path(), repo_path(base)).generic_string();
            if (e.path().extension() != ".c" || rel.rfind("tests/", 0) == 0) continue;   // (the checks' own programs)
            if (std::string(base) == "game") rel = "game/" + rel;
            const std::string text = std::regex_replace(read_file(e.path().string()), comments, "");
            for (std::sregex_iterator m(text.begin(), text.end(), call), end; m != end; ++m) {
                const size_t at = m->position();
                const std::string c = m->str(), prefix = text.substr(text.rfind('\n', at) + 1, at - text.rfind('\n', at) - 1);
                if (std::regex_search(prefix, decl)) continue;
                seen[rel].push_back(c);
                const bool exempt = rel == "hos_thread.c" || rel == "posix/win32_posix.c" || rel == "posix/darwin_fault.c" ||
                    c == "TerminateProcess(GetCurrentProcess(), STOP_TIMEOUT_EXIT);" ||
                    c == "TerminateProcess(GetCurrentProcess(), SBXW_PROBE_EXIT);" ||
                    c == "TerminateProcess(GetCurrentProcess(), SBXW_NEED_EXIT);" ||
                    (c.rfind("TerminateProcess(", 0) == 0 && c.rfind("TerminateProcess(GetCurrentProcess(),", 0) != 0);
                const bool closes = rel == "control.c" || rel == "hos_close.c" || rel == "windows_stop.c";
                CAPTURE(rel);
                CAPTURE(c);
                if (!exempt)
                    CHECK(src_has(text.substr(at > 180 ? at - 180 : 0, std::min<size_t>(at, 180)),
                                  closes ? "hos_close_finish();" : "hos_crash_clean_end();"));
            }
        }
    CHECK(seen == expected);
}

#ifndef _WIN32
static std::string run_out(const std::string& cmd) {
    std::string out;
    FILE* p = popen(cmd.c_str(), "r");
    REQUIRE(p);
    char buf[4096];
    for (size_t n; (n = fread(buf, 1, sizeof buf, p)) > 0;) out.append(buf, n);
    CHECK(pclose(p) == 0);
    return out;
}
static std::string self_exe, example;
struct Run {
    std::string head, record, err;
    std::map<std::string, std::vector<std::string>> v;
    std::string one(const std::string& k) const {
        auto it = v.find(k);
        CAPTURE(k);
        REQUIRE((it != v.end() && it->second.size() == 1));
        return it->second[0];
    }
};
static Run run(const TempDir& tmp, const std::string& mode, const std::string& copy = "") {
    const std::string game = tmp / (mode + "-" + copy), err = game + ".err";
    std::filesystem::create_directories(game + "/logs");
    Run r;
    const std::string out = run_out("USER=private-user \"" + example + "\" \"" + self_exe + "\" " + mode + " \"" + game + "\" " +
                                    copy + " 2>\"" + err + "\"");
    r.err = read_file(err);
    const size_t at = out.find("record: ");
    r.head = out.substr(0, at);
    if (at != std::string::npos) r.record = out.substr(at);
    std::istringstream lines(r.record);
    std::string line;
    for (int i = 0; std::getline(lines, line); i++) {
        if (i < 2) continue;
        CAPTURE(line);
        CHECK(std::regex_match(line, std::regex("[a-z_]+: [^\\r\\n]*")));
        const size_t c = line.find(": ");
        r.v[line.substr(0, c)].push_back(line.substr(c + 2));
    }
    return r;
}
static std::string line2(const std::string& record) {
    std::istringstream s(record);
    std::string l;
    std::getline(s, l), std::getline(s, l);
    return l;
}
static std::string run_id(const std::string& err) {
    std::smatch m;
    return std::regex_search(err, m, std::regex("run_id: ([0-9a-f]{32})")) ? m[1].str() : "";
}

TEST_CASE("the builder reads the game's crash record") {
    TempDir tmp;
    // (every run at once, each in a folder of its own: they wait on processes, not on the CPU)
    std::map<std::string, std::future<Run>> runs;
    for (const char* mode : {"return", "clean-code", "killed", "quit", "bad-pointers", "private"})
        runs[mode] = std::async(std::launch::async, [&tmp, mode] { return run(tmp, mode); });
    for (const char* mode : {"segv", "fatal"})
        for (const char* copy : {"", "copy"})
            runs[std::string(mode) + "/" + copy] = std::async(std::launch::async, [&tmp, mode, copy] { return run(tmp, mode, copy); });
    std::map<std::string, Run> ran;
    for (auto& [k, f] : runs) ran[k] = f.get();
    for (const char* mode : {"return", "clean-code"}) {
        const Run& r = ran[mode];
        CHECK((r.record.empty() && src_has(r.head, "shown: no")));   // (a clean end leaves no record)
    }
    Run r = ran["killed"];
    CHECK((src_has(r.head, "exit: signal") && src_has(r.head, "shown: yes")));
    CHECK(line2(r.record) == "Longshot unclean record 1");
    CHECK(r.one("run_id") == run_id(r.err));
    CHECK(r.one("version") == "fixture-v1-g1234");
    CHECK(r.one("crash_handler") == "not observed");
    r = ran["quit"];
    CHECK((src_has(r.head, "shown: no") && r.one("quit_asked") == "yes"));   // (a kill after a quit is no crash)
    for (const char* mode : {"segv", "fatal"})
        for (const char* copy : {"", "copy"}) {
            CAPTURE(mode);
            CAPTURE(copy);
            r = ran[std::string(mode) + "/" + copy];
            CHECK(line2(r.record) == "Longshot crash record 1");
            CHECK(src_has(r.head, "shown: yes"));
            CHECK(r.one("run_id") == run_id(r.err));
            CHECK(r.one("version") == "fixture-v1-g1234");
            CHECK(r.one("thread") == "fixture-thread");
            CHECK(std::regex_match(r.one("module_offset"), std::regex(std::filesystem::path(self_exe).filename().string() + "\\+0x[0-9a-f]+")));
            CHECK(r.one("stack_source").rfind(*copy ? "the game's own copy" : "read by the builder", 0) == 0);
            CHECK(r.v["host_backtrace"].size() >= 2);
            REQUIRE(r.v["guest_register"].size() >= 32);
            CHECK((src_has(r.v["guest_register"][0], "x0=0x1000") && src_has(r.v["guest_register"][31], "x31=0x80")));
            REQUIRE(r.v["guest_backtrace"].size() >= 2);
            CHECK((r.v["guest_backtrace"][0] == "0x80005678" && r.v["guest_backtrace"][1] == "0x80001234"));
            CHECK(r.one("record_complete") == "yes");
            if (std::string(mode) == "segv") {
                CHECK((src_has(r.head, "exit: signal") && r.one("signal") == "11" && r.one("signal_code") == "1"));
                CHECK((r.one("reason") == "fatal signal" && r.one("fault_address_class") == "other"));
                CHECK(src_has(r.err, "CRASH: went on after the builder's read"));
            } else {
                CHECK((src_has(r.head, "exit: 3") && r.one("reason") == "hos_fatal"));
                CHECK(src_has(r.err, "FATAL: went on (1 0)"));   // (the first fault wins; the second writes nothing)
            }
        }
    r = ran["bad-pointers"];
    CHECK((r.one("thread") == "unknown" && !r.v.count("guest_register")));
    r = ran["private"];
    CHECK(r.one("thread") == "redacted");
    const char* home = std::getenv("HOME");
    CHECK((!src_has(r.record, "private-user") && !src_has(r.record, home ? home : "/home/")));
}
#endif

int main(int argc, char** argv) {
    if (argc >= 2 && argv[1][0] != '-') return child_main(argc, argv);   // (the builder's example runs this binary)
#ifndef _WIN32
    self_exe = std::filesystem::absolute(argv[0]).string();
    if (const char* e = std::getenv("LONGSHOT_RECORD_CHILD")) example = e;   // (built already, as CI hands it)
    else {
        if (run_command("cd \"" + repo_path("builder") + "\" && cargo build -q -p crash --example record_child") != 0) return 1;
        const char* t = std::getenv("CARGO_TARGET_DIR");
        example = ((t ? std::filesystem::path(repo_path("builder")) / t : std::filesystem::path(repo_path("target"))) /
                   "debug/examples/record_child").string();
    }
#endif
    doctest::Context ctx(argc, argv);
    return ctx.run();
}
