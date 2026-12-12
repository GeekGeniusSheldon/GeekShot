// HOS_NATIVE_SYNC_FAST's routing (host/nn_os_sync_native.h) names exactly the nn::os functions of the five kinds whose
// objects live in game/crates/hos-sync: mutexes, condition variables, events, semaphores and reader/writer locks.
//
// With the switch on, each kind's objects are on one side for the whole run. A function of one of those kinds left out
// of the list would run host/nn_os_sync.c's own object beside the native one of the same address: a SignalEvent overload
// added there without its line would signal an event no native waiter sleeps on. A line for a function of another kind
// (a queue, a timer, a multi-wait holder) would do the reverse. So, read from the source:
//
// - every HLE in nn_os_sync.c that touches one of the five kinds (by its body: the kind, event_init, sema_init; a
//   Finalize by the type it takes) has its NAT_<sym> line and its NAT(<sym>) function, and no other has;
// - the seven functions other host files call for those kinds (hos.h) are renamed and defined over both ways;
// - the form an unrouted function takes (HLE_C) is hos.h's HLE, word for word;
// - WaitAny is one loop for both ways (wait_any, unrouted): it reads the switch once and its holder_ready polls an event
//   or a semaphore on the side that has it; the native side has no loop, lock or sleep of WaitAny's own;
// - a diagnostic keeps nn_os_sync.c's objects only when it is on by the rule its own code reads it with: one read with
//   env_on there is read with env_on for the switch (HOS_WAKE_LAT=0 or HOS_WAIT_LOG=off is off, and takes nothing
//   away), HOS_MUTEX_WATCH by watch_mutex's own address, and no rule is "set to anything";
// - LockMutex and UnlockMutex hand HOS_MUTEX_GUEST_ID's mode (0, 1 or 2) to the native lookup with the guest word and
//   the number read in it, and the word is stored and its page marked from the lookup's own call
//   (hos_sync_native_store_word), not after the lock: every access to the guest word is the C's, and the crate makes no
//   atomic over memory it is handed (no from_ptr): the renderer's capture copies guest pages as plain bytes meanwhile.
//
// native_sync_bridge (Windows) runs the bridge itself, with the crate linked.
#include "check.h"

#include <algorithm>
#include <filesystem>
#include <regex>
#include <set>
#include <vector>

namespace {
const char* const NATIVE_TYPES[] = {"MutexType", "ConditionVariableType", "EventType", "LightEventType", "SystemEventType",
                                    "SemaphoreType", "LightSemaphoreType", "ReaderWriterLockType"};
const char* const SHARED[] = {"hos_guest_mutex_lock", "hos_guest_mutex_unlock", "hos_event_signal", "hos_event_init",
                              "hos_system_event_init", "hos_system_event_signal", "hos_system_event_clear"};

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

size_t count(const std::string& text, const std::string& part) {
    size_t n = 0;
    for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) n++;
    return n;
}

size_t index(const std::string& text, const std::string& part, size_t from = 0) {
    const size_t at = text.find(part, from);
    REQUIRE_MESSAGE(at != std::string::npos, "not found: ", part);
    return at;
}

// The braces' block that opens at or after start, through its closing brace
std::string block(const std::string& text, size_t start) {
    size_t end = index(text, "{", start) + 1;
    for (int depth = 1; depth; end++) depth += (text[end] == '{') - (text[end] == '}');
    return text.substr(start, end - start);
}

std::vector<std::pair<size_t, std::string>> lines(const std::string& text) {   // (each line's start and text)
    std::vector<std::pair<size_t, std::string>> out;
    for (size_t at = 0; at <= text.size();) {
        size_t nl = text.find('\n', at);
        if (nl == std::string::npos) nl = text.size();
        out.push_back({at, text.substr(at, nl - at)});
        at = nl + 1;
    }
    return out;
}

