// A C++ exception that leaves the renderer (#1280, #947, #1291): nothing above longshot_vk.dll catches one, and the game
// ended with 0x20474343 saying nothing. The real headers (cxx_escape.h, renderer_guard.h) and MkwVkRenderer's table behind
// guard_renderer, each case in a process of its own: its exit code and what the game says. And by text: every member
// guarded, mkwvk_init and the replay's threads too, the texture helpers through fork_join, no catch (...).
#include "self_run.h"
#include "std_all.h"
#include <sstream>
#include <climits>
#include <new>
#include <stdexcept>
#include <system_error>
#if defined(__GLIBC__) || __has_include(<gnu/libc-version.h>)
#include <pthread.h>
#define HAVE_DEFAULT_STACK 1   // (pthread_setattr_default_np: a thread that cannot be started, on demand)
#endif
#ifndef _Static_assert   // (gpu/render/rx_nvn.h is C: clang, the build's compiler, takes its asserts in C++ too; g++ does not)
#define _Static_assert static_assert
#endif
#include "gpu/vk/renderer_guard.h"
using namespace mkwvk;
static void fail(const char* why) {
    std::printf("FAIL %s\n", why);
    std::fflush(stdout);
    std::_Exit(1);
}
#define EXPECT(x) \
    do { \
        if (!(x)) fail(#x); \
    } while (0)
static std::atomic<int> logs{0};
static void hook_log(const char* line) {
    logs++;
    std::printf("LOG %s\n", line);
    std::fflush(stdout);
}
[[noreturn]] static void hook_oom(const char* what) {
    std::printf("OOM %s\n", what);
    std::fflush(stdout);
    std::_Exit(4);
}
[[noreturn]] static void hook_fatal(const char* why) {
    std::printf("FATAL %s\n", why);
    std::fflush(stdout);
    std::_Exit(3);
}
[[noreturn]] static void wait_for_the_thread() {   // (a thread's escape ends the process; this one waits for it)
    std::this_thread::sleep_for(std::chrono::seconds(20));
    fail("the thread's exception did not stop the process");
    std::_Exit(1);
}

// (the table's functions as the renderer gives them: each does what the case asks)
static int option_calls = 0;
// (guest_imported: an int-returning member the guard wraps, taking its lo as the case's number; #2434 f took option)
static int option(uint64_t id, uint64_t) {
    option_calls++;
    if (id == 1) throw std::bad_alloc();
    if (id == 2) {
        std::vector<int> v;
        v.reserve(SIZE_MAX / 2);   // (a size past any PC's: std::length_error)
    }
    if (id == 3) return std::vector<int>{1, 2, 3}.at(7);
    if (id == 4) throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "thread constructor failed");
    if (id == 5) throw std::system_error(std::make_error_code(std::errc::permission_denied), "a lock");
    return (int)id * 3;
}
static void submit(const uint64_t* handles, int n) {
    if (n == 99) throw std::bad_alloc();
    if (n == 98) throw std::bad_array_new_length();
    (void)handles;
}
#ifdef HAVE_DEFAULT_STACK
static void no_threads() {   // (every thread from here asks for a stack no PC has: pthread_create says EAGAIN, as at the commit limit)
    pthread_attr_t a;
    pthread_attr_init(&a);
    EXPECT(pthread_attr_setstacksize(&a, (size_t)1 << 47) == 0);   // (128 TB: past the address space)
    EXPECT(pthread_setattr_default_np(&a) == 0);
    pthread_attr_destroy(&a);
    bool refused = false;
    try {
        std::thread([] {}).join();
    } catch (const std::system_error&) {
        refused = true;
    }
    if (!refused) {   // (this system gave it anyway: nothing to see here)
        std::printf("SKIP no thread is refused here\n");
        std::exit(0);
    }
}
#endif
static int run_case(const char* name) {
    const std::string c = name;
    cxx_escape::g_hooks = {hook_log, hook_oom, hook_fatal};
    MkwVkRenderer t{};
    t.guest_imported = option;
    t.nvn_submit = submit;
    guard_renderer(t);
    if (c == "pass") {   // (a call that throws nothing: its arguments and result through, nothing said; a null left null)
        EXPECT(t.guest_imported != option && t.nvn_submit != submit);
        EXPECT(t.guest_imported(7, 0) == 21 && option_calls == 1);
        const uint64_t h[2] = {1, 2};
        t.nvn_submit(h, 2);
        EXPECT(!t.nvn_present && !t.start && !t.nvn_present_trial);
        guard_renderer(t);   // (again: not wrapped twice)
        EXPECT(t.guest_imported(8, 0) == 24 && option_calls == 2);
        EXPECT(logs == 0);
        std::printf("PASS\n");
        return 0;
    }
    if (c == "entry-bad-alloc") t.guest_imported(1, 0);
    if (c == "entry-length") t.guest_imported(2, 0);
    if (c == "entry-range") t.guest_imported(3, 0);
    if (c == "entry-system-memory") t.guest_imported(4, 0);
    if (c == "entry-system-other") t.guest_imported(5, 0);
    if (c == "entry-submit") {
        const uint64_t h[1] = {1};
        t.nvn_submit(h, 99);
    }
    if (c == "entry-array-length") t.nvn_submit(nullptr, 98);
    if (c == "thread") {   // (the replay thread's body: its exception said and stopped on, from that thread)
        cxx_escape::spawn_needed("replay", [] { (void)std::vector<int>{1}.at(4); });
        wait_for_the_thread();
    }
    if (c == "thread-memory") {
        cxx_escape::spawn_needed("presenter", [](int n) { if (n == 3) throw std::bad_alloc(); }, 3);
        wait_for_the_thread();
    }
    if (c == "fork-join") {   // (every part made once, the helpers' starts run on them)
        std::atomic<int> parts[6] = {};
        static std::atomic<int> starts{0};
        cxx_escape::fork_join("texture gather", 6, [&](unsigned i) { parts[i]++; }, [] { starts++; });
        for (auto& p : parts) EXPECT(p == 1);
        EXPECT(starts == 5);
        cxx_escape::fork_join("texture gather", 1, [&](unsigned i) { parts[i]++; });
        EXPECT(parts[0] == 2);
        std::printf("PASS\n");
        return 0;
    }
    if (c == "fork-join-throws") {   // (a helper's exception: said and stopped on)
        cxx_escape::fork_join("texture unswizzle", 4, [](unsigned i) {
            if (i == 2) throw std::out_of_range("part 2");
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        });
        fail("fork_join returned after a helper threw");
    }
    if (c == "fork-join-caller-throws") {   // (part(0)'s exception comes out once the helpers are joined, as it would have)
        std::atomic<int> done{0};
        try {
            cxx_escape::fork_join("texture check", 4, [&](unsigned i) {
                if (i == 0) throw std::runtime_error("part 0");
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                done++;
            });
        } catch (const std::runtime_error& e) {
            EXPECT(!std::strcmp(e.what(), "part 0"));
            EXPECT(done == 3);
            std::printf("PASS\n");
            return 0;
        }
        fail("part(0)'s exception did not come out");
    }
#ifdef HAVE_DEFAULT_STACK
    if (c == "fork-join-no-threads") {   // (no helper can be started: the caller makes every part, said once in the log)
        no_threads();
        std::atomic<int> parts[4] = {};
        cxx_escape::fork_join("texture gather", 4, [&](unsigned i) { parts[i]++; });
        for (auto& p : parts) EXPECT(p == 1);
        EXPECT(logs == 1);
        std::printf("PASS\n");
        return 0;
    }
    if (c == "spawn-no-threads") {   // (spawn: false and said; spawn_needed: out of memory)
        no_threads();
        EXPECT(!cxx_escape::spawn("upscaler probe", [] {}));
        EXPECT(logs == 1);
        cxx_escape::spawn_needed("replay", [] {});
        fail("spawn_needed returned without its thread");
    }
#else
    if (c == "fork-join-no-threads" || c == "spawn-no-threads") {
        std::printf("SKIP no pthread_setattr_default_np here\n");
        return 0;
    }
#endif
    fail(("the case came back: " + c).c_str());
    return 1;
}

