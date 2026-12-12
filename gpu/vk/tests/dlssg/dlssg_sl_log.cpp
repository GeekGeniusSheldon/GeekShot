// DLSS Frame Generation through Streamline: what the log says of the NVIDIA app's DLSS override (vk_dlssg.cpp sl_log, fed
// Streamline's lines of a run with the override on, shortened): said once, as what it changes on NGX's side; of
// Streamline's plugins only what Streamline decided, once it has; its warnings still passed on.
#include "std_all.h"
#include "self_run.h"
namespace sl { enum class LogType : unsigned { eInfo, eWarn, eError }; }
static std::vector<std::string> lines;   // (each line the game logs)
void logf(const char* fmt, ...) {
    char b[4096];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    lines.push_back(b);
}
#include "cut/sl_log.inc"
// (one run, a process of its own: sl_log says the override once a run. "kept": Streamline found no NVIDIA version of a
// plugin and keeps its own; "searching": the search alone. Prints each line the game logs)
static int run_case(const char* name) {
    const std::string mode = name;
    const char* search = "[info] OTA override DRS key is set, searching for override OTA'd plugins...\n";
    const char* none = "[info] Not all override plugins available, OTA'd plugins will not be loaded\n";
    sl_log(sl::LogType::eInfo, search);
    if (mode == "kept") {
        sl_log(sl::LogType::eWarn, "[warn] Could not find version matching for plugin: dlss_g\n");
        sl_log(sl::LogType::eInfo, none);
    }
    sl_log(sl::LogType::eInfo, search);   /* (Streamline searches again when it loads again) */
    if (mode == "kept") sl_log(sl::LogType::eInfo, none);
    for (const auto& l : lines) std::printf("%s\n", l.c_str());
    return 0;
}
LS_SELF_MAIN(run_case)
static std::vector<std::string> run(const char* mode) {
    const SelfRun r = run_self(mode);
    REQUIRE(r.status == 0);
    std::vector<std::string> out;
    for (size_t at = 0; at < r.out.size();) {
        const size_t end = std::min(r.out.find('\n', at), r.out.size());
        out.push_back(r.out.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

TEST_CASE("the NVIDIA app's DLSS override is said once, as NGX's models and presets; Streamline's plugins once it kept its own") {
    const auto searching = run("searching"), kept = run("kept");
    for (const auto& s : searching) CHECK_MESSAGE(s.find("plugins") == std::string::npos, "the plugins said to change before Streamline found NVIDIA's: ", s);
    for (const auto* said : {&searching, &kept}) {
        std::vector<std::string> told;
        for (const auto& s : *said)
            if (s.find("DLSS override is on") != std::string::npos) told.push_back(s);
        REQUIRE_MESSAGE(told.size() == 1, "the NVIDIA app's DLSS override is not said once");
        for (const char* fact : {"NGX", "NGX\\models", "preset", "nvngx_dlss.dll", "nvngx_dlssg.dll"})
            CHECK_MESSAGE(told[0].find(fact) != std::string::npos, "the override's line does not say what NGX takes (", fact, "): ", told[0]);
    }
    int plugins = 0;
    for (const auto& s : kept)
        if (s.find("plugins") != std::string::npos) {
            plugins++;
            CHECK((s.find("keeps") != std::string::npos && s.find("beside longshot-game.exe") != std::string::npos));
        }
    CHECK_MESSAGE(plugins == 1, "Streamline keeping its own plugins is not said once");
    bool warned = false;
    for (const auto& s : kept) warned |= s.rfind("vk: Streamline warning: ", 0) == 0 && s.find("Could not find version matching") != std::string::npos;
    CHECK_MESSAGE(warned, "Streamline's warning is not passed on");
    CHECK_MESSAGE((kept.size() == 3 && searching.size() == 1), "Streamline's other info lines are logged");
}