std::string strip(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

// A #define's lines after its first, without the continuation marks and the indentation
std::vector<std::string> macro(const std::string& text, const std::string& head) {
    const auto ls = lines(text.substr(index(text, head)));
    std::vector<std::string> body;
    for (size_t i = 1; i < ls.size(); i++) {
        std::string l = ls[i].second;
        const bool more = !l.empty() && l.back() == '\\';
        while (!l.empty() && l.back() == '\\') l.pop_back();
        body.push_back(strip(l));
        if (!more) break;
    }
    return body;
}

std::string no_comments(const std::string& text) {
    std::string out;
    for (size_t at = 0; at < text.size();) {
        const size_t open = text.find("/*", at);
        if (open == std::string::npos) { out += text.substr(at); break; }
        out += text.substr(at, open - at) + " ";
        const size_t close = text.find("*/", open + 2);
        at = close == std::string::npos ? text.size() : close + 2;
    }
    return out;
}

// Whether the HLE function sym, with that body, is one of the five kinds'
bool native(const std::string& sym, const std::string& body) {
    static const std::regex kind(R"(\bK_(MUTEX|COND|EVENT|SEMA|RWLOCK)\b|\b(event_init|sema_init)\()");
    if (std::regex_search(body, kind)) return true;
    if (std::regex_search(body, std::regex(R"(\bdrop\(ARG\(0\)\))"))) {
        if (has(sym, "SystemEventD2")) return true;
        for (const char* t : NATIVE_TYPES)
            if (std::regex_search(sym, std::regex(std::string(R"(\d+)") + t + "E$"))) return true;
    }
    return false;
}

// WaitAny's loop is nn_os_sync.c's alone, and picks the side its events and semaphores are polled on
std::vector<std::string> one_wait_any(const std::string& src, const std::string& hle) {
    std::vector<std::string> bad;
    const std::string loop = block(src, index(src, "static uint64_t wait_any(uint64_t multiwait, int64_t timeout_ns) {"));
    const std::string ready = block(src, index(src, "static int holder_ready(Obj *h, int native) {"));
    if (!has(loop, "const int native = native_sync();") || index(loop, "native_sync()") > index(loop, "AcquireSRWLockExclusive(&mw_lock)"))
        bad.push_back("wait_any does not read the switch once, before it takes mw_lock");
    if (!has(loop, "holder_ready(mw->links[i], native)")) bad.push_back("wait_any's scan does not pass the switch to holder_ready");
    for (auto [kind, poll] : {std::pair<std::string, std::string>{"H_EVENT", "hos_sync_event_peek(h->event)"},
                              {"H_SEMA", "hos_sync_sema_ready(h->event)"}}) {
        const std::string c = ready.substr(index(ready, "case " + kind + ":"));
        if (!has(c.substr(0, index(c, "case ", 5)), poll))
            bad.push_back("holder_ready's " + kind + " does not poll the native object when the switch is on");
    }
    const std::string code = no_comments(hle);
    for (const char* word : {"mw_lock", "mw_cv", "hos_cv_sleep", "wait_any", "holder_ready"})
        if (std::regex_search(code, std::regex(std::string(R"(\b)") + word + R"(\b)")))
            bad.push_back(std::string("nn_os_sync_native_hle.h uses ") + word + ": WaitAny's loop is nn_os_sync.c's, one for both ways");
    return bad;
}

std::set<std::string> hos_names(const std::string& text) {
    std::set<std::string> out;
    static const std::regex name(R"rx("(HOS_\w+)")rx");
    for (std::sregex_iterator m(text.begin(), text.end(), name), e; m != e; ++m) out.insert((*m)[1].str());
    return out;
}

// Each diagnostic that keeps nn_os_sync.c's objects is read for the switch by its own code's rule
std::vector<std::string> diagnostics(const std::string& src, const std::string& top) {
    std::vector<std::string> bad;
    const std::string kept = block(top, index(top, "static const char *native_sync_kept_for(void) {"));
    const std::string first = block(top, index(top, "int native_sync_first(void) {"));
    const std::set<std::string> names = hos_names(kept);
    const std::set<std::string> want = {"HOS_MUTEX_WATCH", "HOS_MUTEX_TRACE", "HOS_WAIT_LOG", "HOS_LONG_WAITS", "HOS_WAIT_WHO",
                                        "HOS_PROFILE_GATE", "HOS_WAKE_LAT"};
    if (names != want) bad.push_back("native_sync_kept_for does not name the seven diagnostics");
    std::smatch fm;
    const std::set<std::string> flags =
        std::regex_search(kept, fm, std::regex(R"(flags\[\] = \{([^}]*)\})")) ? hos_names(fm[1].str()) : std::set<std::string>{};
    for (const auto& name : names) {
        if (has(src, "env_on(\"" + name + "\")")) {
            if (!flags.count(name) || has(kept, "getenv(\"" + name + "\")"))
                bad.push_back(name + " is read with env_on in nn_os_sync.c and not for the switch: =0 would take the switch away");
        } else if (flags.count(name) || !has(src, "getenv(\"" + name + "\")")) {
            bad.push_back(name + " is not read with env_on in nn_os_sync.c: the switch must use that code's own rule");
        }
    }
    if (has(kept, "getenv(\"HOS_MUTEX_WATCH\")") || !has(kept, "watch_mutex()"))
        bad.push_back("HOS_MUTEX_WATCH keeps the objects by watch_mutex's own address, 0 off");
    if (!has(first, "native_sync_kept_for()") || has(first, "getenv("))
        bad.push_back("native_sync_first decides by native_sync_kept_for alone, with no rule of its own");
    return bad;
}

// The guest word's mode and number reach the native lookup, and the word is read, stored and marked in C alone
std::vector<std::string> mutex_word(const std::string& hle) {
    std::vector<std::string> bad;
    for (const char* call : {"hos_sync_mutex_lock(key, word, word ? __atomic_load_n(word, __ATOMIC_RELAXED) : 0, mode, nat_self(), lr)",
                             "hos_sync_mutex_unlock(key, word, word ? __atomic_load_n(word, __ATOMIC_RELAXED) : 0, mode, nat_self())"})
        if (!has(hle, call)) bad.push_back(std::string("nn_os_sync_native_hle.h does not make the call ") + call);
    if (count(hle, "uint32_t *const word = nat_mutex_word(key, mode);") != 2)
        bad.push_back("LockMutex's and UnlockMutex's native side take the guest word from nat_mutex_word, once each");
    if (count(hle, "const int mode = mutex_guest_id();") != 2 || count(hle, "mutex_guest_id()") != 2)
        bad.push_back("LockMutex's and UnlockMutex's native side read HOS_MUTEX_GUEST_ID's mode once each, as a mode (not on or off)");
    const std::string store =
        "void hos_sync_native_store_word(uint32_t *word, uint32_t id) {\n    __atomic_store_n(word, id, __ATOMIC_RELAXED);\n"
        "    HOS_WRITTEN(word, 4);\n}";
    if (!has(hle, store) || count(hle, "HOS_WRITTEN(") != 1 || count(hle, "__atomic_store_n(") != 1)
        bad.push_back("the guest word is stored and its page marked in hos_sync_native_store_word alone (the store, then the "
                      "mark), which the lookup calls before the lock waits");
    for (const auto& f : std::filesystem::directory_iterator(repo_path("game/crates/hos-sync/src")))
        if (f.path().extension() == ".rs" && has(read_repo_file("game/crates/hos-sync/src/" + f.path().filename().string()), "from_ptr"))
            bad.push_back(f.path().filename().string() + " makes an atomic over memory it was handed (from_ptr): the guest word "
                          "is read and written by nn_os_sync_native_hle.h alone");
    return bad;
}
}  // namespace