TEST_CASE("a C++ exception out of the renderer is said and stops the game, as out of memory or a FATAL line") {
    struct Case { const char* name; int code; std::vector<std::string> want; };
    const Case cases[] = {
        {"pass", 0, {"PASS"}},
        {"entry-bad-alloc", 4, {"LOG vk: a C++ exception came out of guest_imported: std::bad_alloc: ", "OOM the renderer's C++ allocations (std::bad_alloc out of guest_imported)"}},
        {"entry-submit", 4, {"OOM the renderer's C++ allocations (std::bad_alloc out of nvn_submit)"}},
        {"entry-length", 3, {"LOG vk: a C++ exception came out of guest_imported: std::length_error: ", "FATAL std::length_error came out of guest_imported: ", "(a size past any PC's memory: one gone wrong)"}},
        {"entry-array-length", 3, {"FATAL std::bad_array_new_length came out of nvn_submit: "}},
        {"entry-range", 3, {"FATAL std::out_of_range came out of guest_imported: "}},
        {"entry-system-memory", 4, {"OOM the renderer's C++ allocations (std::system_error out of guest_imported)"}},
        {"entry-system-other", 3, {"FATAL std::system_error came out of guest_imported: a lock"}},
        {"thread", 3, {"LOG vk: a C++ exception came out of replay: std::out_of_range: ", "FATAL std::out_of_range came out of replay"}},
        {"thread-memory", 4, {"OOM the renderer's C++ allocations (std::bad_alloc out of presenter)"}},
        {"fork-join", 0, {"PASS"}},
        {"fork-join-throws", 3, {"FATAL std::out_of_range came out of texture unswizzle: part 2"}},
        {"fork-join-caller-throws", 0, {"PASS"}},
        {"fork-join-no-threads", 0, {"LOG vk: the texture gather thread could not be started (", "PASS"}},
        {"spawn-no-threads", 4, {"LOG vk: the upscaler probe thread could not be started (", "LOG vk: the replay thread could not", "OOM the renderer's threads (the replay thread)"}},
    };
    for (const Case& k : cases) {
        CAPTURE(k.name);
        const SelfRun r = run_self(k.name);
        CAPTURE(r.out);
        if (r.status == 0 && r.out.find("SKIP ") != std::string::npos) continue;   // (a case this system cannot make)
        CHECK(r.status == k.code);
        CHECK(r.out.find("FAIL") == std::string::npos);
        for (const std::string& w : k.want) {
            CAPTURE(w);
            CHECK(r.out.find(w) != std::string::npos);
        }
    }
}
#include "source_text.h"
#include <regex>

