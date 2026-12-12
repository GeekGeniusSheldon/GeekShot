// A log line's level (host/hos_thread.c hos_vlog, vk_main.cpp logf_at; cut): none written for info, "[trace] " (and
// error, warn, debug) after the thread's tag for the rest; a fatal one reaches the crash recorder once.
#include "self_run.h"
#include "std_all.h"
#include "hos_report_prefixes.h"
#include "hos_crash_record.h"
#include "cut/log_hos_enum.inc"
#include "cut/log_line_cap.inc"
struct HosThread { const char* name; };
HosThread* cur;
volatile int hos_control_on;
void hos_control_log(const char*) {}
std::string queued;
static int log_queue(const char* line) { queued = line; return 1; }
std::string fatal_reason;
int fatal_calls;
void hos_crash_record_fatal(const uint64_t*, int reason) {
    fatal_reason = reason == HOS_CRASH_REASON_DEVICE_LOST ? "device lost" : reason == HOS_CRASH_REASON_VULKAN ? "Vulkan fatal" : "?";
    fatal_calls++;
}
#include "cut/log_host.inc"
void host_line(int level, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    hos_vlog(level, fmt, ap);
    va_end(ap);
}
#include "cut/log_vk_enum.inc"
int64_t steady_ms() { return 0; }
std::atomic<int64_t> last_log_ms{0};
std::string got;
struct Host { void (*log)(const char*); };
const Host the_host{[](const char* line) { got = line; }};
const Host* host = &the_host;
#include "cut/log_vk.inc"
int fails = 0;
void want(const std::string& a, const char* b, const char* what) {
    if (a != b) { std::printf("FAIL: %s: \"%s\", not \"%s\"\n", what, a.c_str(), b); fails++; }
}
static int fixture_main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    want(log_level_tag(HOS_LOG_INFO), "", "host: info has no tag");
    want(log_level_tag(HOS_LOG_ERROR), "[error] ", "host: error");
    want(log_level_tag(HOS_LOG_WARN), "[warn] ", "host: warn");
    want(log_level_tag(HOS_LOG_DEBUG), "[debug] ", "host: debug");
    want(log_level_tag(HOS_LOG_TRACE), "[trace] ", "host: trace");
    host_line(HOS_LOG_INFO, "vk: device %d", 1);
    want(queued, "[hos host] vk: device 1\n", "host: an info line as it was");
    host_line(HOS_LOG_TRACE, "vk: program %s", "x");
    want(queued, "[hos host] [trace] vk: program x\n", "host: trace after the thread's tag");
    host_line(HOS_LOG_INFO, "saves: %s and /run/media/al/SD", "/home/al/Games/Longshot/user");
    want(queued, "[hos host] saves: /home/al/Games/Longshot/user and /run/media/al/SD\n",
         "host: the line raw (the builder takes the user name out as it copies the log, build_core::game_log)");
    HosThread main_thread{"Main"};
    cur = &main_thread;
    host_line(HOS_LOG_DEBUG, "codec: y");
    want(queued, "[hos Main] [debug] codec: y\n", "host: debug, on a named thread");
    cur = nullptr;
    want(std::to_string(fatal_calls), "0", "host: normal lines do not ask for a crash record");
    host_line(HOS_LOG_WARN, "vk: device lost: reading the checkpoints");
    want(fatal_reason, "device lost", "host: classify raw message before its level tag");
    want(queued, "[hos host] [warn] vk: device lost: reading the checkpoints\n", "host: keep the warning tag");
    host_line(HOS_LOG_ERROR, "vk: FATAL: stopped");
    want(fatal_reason, "Vulkan fatal", "host: tagged fatal reaches the recorder");
    want(queued, "[hos host] [error] vk: FATAL: stopped\n", "host: keep the error tag");
    want(std::to_string(fatal_calls), "2", "host: one collector call per fatal message");
    logf("vk: device %d", 1);
    want(got, "vk: device 1", "renderer: logf is info, untagged");
    logf_at(log_trace, "vk: program %016llx not translated", 0x95fca6f01e3030aull);
    want(got, "[trace] vk: program 095fca6f01e3030a not translated", "renderer: trace");
    logf_at(log_debug, "x");
    want(got, "[debug] x", "renderer: debug");
    logf_at(log_info, "y");
    want(got, "y", "renderer: logf_at info is untagged");
    logf_at((LogLevel)42, "z");
    want(got, "z", "renderer: a level out of range is info");
    if (!fails) std::printf("PASS: the log's levels\n");
    return fails != 0;
}
static int run_case(const char* name) {
    char exe[] = "x";
    std::string n = name;
    char* argv[] = {exe, n.data(), nullptr};
    return fixture_main(n == "-" ? 1 : 2, argv);
}

TEST_CASE("the log's levels, host and renderer") {
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; };
    const Case cases[] = {
        {"-", {}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        std::vector<std::unique_ptr<ScopedEnv>> env;
        for (auto& [k, v] : c.env) {
            CAPTURE(k);
            env.push_back(std::make_unique<ScopedEnv>(k, v));
        }
        const SelfRun r = run_self(c.name);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}
LS_SELF_MAIN(run_case)
