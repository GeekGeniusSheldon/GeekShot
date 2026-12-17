// The movie upscale's policy (gpu/vk/movie_upscale_policy.h) and its call site (vk_draw.cpp, cut): the gameplay and
// fixed-share networks (75/100 %, 67/58/50/33 %) are spared under Mode::Linear and the automatic fallback, a movie's is not;
// RX_VK_FORCE_UPSCALE_STUB as before.
#include "check.h"
#include "gpu/vk/movie_upscale_policy.h"

#include "std_all.h"

namespace movie_upscale_policy = mkwvk::movie_upscale_policy;
struct Prog {
    uint64_t key = 0;
    bool failed = false;
    struct Stage { struct { bool uses_cooperative_matrix = true; } info; };
    std::vector<Stage> stages{Stage{}};
};
static movie_upscale_policy::Mode g_mode = movie_upscale_policy::Mode::Automatic;
static std::atomic<bool> movie_networks_slow{false};
static bool g_keep_all = false;
static movie_upscale_policy::Mode movie_upscale_mode() { return g_mode; }
static bool movie_keep_all_networks() { return g_keep_all; }
#include "cut/movie_upscale_call.inc"

static bool dispatch_slow_network(const Prog* cp, movie_upscale_policy::Mode mode, bool automatic_fallback, bool keep_all,
                                  int force_stub) {
    g_mode = mode;
    movie_networks_slow.store(automatic_fallback, std::memory_order_relaxed);
    g_keep_all = keep_all;
#include "cut/movie_upscale_slow.inc"
    return slow_network;
}

TEST_CASE("the policy") {
    using mkwvk::movie_upscale_policy::Mode;
    using mkwvk::movie_upscale_policy::parse;
    using mkwvk::movie_upscale_policy::use_linear;

    CHECK_MESSAGE((parse(nullptr) == Mode::Automatic), "unset defaults to automatic");
    CHECK_MESSAGE((parse("auto") == Mode::Automatic), "explicit auto uses automatic");
    CHECK_MESSAGE((parse("LINEAR") == Mode::Automatic && parse("plain") == Mode::Automatic), "invalid values use automatic");
    CHECK_MESSAGE((use_linear(parse("linear"), false, false, true, false)), "linear override selects movie fallback before auto trigger");
    CHECK_MESSAGE((!use_linear(parse(nullptr), false, false, true, false)), "default auto leaves movie networks enabled until existing trigger");
    CHECK_MESSAGE((use_linear(parse(nullptr), true, false, true, false)), "default auto follows existing fallback trigger");
    CHECK_MESSAGE((!use_linear(parse("linear"), true, true, true, false)), "explicit keep-all preserves existing network override");
    CHECK_MESSAGE((!use_linear(parse("linear"), true, false, true, true)), "gameplay networks are never changed");
    CHECK_MESSAGE((!use_linear(parse("linear"), true, false, false, false)), "non-cooperative programs are unaffected");
}

TEST_CASE("the call site") {
    using movie_upscale_policy::Mode;
    const uint64_t fixed_shares[] = {
        0x6676619641320ba7ull,  // 67%
        0xf10782f9e58b6a7cull,  // 58%
        0x72ba090c70fe2614ull,  // 50%
        0x19346f9c9299279eull,  // 42%
        0x0775215f8da720e6ull,  // 33%
    };
    for (uint64_t key : fixed_shares) {
        Prog p;
        p.key = key;
        CHECK_MESSAGE((!gameplay_network(key)), "gameplay_network stays limited to 75%/100%");
        CHECK_MESSAGE((fixed_share_network(key)), "fixed_share_network matches key");
        CHECK_MESSAGE((!dispatch_slow_network(&p, Mode::Linear, false, false, 0)), "fixed-share key spared under Mode::Linear");
        CHECK_MESSAGE((!dispatch_slow_network(&p, Mode::Automatic, true, false, 0)), "fixed-share key spared under automatic_fallback");
        CHECK_MESSAGE((dispatch_slow_network(&p, Mode::Automatic, false, false, 1)), "RX_VK_FORCE_UPSCALE_STUB=1 still stubs fixed-share key");
    }

    const uint64_t gameplay_keys[] = {
        0xfd029a317a9a4b94ull,  // 75%
        0x9dc98871eb7fc101ull,  // 100%
    };
    for (uint64_t key : gameplay_keys) {
        Prog p;
        p.key = key;
        CHECK_MESSAGE((gameplay_network(key)), "gameplay_network matches 75%/100%");
        CHECK_MESSAGE((!dispatch_slow_network(&p, Mode::Linear, false, false, 0)), "gameplay key spared under Mode::Linear");
        CHECK_MESSAGE((!dispatch_slow_network(&p, Mode::Automatic, true, false, 0)), "gameplay key spared under automatic_fallback");
        CHECK_MESSAGE((!dispatch_slow_network(&p, Mode::Automatic, false, false, 1)), "RX_VK_FORCE_UPSCALE_STUB=1 spares gameplay key");
        CHECK_MESSAGE((dispatch_slow_network(&p, Mode::Automatic, false, false, 2)), "RX_VK_FORCE_UPSCALE_STUB=2 stubs gameplay key");
    }

    Prog movie;
    movie.key = 0x0123456789abcdefull;
    CHECK_MESSAGE((!dispatch_slow_network(&movie, Mode::Automatic, false, false, 0)), "movie key kept under Automatic without latch");
    CHECK_MESSAGE((dispatch_slow_network(&movie, Mode::Linear, false, false, 0)), "movie key falls back under Mode::Linear");
    CHECK_MESSAGE((dispatch_slow_network(&movie, Mode::Automatic, true, false, 0)), "movie key falls back under automatic_fallback");
    CHECK_MESSAGE((!dispatch_slow_network(&movie, Mode::Linear, true, true, 0)), "movie key kept under RX_VK_NETWORK_KEEP=all");

}
