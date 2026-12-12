// vk_fsr4.cpp fsr4_prepare_shaders (only built with LONGSHOT_FSR) calls make_context as the file defines it (#2122) and
// warms the picked model's contexts for the shown output: SDR one, Native HDR LDR then HDR (not with RX_VK_FSR4_HDR=0).
#include "check.h"
#include <condition_variable>
#include "std_all.h"
#include "gpu/vk/vk_fsr4.h"
namespace mkwvk {
struct Context {};
struct State { std::shared_ptr<Context> context; };
struct Out { uint32_t w, h; };
static struct { int hdr = 0; } opts;
static State state;
static Fsr4Model picked = FSR4_MODEL_AUTO;
static int hdr_switch = -1, frames;
static std::vector<std::vector<long long>> calls;
Fsr4Model fsr4_model() { return picked; }
static bool load() { return true; }
static Out shown_output() { return {2560, 1440}; }
static int env_switch(const char*) { return hdr_switch; }
static void prepare_compiled() {}
static void logf(const char*, ...) {}
static State& st() { return state; }
static bool prepare_frame(uint32_t, uint32_t) { return ++frames, true; }
namespace tune {
struct Jobs { std::mutex mu; std::condition_variable cv; int running = 0; };
static Jobs the_jobs;
static std::atomic<int> better_count{0};
static bool on() { return true; }
static Jobs& jobs() { return the_jobs; }
static bool save_own_cache() { return true; }
}  // namespace tune
#include "cut/fsr4_make_context_sig.inc"
);
template <class... A> static std::shared_ptr<Context> record(A... a) {
    calls.push_back({(long long)a...});
    return std::make_shared<Context>();
}
// (the call must fit the file's own make_context: unevaluated, then recorded)
#define make_context(...) (static_cast<void>(sizeof(make_context_sig(__VA_ARGS__))), record(__VA_ARGS__))
#include "cut/fsr4_prepare_shaders.inc"
#undef make_context
}  // namespace mkwvk
using namespace mkwvk;
TEST_CASE("the picked model warmed, SDR and Native HDR, Auto and Lite") {
    for (Fsr4Model model : {FSR4_MODEL_AUTO, FSR4_MODEL_LITE})
        for (auto [hdr, env, contexts] : {std::tuple{0, -1, 1}, {2, -1, 2}, {2, 0, 1}}) {
            CAPTURE(model);
            CAPTURE(hdr);
            CAPTURE(env);
            picked = model, opts.hdr = hdr, hdr_switch = env;
            calls.clear(), frames = 0;
            fsr4_prepare_shaders();
            REQUIRE(calls.size() == (size_t)contexts);
            for (size_t i = 0; i < calls.size(); i++) {
                REQUIRE(calls[i].size() == 4);
                CHECK(calls[i][0] == 2560);
                CHECK(calls[i][1] == 1440);
                CHECK(calls[i][2] == (long long)(i == 1));
                CHECK(calls[i][3] == model);
            }
            CHECK(frames == contexts);
            CHECK(!state.context);
        }
}
