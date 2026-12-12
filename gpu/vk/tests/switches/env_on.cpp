// One rule for on/off switches: env_on (gpu/vk/compat/longshot_env.h), the same in C and C++. Unset, empty, 0, false, off
// and no (any case, spaces around them not counted) are off; anything else is on. env_on_or's default counts only when
// unset; env_int reads a number with a default. And no game switch in host/, gpu/ or game/ is read the old way
// (getenv(name) != NULL: set to 0 it was on), nor an on/off switch of host/ or game/ with atoi.
#include "check.h"
#include "longshot_env.h"

#include "std_all.h"
#include <cctype>
#include <filesystem>
#include <regex>

extern "C" int env_on_as_c(const char* name);
extern "C" int env_on_or_as_c(const char* name, int def);
extern "C" long env_int_as_c(const char* name, long def);

namespace {
struct Case { const char* value; int want; };
const Case kCases[] = {{nullptr, 0}, {"", 0}, {"0", 0}, {" 0 ", 0}, {"false", 0}, {"FALSE", 0}, {"Off", 0}, {"no", 0},
                       {"1", 1}, {"2", 1}, {"yes", 1}, {"on", 1}, {"true", 1}, {"00", 1}, {"2c56dc1006942f74", 1},
                       {"dir/x", 1}};
// (the old check's "0\r\n" case was never run: it could not pass through a command line)

struct Lang {
    const char* name;
    int (*on)(const char*);
    int (*on_or)(const char*, int);
    long (*number)(const char*, long);
};
int cxx_on(const char* n) { return env_on(n) ? 1 : 0; }
int cxx_on_or(const char* n, int d) { return env_on_or(n, d) ? 1 : 0; }
long cxx_int(const char* n, long d) { return (long)env_int(n, d); }
}  // namespace

TEST_CASE("env_on, env_on_or and env_int, in C and C++") {
    for (const Lang& l : {Lang{"C", env_on_as_c, env_on_or_as_c, env_int_as_c}, Lang{"C++", cxx_on, cxx_on_or, cxx_int}}) {
        CAPTURE(l.name);
        for (const Case& c : kCases) {
            CAPTURE(c.value ? c.value : "(unset)");
            ScopedEnv e("LONGSHOT_T_SWITCH", c.value);
            CHECK(l.on("LONGSHOT_T_SWITCH") == c.want);
            // (on when unset, else as env_on; Windows treats empty as unset)
            const bool unset = !c.value
#ifdef _WIN32
                               || !*c.value
#endif
                ;
            CHECK(l.on_or("LONGSHOT_T_SWITCH", 1) == (unset ? 1 : c.want));
        }
        {
            ScopedEnv e("LONGSHOT_T_SWITCH", nullptr);
            CHECK(l.on_or("LONGSHOT_T_SWITCH", 1));
            CHECK(!l.on_or("LONGSHOT_T_SWITCH", 0));
        }
        { ScopedEnv e("LONGSHOT_T_SWITCH", "false"); CHECK(!l.on_or("LONGSHOT_T_SWITCH", 1)); }
        { ScopedEnv e("LONGSHOT_T_SWITCH", "yes"); CHECK(l.on_or("LONGSHOT_T_SWITCH", 0)); }
#ifndef _WIN32   // (Windows has no variable that is set and empty)
        { ScopedEnv e("LONGSHOT_T_SWITCH", ""); CHECK(!l.on_or("LONGSHOT_T_SWITCH", 1)); }
#endif
        { ScopedEnv e("LONGSHOT_T_NUMBER", "12"); CHECK(l.number("LONGSHOT_T_NUMBER", 5) == 12); }
        { ScopedEnv e("LONGSHOT_T_NUMBER", "x"); CHECK(l.number("LONGSHOT_T_NUMBER", 5) == 5); }
        { ScopedEnv e("LONGSHOT_T_NUMBER", nullptr); CHECK(l.number("LONGSHOT_T_NUMBER", 5) == 5); }
    }
}