TEST_CASE("every renderer function, mkwvk_init and the replay's threads are guarded; no catch (...)") {
    // (the function members of MkwVkRenderer, in vk_api.h's order: the first (*name) of each statement)
    const std::string api = read_repo_file("gpu/vk/vk_api.h");
    const size_t b0 = src_at(api, "typedef struct MkwVkRenderer {");
    std::string body = api.substr(b0, src_at(api, "} MkwVkRenderer;") - b0);
    body = std::regex_replace(body, std::regex("/\\*[\\s\\S]*?\\*/"), "");
    body = std::regex_replace(body, std::regex("//[^\\n]*"), "");
    std::vector<std::string> members;
    std::stringstream statements(body);
    const std::regex member("\\(\\s*\\*\\s*(\\w+)\\s*\\)\\s*\\(");
    for (std::string st; std::getline(statements, st, ';');) {
        std::smatch m;
        if (std::regex_search(st, m, member)) members.push_back(m[1]);
    }
    CHECK(members.size() >= 30u);
    const std::string guard = read_repo_file("gpu/vk/renderer_guard.h");
    std::vector<std::string> guarded;
    std::stringstream glines(guard);
    const std::regex g("^\\s*MKWVK_GUARD\\((\\w+)\\);");
    for (std::string l; std::getline(glines, l);) {
        std::smatch m;
        if (std::regex_search(l, m, g)) guarded.push_back(m[1]);
    }
    for (const auto& m : members) {
        CAPTURE(m);
        CHECK(std::find(guarded.begin(), guarded.end(), m) != guarded.end());
    }
    for (const auto& m : guarded) {
        CAPTURE(m);
        CHECK(std::find(members.begin(), members.end(), m) != members.end());
    }
    const std::string main_src = read_repo_file("gpu/vk/vk_main.cpp");
    CHECK(std::regex_search(src_block(main_src, "const MkwVkRenderer* mkwvk_init(const MkwVkHost* h) {"),
                            std::regex("try \\{\\s*return init_body\\(h\\);\\s*\\} catch \\(const std::exception& e\\) \\{\\s*"
                                       "mkwvk::cxx_escape::escaped\\(\"mkwvk_init\", e\\);")));
    const std::string init = src_block(main_src, "static const MkwVkRenderer* init_body(const MkwVkHost* h) {");
    for (const char* needle : {"cxx_escape::g_hooks.log =", "cxx_escape::g_hooks.out_of_memory =", "cxx_escape::g_hooks.fatal = fatal_end;",
                               "guard_renderer(table);"}) {
        CAPTURE(needle);
        CHECK(src_has(init, needle));
    }
    CHECK_MESSAGE(src_at(init, "host = &host_storage;") < src_at(init, "cxx_escape::g_hooks.out_of_memory ="), "the hooks set before the host is kept");
    CHECK_MESSAGE(src_at(init, "fill_replay_table(table);") < src_at(init, "guard_renderer(table);"), "the table guarded before it is filled");
    CHECK(src_has(init.substr(src_at(init, "cxx_escape::g_hooks.out_of_memory =")), "host->out_of_memory(what)"));
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp");
    CHECK(src_has(replay, "void fatal_end(const char* why) { replay_fatal(why); }"));
    const std::string fatal = src_block(replay, "[[noreturn]] void replay_fatal(const char* why) {");
    CHECK(src_has(fatal, "logf(\"vk: FATAL: %s\", why);"));
    CHECK(src_has(fatal, "std::_Exit(3);"));
    for (auto [name, fn] : std::vector<std::pair<std::string, std::string>>{{"presenter", "presenter_loop"}, {"replay", "replay_thread_main"},
                                                                          {"order", "sync_watch"}}) {
        CAPTURE(name);
        CHECK(src_has(replay, "::mkwvk::cxx_escape::spawn_needed(\"" + name + "\", " + fn + ");"));
        CHECK(!src_has(replay, "std::thread(" + fn + ")"));
    }
    const std::string texture = read_repo_file("gpu/vk/vk_texture.cpp");
    CHECK_MESSAGE(!std::regex_search(texture, std::regex("\\.emplace_back\\(\\[&part")), "a helper thread started outside fork_join");
    CHECK_MESSAGE(src_count(texture, "::mkwvk::cxx_escape::fork_join(") == 4, "the gather, the kinds check, the check, the unswizzle");
    const std::string escape = std::regex_replace(read_repo_file("gpu/vk/cxx_escape.h"), std::regex("//[^\\n]*"), "");
    CHECK_MESSAGE(!std::regex_search(escape, std::regex("catch\\s*\\(\\s*\\.\\.\\.\\s*\\)")),
                  "a catch (...) would take a foreign exception from the host's crash record");
}
LS_SELF_MAIN(run_case)
