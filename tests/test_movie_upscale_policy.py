"""Compile and run the production movie-upscale policy helper and its vk_draw.cpp call-site predicate (no game/GPU required).

Verifies that movie_upscale_policy::use_linear() spares fixed-share gameplay network keys (67%, 58%, 50%, 33%) under both
Mode::Linear and automatic_fallback = true, without widening gameplay_network() or changing RX_VK_FORCE_UPSCALE_STUB=1.

    python -I -B tests/test_movie_upscale_policy.py [--cxx g++]
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx_command}"]

sys.path.insert(0, str(Path(__file__).resolve().parent))  # (tests/srccut.py: python -I leaves this folder off the path)
from compiler_command import parse_compiler  # noqa: E402
from srccut import between, block  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]

CALL_SITE_FIXTURE = r'''
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <vector>
#include "gpu/vk/movie_upscale_policy.h"

namespace movie_upscale_policy = mkwvk::movie_upscale_policy;

struct StageInfo {
    bool uses_cooperative_matrix = true;
};
struct Stage {
    StageInfo info;
};
struct Prog {
    uint64_t key = 0;
    bool failed = false;
    std::vector<Stage> stages{Stage{}};
};

static movie_upscale_policy::Mode g_mode = movie_upscale_policy::Mode::Automatic;
static std::atomic<bool> movie_networks_slow{false};
static bool g_keep_all = false;

static movie_upscale_policy::Mode movie_upscale_mode() { return g_mode; }
static bool movie_keep_all_networks() { return g_keep_all; }

/* PRODUCTION_HELPERS */

static bool dispatch_slow_network(const Prog* cp, movie_upscale_policy::Mode mode, bool automatic_fallback,
                                  bool keep_all, int force_stub) {
    g_mode = mode;
    movie_networks_slow.store(automatic_fallback, std::memory_order_relaxed);
    g_keep_all = keep_all;
    /* PRODUCTION_CALL_SITE */
    return slow_network;
}

#define CHECK(name, condition)                                                             \
    do {                                                                                   \
        if (!(condition)) {                                                                \
            std::fprintf(stderr, "RED: %s (line %d)\n", name, __LINE__);                   \
            return 1;                                                                      \
        }                                                                                  \
    } while (0)

int main() {
    using movie_upscale_policy::Mode;

    const uint64_t fixed_shares[] = {
        0x6676619641320ba7ull,  // 67%
        0xf10782f9e58b6a7cull,  // 58%
        0x72ba090c70fe2614ull,  // 50%
        0x0775215f8da720e6ull,  // 33%
    };
    for (uint64_t key : fixed_shares) {
        Prog p;
        p.key = key;
        CHECK("gameplay_network stays limited to 75%/100%", !gameplay_network(key));
        CHECK("fixed_share_network matches key", fixed_share_network(key));
        CHECK("fixed-share key spared under Mode::Linear",
              !dispatch_slow_network(&p, Mode::Linear, false, false, 0));
        CHECK("fixed-share key spared under automatic_fallback",
              !dispatch_slow_network(&p, Mode::Automatic, true, false, 0));
        CHECK("RX_VK_FORCE_UPSCALE_STUB=1 still stubs fixed-share key",
              dispatch_slow_network(&p, Mode::Automatic, false, false, 1));
    }

    const uint64_t gameplay_keys[] = {
        0xfd029a317a9a4b94ull,  // 75%
        0x9dc98871eb7fc101ull,  // 100%
    };
    for (uint64_t key : gameplay_keys) {
        Prog p;
        p.key = key;
        CHECK("gameplay_network matches 75%/100%", gameplay_network(key));
        CHECK("gameplay key spared under Mode::Linear",
              !dispatch_slow_network(&p, Mode::Linear, false, false, 0));
        CHECK("gameplay key spared under automatic_fallback",
              !dispatch_slow_network(&p, Mode::Automatic, true, false, 0));
        CHECK("RX_VK_FORCE_UPSCALE_STUB=1 spares gameplay key",
              !dispatch_slow_network(&p, Mode::Automatic, false, false, 1));
        CHECK("RX_VK_FORCE_UPSCALE_STUB=2 stubs gameplay key",
              dispatch_slow_network(&p, Mode::Automatic, false, false, 2));
    }

    Prog movie;
    movie.key = 0x0123456789abcdefull;
    CHECK("movie key kept under Automatic without latch",
          !dispatch_slow_network(&movie, Mode::Automatic, false, false, 0));
    CHECK("movie key falls back under Mode::Linear",
          dispatch_slow_network(&movie, Mode::Linear, false, false, 0));
    CHECK("movie key falls back under automatic_fallback",
          dispatch_slow_network(&movie, Mode::Automatic, true, false, 0));
    CHECK("movie key kept under RX_VK_NETWORK_KEEP=all",
          !dispatch_slow_network(&movie, Mode::Linear, true, true, 0));

    std::puts("movie upscale policy call-site: all checks passed");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX") or "g++")
    args = parser.parse_args()
    cxx = parse_compiler(args.cxx) or [args.cxx]

    draw = (ROOT / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    helpers = (
        block(draw, "bool gameplay_network(uint64_t key)")
        + "\n"
        + block(draw, "static bool fixed_share_network(uint64_t key)")
    )
    call_site = between(draw, "const bool slow_network =", "const uint64_t stub_key =")
    fixture = CALL_SITE_FIXTURE.replace("/* PRODUCTION_HELPERS */", helpers).replace(
        "/* PRODUCTION_CALL_SITE */", call_site
    )

    suffix = ".exe" if os.name == "nt" else ""
    with tempfile.TemporaryDirectory(prefix="movie-upscale-policy-") as tmp:
        tmp_path = Path(tmp)
        policy_exe = tmp_path / ("movie-upscale-policy" + suffix)
        subprocess.run(
            cxx
            + [
                "-std=c++20",
                "-Wall",
                "-Wextra",
                "-Werror",
                str(ROOT / "tests/test_movie_upscale_policy.cpp"),
                "-o",
                str(policy_exe),
            ],
            check=True,
        )
        subprocess.run([str(policy_exe)], check=True)

        call_site_cpp = tmp_path / "call_site.cpp"
        call_site_exe = tmp_path / ("call_site" + suffix)
        call_site_cpp.write_text(fixture, encoding="utf-8")
        subprocess.run(
            cxx
            + [
                "-std=c++20",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I" + str(ROOT),
                str(call_site_cpp),
                "-o",
                str(call_site_exe),
            ],
            check=True,
        )
        subprocess.run([str(call_site_exe)], check=True)


if __name__ == "__main__":
    main()