namespace {
namespace fs = std::filesystem;
std::vector<std::string> sources(std::initializer_list<const char*> dirs, std::initializer_list<const char*> exts) {
    std::vector<std::string> out;
    for (const char* d : dirs)
        for (const auto& e : fs::recursive_directory_iterator(repo_path(d), fs::directory_options::skip_permission_denied)) {
            if (!e.is_regular_file()) continue;
            const std::string ext = e.path().extension().string();
            bool want = false;
            for (const char* x : exts) want |= ext == x;
            if (!want) continue;
            out.push_back(fs::relative(e.path(), repo_path("")).generic_string());
        }
    std::sort(out.begin(), out.end());
    return out;
}
std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> out;
    size_t at = 0;
    for (;;) {
        const size_t nl = text.find('\n', at);
        out.push_back(text.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
        if (nl == std::string::npos) return out;
        at = nl + 1;
    }
}
bool ident(char c) { return std::isalnum((unsigned char)c) || c == '_'; }
}  // namespace

// (a game switch (RX_, HOS_, LONGSHOT_, EDEN_, NVN_) whose every read only asks whether it is set: getenv(name) != NULL /
// == NULL, !getenv(name), getenv(name) followed by ?, && or ||, or alone between ( or && / || and ) or && / || or the
// line's end. A line that reads the name twice reads its value too, as does one that also asks env_on(name))
TEST_CASE("no on/off switch is read as set-means-on") {
    const std::string name = R"re((?:std::)?getenv\("((?:RX|HOS|LONGSHOT|EDEN|NVN)_[A-Z0-9_]+)"\))re";
    const std::regex any(name);
    const std::regex f1(name + R"(\s*[!=]=\s*(?:nullptr|NULL))"), f2(R"(!\s*)" + name), f3(name + R"(\s*(?:\?|&&|\|\|))");
    const std::regex f4(R"((\(|&&|\|\|)\s*)" + name + R"(\s*(?:\)|&&|\|\||$))");
    // (asked only whether it is set, on purpose, where the value is read by the rule elsewhere)
    const std::set<std::string> set_at_all = {"HOS_FULLSCREEN", "LONGSHOT_BUILDER_PIPES"};
    std::map<std::string, int> reads;
    std::map<std::string, std::vector<std::string>> presence;
    for (const std::string& rel : sources({"host", "gpu", "game"}, {".c", ".cpp", ".h"})) {
        if (rel.find("gpu/render") != std::string::npos || rel.find("third_party") != std::string::npos ||
            rel.find("/tests/") != std::string::npos || rel.find("sirit") != std::string::npos)
            continue;
        const std::vector<std::string> lines = lines_of(read_file(repo_path(rel)));
        for (size_t number = 0; number < lines.size(); number++) {
            const std::string& line = lines[number];
            const size_t first = line.find_first_not_of(" \t");
            if (first != std::string::npos && (line.compare(first, 2, "//") == 0 || line.compare(first, 2, "/*") == 0 || line[first] == '*'))
                continue;
            if (line.find("getenv(\"") == std::string::npos) continue;
            for (std::sregex_iterator m(line.begin(), line.end(), any), end; m != end; ++m) {
                const std::string n = (*m)[1];
                reads[n]++;
                const std::string call = "getenv(\"" + n + "\")";
                size_t calls = 0;
                for (size_t at = line.find(call); at != std::string::npos; at = line.find(call, at + 1)) calls++;
                if (calls != 1 || line.find("env_on(\"" + n + "\")") != std::string::npos) continue;
                bool found = false;
                for (const std::regex* f : {&f1, &f2, &f3})
                    for (std::sregex_iterator g(line.begin(), line.end(), *f); g != end && !found; ++g) found = (*g)[1] == n;
                for (std::sregex_iterator g(line.begin(), line.end(), f4); g != end && !found; ++g) {
                    if ((*g)[2] != n) continue;
                    const size_t at = (size_t)g->position(0);
                    if ((*g)[1] == "(" && at > 0 && ident(line[at - 1])) {   // (a call's paren: only if( and while( count)
                        const std::string before = line.substr(0, at);
                        const bool kw = (before.size() >= 2 && before.compare(before.size() - 2, 2, "if") == 0 &&
                                         (before.size() == 2 || !ident(before[before.size() - 3]))) ||
                                        (before.size() >= 5 && before.compare(before.size() - 5, 5, "while") == 0);
                        if (!kw) continue;
                    }
                    found = true;
                }
                if (found) presence[n].push_back(rel + ":" + std::to_string(number + 1));
            }
        }
    }
    for (const auto& [n, where] : presence) {
        if ((int)where.size() != reads[n] || set_at_all.count(n)) continue;
        std::string at;
        for (const std::string& w : where) at += w + " ";
        FAIL_CHECK("on/off switch still read as set-means-on (set to 0 it is on): use env_on: ", n, " (", at, ")");
    }
}

