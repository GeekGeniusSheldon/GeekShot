// A fatal end of the renderer under NVIDIA Streamline (vk_replay.cpp replay_fatal) keeps its exit code 3. Left to the
// DLLs' detach, Streamline's DLSS-G plugin tore its frame generation down with its threads gone: an access violation, and
// a crash's exit code in place of the fatal end's. replay_fatal, cut from the source, runs in a child that loaded a
// stand-in plugin whose detach ends the process with the crash's code: under Streamline's loader the end is 3 before the
// detach, the performance summary's last written once first; without it, through the detach as before, the summary left to
// it. Both ways the FATAL line is said and the host's log written out first. Windows only.
#define DOCTEST_CONFIG_IMPLEMENT
#include <windows.h>
#include "std_all.h"
#include "check.h"
static void logf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vprintf(fmt, ap);
    va_end(ap);
    std::printf("\n");
}
struct Host {
    void (*log_flush)();
};
static void flushed() {
    std::printf("the host's log written out\n");
    std::fflush(stdout);
}
static const Host host_storage{flushed};
static const Host* host = &host_storage;
static bool loaded;
bool dlssg_loaded() { return loaded; }
void perf_report_final(int event) {
    std::printf("the performance summary's last written (%d)\n", event);
    std::fflush(stdout);
}
#include "cut/replay_fatal.inc"
static std::string self;

// (the child: the plugin loaded, then the fatal end, with or without Streamline's loader)
static int child(bool streamline) {
    if (!LoadLibraryA(LS_FATAL_PLUGIN)) return 9;
    loaded = streamline;
    replay_fatal("a test's");
}
struct End { unsigned code; std::string out, err; };
static End run_child(bool streamline) {
    TempDir dir;
    const std::string out = dir / "out.txt", err = dir / "err.txt";
    const int r = run_command("\"" + self + "\" --child " + (streamline ? "1" : "0") + " > \"" + out + "\" 2> \"" + err + "\"");   // (run_command wraps the line for cmd.exe)
    return {static_cast<unsigned>(r), read_file(out), read_file(err)};
}

TEST_CASE("a fatal end under Streamline's loader ends with 3 before the DLLs' detach; without it, as before") {
    for (bool streamline : {true, false}) {
        CAPTURE(streamline);
        const End e = run_child(streamline);
        const size_t said = e.out.find("vk: FATAL: a test's");
        CHECK_MESSAGE((said != std::string::npos && e.out.find("the host's log written out") > said &&
                       e.err.find("vk: FATAL: a test's") != std::string::npos),
                      "the FATAL line is not said, or the host's log not written out first");
        size_t summaries = 0;
        for (size_t at = e.out.find("the performance summary's last written (-1)"); at != std::string::npos;
             at = e.out.find("the performance summary's last written (-1)", at + 1))
            summaries++;
        if (streamline) {
            CHECK_MESSAGE(e.code == 3u, "the plugin's teardown ended the process in place of the fatal end's 3");
            CHECK_MESSAGE(summaries == 1, "the performance summary's last is not written once before the end");
        } else {
            CHECK_MESSAGE(summaries == 0, "without Streamline the summary is the DLLs' detach's (perf_report.cpp at_exit)");
            CHECK_MESSAGE(e.code == 0xC0000005u, "without Streamline the end no longer goes through the DLLs' detach");
        }
    }
}
int main(int argc, char** argv) {
    if (argc >= 3 && std::string(argv[1]) == "--child") return child(argv[2][0] == '1');
    self = argv[0];
    doctest::Context ctx(argc, argv);
    return ctx.run();
}