TEST_CASE("HOS_NATIVE_SYNC_FAST routes exactly the five native kinds' functions") {
    const std::string src = read_repo_file("host/nn_os_sync.c"), top = read_repo_file("host/nn_os_sync_native.h"),
                      hle = read_repo_file("host/nn_os_sync_native_hle.h");
    std::vector<std::string> bad;
    std::set<std::string> want, routed, made;
    static const std::regex hle_line(R"(HLE\((\w+)\).*)"), nat_line(R"(#define NAT_(\w+) ~,)"), made_line(R"(NAT\((\w+)\) \{.*)");
    std::smatch m;
    for (const auto& [at, l] : lines(src))
        if (std::regex_match(l, m, hle_line) && native(m[1].str(), block(src, at))) want.insert(m[1].str());
    for (const auto& [at, l] : lines(top))
        if (std::regex_match(l, m, nat_line)) routed.insert(m[1].str());
    for (const auto& [at, l] : lines(hle))
        if (std::regex_match(l, m, made_line)) made.insert(m[1].str());
    for (const auto& s : want)
        if (!routed.count(s)) bad.push_back(s + " is one of the five kinds' and has no NAT_ line in nn_os_sync_native.h");
    for (const auto& s : routed)
        if (!want.count(s)) bad.push_back("nn_os_sync_native.h routes " + s + ", which is no function of the five kinds in nn_os_sync.c");
    for (const auto& s : routed)
        if (!made.count(s)) bad.push_back(s + ": a NAT_ line and a NAT() function go together");
    for (const auto& s : made)
        if (!routed.count(s)) bad.push_back(s + ": a NAT_ line and a NAT() function go together");
    if (want.size() < 58)
        bad.push_back("only " + std::to_string(want.size()) + " functions of the five kinds found in nn_os_sync.c: this check no longer reads it");
    for (const std::string name : SHARED) {
        bool defined = false;
        for (const auto& [at, l] : lines(src)) defined = defined || l.rfind("int " + name + "(", 0) == 0 || l.rfind("void " + name + "(", 0) == 0;
        if (!defined) bad.push_back("nn_os_sync.c no longer defines " + name);
        if (!has(top, "#define " + name + " c_" + name + "\n") || !has(hle, "#undef " + name + "\n"))
            bad.push_back(name + " is not renamed for nn_os_sync.c's own definition and put back after it");
        if (!std::regex_search(hle, std::regex("(^|\\n)(int|void) " + name + R"(\([^)]*\) \{\n    (return |if \()native_sync\(\))")))
            bad.push_back("nn_os_sync_native_hle.h does not define " + name + " over both ways");
    }
    if (count(src, "#include \"nn_os_sync_native.h\"") != 1 || index(src, "#include \"nn_os_sync_native.h\"") > index(src, "\nHLE("))
        bad.push_back("nn_os_sync.c includes nn_os_sync_native.h once, before its first HLE");
    const std::string tail = "/* (longshot, HOS_NATIVE_SYNC_FAST: the routed functions' other side) */";
    const std::string trimmed = src.substr(0, src.find_last_not_of(" \t\r\n") + 1);
    if (trimmed.size() < tail.size() || trimmed.compare(trimmed.size() - tail.size(), tail.size(), tail) != 0)
        bad.push_back("nn_os_sync.c ends with its include of nn_os_sync_native_hle.h");
    if (macro(read_repo_file("host/hos.h"), "#define HLE(sym)") != macro(top, "#define HLE_C(sym)"))
        bad.push_back("nn_os_sync_native.h's HLE_C is no longer host/hos.h's HLE: an unrouted function must be as hos.h makes it");
    for (const auto& b : one_wait_any(src, hle)) bad.push_back(b);
    for (const auto& b : diagnostics(src, top)) bad.push_back(b);
    for (const auto& b : mutex_word(hle)) bad.push_back(b);
    CHECK(bad == std::vector<std::string>{});
    MESSAGE(routed.size(), " nn::os functions of the five kinds routed");
}