// (atoi says off for true, yes and on. Seen as atoi(getenv(name)), and as atoi(e) within a few lines of e = getenv(name).
// A switch that is a number says so here)
TEST_CASE("no on/off switch of host/ or game/ is read with atoi") {
    const std::set<std::string> numbers = {
        "HOS_CORES", "HOS_PROFILE", "HOS_COND_RECORD", "HOS_FPS_TARGET", "HOS_FRAME_SLEEP_MS", "HOS_MKW_INTERVAL",
        "RX_NVN_WATCH_AFTER", "HOS_MUTEX_TRACE", "HOS_FPS_MAX", "HOS_AUDIO_CHANNELS", "HOS_AUDIO_DEVICE", "HOS_CRASH_TEST",
        "HOS_LOG_BATCH_MS", "HOS_NVN_REC_SHIFT", "HOS_NVN_WATCH_DRAW", "HOS_SDL_VERSION", "HOS_STATS_AFTER",
        "HOS_THREAD_TIMES", "HOS_VIDEO_INPUT_LIMIT", "HOS_PROFILE_EVERY", "HOS_SHADOW_BUCKET"};
    const std::string sw = R"re("((?:RX|HOS|LONGSHOT|EDEN|NVN)_[A-Z0-9_]+)")re";
    const std::regex direct(R"(atoi\(getenv\()" + sw + R"(\)\))"), taken(R"(\b(\w+)\s*=\s*getenv\()" + sw + R"(\))");
    std::set<std::string> bad;
    for (const std::string& rel : sources({"host", "game"}, {".c"})) {
        if (rel.find("win32_posix") != std::string::npos) continue;
        std::map<std::string, std::pair<std::string, size_t>> held;
        const std::vector<std::string> lines = lines_of(read_file(repo_path(rel)));
        for (size_t number = 1; number <= lines.size(); number++) {
            const std::string& line = lines[number - 1];
            std::vector<std::string> found;
            for (std::sregex_iterator m(line.begin(), line.end(), direct), end; m != end; ++m) found.push_back((*m)[1]);
            for (std::sregex_iterator m(line.begin(), line.end(), taken), end; m != end; ++m) held[(*m)[1]] = {(*m)[2], number};
            for (const auto& [var, at] : held)
                if (number - at.second <= 6 && std::regex_search(line, std::regex("atoi\\(" + var + "\\b"))) found.push_back(at.first);
            for (const std::string& n : found)
                if (!numbers.count(n)) bad.insert(n + " (" + rel + ":" + std::to_string(number) + ")");
        }
    }
    for (const std::string& b : bad)
        FAIL_CHECK("a switch of host/ or game/ read with atoi: an on/off switch reads env_on, env_on_or or env_value_off, a number env_int or is listed here: ", b);
}
