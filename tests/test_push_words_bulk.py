"""RX_VK_PUSH_WORDS_BULK: a full descriptor push's remembered words, sized once and filled (gpu/vk/draw_key.h words_store_all)
instead of grown one word at a time (words_append).

Compiles draw_key.h as it is, with vk_draw.cpp's own Pushed, push_words_bulk_begin_recording, push_words_bulk_check and
pushed_words_store cut out of the source (srccut), and runs them against the reference (words_append over each write, the
code before the switch):
- a fixed push whose words are written out by hand (as tests/test_push_state.py has them)
- 20,000 randomized pushes (buffers, images, texel views, writes with no descriptors, every mix of the three info pointers,
  counts 0-40 with a zero count's pointers set or not, up to 80 writes), each over words left from a different push: the
  words and where each write begins, bit for bit
- words_of, the count words_store_all sizes by and words_same_store checks, against the words words_append adds for each
  write of 5,000 randomized pushes, every kind among them (buffers, images, texel views, no pointer, a mix, a zero count)
- words_same_store over the bulk words: every write is kept (1), nothing touched
- pushed_words_store at 0, 1 and =check, flipped between pushes on one Pushed (HOS_AB): the same words; =check counts every
  push, no difference, and counts a difference made on purpose
- push_words_bulk_begin_recording: no host, the environment's mode; a host, HOS_AB's value for the switch, clamped to 0-2
- built again with words_store_all broken on purpose (each header word's low bit flipped): =0 and =check keep words_append's
  words and =check counts each difference, while =1 shows the broken words (each mode takes the path it names)
- MUST_FAIL broken variants of words_store_all, of words_of and of the cut functions: each must run and fail on a check (a crash or a
  build error does not count)
- a timing loop over Market-center-like pushes (~8.8 writes): ns a push, reference and bulk (printed, not judged)
and the wiring: the switch's row, test_hos_ab.py, draw_begin_recording, bind_descriptors_lean's full push.

python -I -X utf8 -B tests/test_push_words_bulk.py [--cxx <compiler>, default $CXX, else clang++] [--headers <Vulkan headers>]
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]

# (words_store_all broken on purpose for the second build: each write's header word with its low bit flipped)
BROKEN_BULK = ("*o++ = (uint64_t)x.descriptorType << 32 | x.dstBinding;",
               "*o++ = ((uint64_t)x.descriptorType << 32 | x.dstBinding) ^ 1;")

# (label, where: "h" draw_key.h or "cpp" the functions cut from vk_draw.cpp, anchor, replacement)
MUST_FAIL = [
    ("no_header_word", "h",
     "*o++ = (uint64_t)x.descriptorType << 32 | x.dstBinding;",
     "o++;"),
    ("image_info_copied_whole", "h",
     "for (uint32_t k = 0; k < c; k++) *o++ = (uint64_t)x.pImageInfo[k].sampler, *o++ = (uint64_t)x.pImageInfo[k].imageView;",
     "std::memcpy(o, x.pImageInfo, (size_t)c * 16), o += (size_t)c * 2;"),
    ("buffer_first_only", "h",
     "std::memcpy(o, x.pBufferInfo, (size_t)c * sizeof *x.pBufferInfo), o += (size_t)c * 3;",
     "std::memcpy(o, x.pBufferInfo, c ? sizeof *x.pBufferInfo : 0), o += (size_t)c * 3;"),
    ("texel_views_half_copied", "h",
     "std::memcpy(o, x.pTexelBufferView, (size_t)c * sizeof *x.pTexelBufferView), o += c;",
     "std::memcpy(o, x.pTexelBufferView, (size_t)c * 4), o += c;"),
    ("at_after_header", "h",
     "at[i] = (uint32_t)(o - out.data());",
     "at[i] = (uint32_t)(o - out.data()) + 1;"),
    ("image_before_buffer", "h",
     "        if (x.pBufferInfo) {\n            std::memcpy(o, x.pBufferInfo,",
     "        if (x.pImageInfo && !x.pBufferInfo) {\n"
     "            for (uint32_t k = 0; k < c; k++) *o++ = (uint64_t)x.pImageInfo[k].sampler, *o++ = (uint64_t)x.pImageInfo[k].imageView;\n"
     "        } else if (x.pBufferInfo && !x.pImageInfo) {\n            std::memcpy(o, x.pBufferInfo,"),
    ("texel_before_image", "h",
     "        } else if (x.pImageInfo) {\n",
     "        } else if (x.pTexelBufferView && x.pImageInfo) {\n"
     "            std::memcpy(o, x.pTexelBufferView, (size_t)c * sizeof *x.pTexelBufferView), o += c;\n"
     "        } else if (x.pImageInfo) {\n"),
    # (words_of without texel views: words_store_all sizes too few words, words_same_store refuses those writes)
    ("words_of_without_texel_views", "h",
     "const size_t per = w.pBufferInfo ? 3 : w.pImageInfo ? 2 : w.pTexelBufferView ? 1 : 0;",
     "const size_t per = w.pBufferInfo ? 3 : w.pImageInfo ? 2 : 0;"),
    ("check_mode_not_checked", "cpp",
     "if (push_words_bulk_mode == 2) push_words_bulk_check(ps, ws);",
     "(void)0;"),
    ("check_ignores_at", "cpp",
     "if ((words != ps.words || at != ps.at) && ++push_words_mismatches <= 20)",
     "if ((words != ps.words) && ++push_words_mismatches <= 20)"),
    ("bulk_mode_stores_nothing", "cpp",
     "if (push_words_bulk_mode == 1) return words_store_all(ws.data(), ws.size(), ps.words, ps.at);",
     "if (push_words_bulk_mode == 1) return;"),
    # (=0 takes the bulk path too: only the build with a broken words_store_all tells)
    ("off_mode_takes_bulk", "cpp",
     "if (push_words_bulk_mode == 1) return words_store_all(ws.data(), ws.size(), ps.words, ps.at);",
     "if (push_words_bulk_mode != 2) return words_store_all(ws.data(), ws.size(), ps.words, ps.at);"),
    # (=check keeps the bulk words and compares them with themselves)
    ("check_compares_bulk_with_itself", "cpp",
     "if (push_words_bulk_mode == 1) return words_store_all(ws.data(), ws.size(), ps.words, ps.at);",
     "if (push_words_bulk_mode >= 1) {\n"
     "        words_store_all(ws.data(), ws.size(), ps.words, ps.at);\n"
     "        if (push_words_bulk_mode == 2) push_words_bulk_check(ps, ws);\n"
     "        return;\n"
     "    }"),
    ("begin_recording_ignores_hos_ab", "cpp",
     "push_words_bulk_mode = std::clamp(v, 0, 2);",
     "push_words_bulk_mode = std::clamp(env, 0, 2), (void)v;"),
]


def fail(what):
    raise SystemExit("FAIL: " + what)


HARNESS = r"""
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "draw_key.h"
#include "draw_overhead_lean.h"   // (parse_mode, which the switch's reading shares)

namespace {
int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL(%d): %s\n", __LINE__, #cond); ++g_fail; } } while (0)
// (a made-up handle: a pointer on 64-bit, uint64_t on 32-bit, never handed to a driver)
template <typename T> T handle(uint64_t v) { return (T)(uintptr_t)v; }
} // namespace

namespace mkwvk {
int g_logged_mismatch = 0;
void logf(const char* f, ...) {
    if (std::strstr(f, "mismatch:")) ++g_logged_mismatch;
}
// (HOS_AB's reader, faked: what push_words_bulk_begin_recording asks it)
int g_ab = 1, g_ab_env = -1;
const char* g_ab_name = nullptr;
struct Host {
    int (*ab_value)(const char* name, int env);
};
Host* host = nullptr;
int push_words_bulk_mode = 1;
uint64_t push_words_checks = 0, push_words_mismatches = 0;
@PUSHED@;
@BEGIN@
@CHECK@
@STORE@
} // namespace mkwvk

using namespace mkwvk;

namespace {
// (the code before the switch: words_append over each write)
void reference(const std::vector<VkWriteDescriptorSet>& ws, std::vector<uint64_t>& words, std::vector<uint32_t>& at) {
    words.clear(), at.clear();
    for (const VkWriteDescriptorSet& w : ws) at.push_back((uint32_t)words.size()), words_append(w, words);
}

// One push's writes and what they point at (kept alive with them)
struct Push {
    std::vector<VkWriteDescriptorSet> ws;
    std::vector<std::vector<VkDescriptorBufferInfo>> bufs;
    std::vector<std::vector<VkDescriptorImageInfo>> imgs;
    std::vector<std::vector<VkBufferView>> views;
};

Push random_push(std::mt19937_64& rng) {
    Push p;
    const int n = rng() % 16 == 0 ? (int)(rng() % 81) : (int)(rng() % 14);
    p.ws.resize((size_t)n);
    p.bufs.resize((size_t)n), p.imgs.resize((size_t)n), p.views.resize((size_t)n);
    for (int i = 0; i < n; i++) {
        VkWriteDescriptorSet& w = p.ws[(size_t)i];
        w = {};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstBinding = (uint32_t)rng();
        w.descriptorType = (VkDescriptorType)(rng() % 11);
        const uint32_t c = rng() % 10 == 0 ? (uint32_t)(rng() % 41) : (uint32_t)(rng() % 4);
        w.descriptorCount = c;
        // (which info pointers are set: 1 buffers, 2 images, 4 texel views; mostly one, sometimes none or any mix)
        const int r = (int)(rng() % 10);
        const int mask = r < 6 ? 1 << (r % 3) : r == 6 ? 0 : (int)(rng() % 8);
        // (each array has room for one at least, so a zero count's pointer is set too)
        const size_t room = std::max<size_t>(c, 1);
        for (size_t k = 0; k < room; k++) {
            p.bufs[(size_t)i].push_back({handle<VkBuffer>(rng() | 1), rng(), rng()});
            p.imgs[(size_t)i].push_back({handle<VkSampler>(rng()), handle<VkImageView>(rng()), (VkImageLayout)(rng() % 8)});
            p.views[(size_t)i].push_back(handle<VkBufferView>(rng()));
        }
        if (mask & 1) w.pBufferInfo = p.bufs[(size_t)i].data();
        if (mask & 2) w.pImageInfo = p.imgs[(size_t)i].data();
        if (mask & 4) w.pTexelBufferView = p.views[(size_t)i].data();
        if (c == 0 && rng() % 2) w.pBufferInfo = nullptr, w.pImageInfo = nullptr, w.pTexelBufferView = nullptr;
    }
    return p;
}

// words_of against words_append's own count of each write, over every kind the random pushes make
void test_words_of() {
    std::mt19937_64 rng(0x30f);
    int kinds = 0;   // (1 buffers, 2 images, 4 texel views, 8 no pointer, 16 a mix, each with a count; 32 a zero count)
    std::vector<uint64_t> one;
    for (int it = 0; it < 5000; it++) {
        const Push p = random_push(rng);
        for (const VkWriteDescriptorSet& w : p.ws) {
            one.clear(), words_append(w, one);
            CHECK(words_of(w) == one.size());
            if (g_fail) return;
            const int mask = (w.pBufferInfo ? 1 : 0) | (w.pImageInfo ? 2 : 0) | (w.pTexelBufferView ? 4 : 0);
            kinds |= w.descriptorCount == 0 ? 32 : mask == 0 ? 8 : (mask & (mask - 1)) ? 16 : mask;
        }
    }
    CHECK(kinds == 63);
}

void test_fixed() {
    VkDescriptorBufferInfo b[2] = {{handle<VkBuffer>(1), 2, 3}, {handle<VkBuffer>(4), 5, 6}};
    VkDescriptorImageInfo i[1] = {{handle<VkSampler>(7), handle<VkImageView>(8), (VkImageLayout)1}};
    VkBufferView t[1] = {handle<VkBufferView>(9)};
    VkWriteDescriptorSet w[3] = {};
    w[0].dstBinding = 0, w[0].descriptorCount = 2, w[0].descriptorType = (VkDescriptorType)6, w[0].pBufferInfo = b;
    w[1].dstBinding = 1, w[1].descriptorCount = 1, w[1].descriptorType = (VkDescriptorType)1, w[1].pImageInfo = i;
    w[2].dstBinding = 2, w[2].descriptorCount = 1, w[2].descriptorType = (VkDescriptorType)4, w[2].pTexelBufferView = t;
    std::vector<uint64_t> words(40, 0xdeadbeefull);
    std::vector<uint32_t> at(9, 77);
    words_store_all(w, 3, words, at);
    const std::vector<uint64_t> want = {6ull << 32 | 0, 1, 2, 3, 4, 5, 6, 1ull << 32 | 1, 7, 8, 4ull << 32 | 2, 9};
    CHECK(words == want);
    CHECK((at == std::vector<uint32_t>{0, 7, 10}));
    words_store_all(w, 0, words, at);
    CHECK(words.empty() && at.empty());
}

void test_random() {
    std::mt19937_64 rng(0x5eed1205);
    std::vector<uint64_t> words, ref_words;
    std::vector<uint32_t> at, ref_at;
    int compared = 0;
    for (int it = 0; it < 20000; it++) {
        const Push p = random_push(rng);
        // (the words of another push before: longer, shorter or empty, and garbage)
        words.resize(rng() % 300), at.resize(rng() % 90);
        for (uint64_t& v : words) v = rng();
        for (uint32_t& v : at) v = (uint32_t)rng();
        words_store_all(p.ws.data(), p.ws.size(), words, at);
        reference(p.ws, ref_words, ref_at);
        CHECK(words == ref_words);
        CHECK(at == ref_at);
        if (words != ref_words || at != ref_at) break;
        // (the delta path's compare over them: every write is the same, and nothing moves)
        for (size_t i = 0; i < p.ws.size(); i++) {
            uint64_t* end = words.data() + (i + 1 < at.size() ? at[i + 1] : words.size());
            CHECK(words_same_store(p.ws[i], words.data() + at[i], end) == 1);
        }
        CHECK(words == ref_words);
        compared++;
    }
    CHECK(compared == 20000);
}

void test_modes() {
    std::mt19937_64 rng(42);
    Pushed ps;
    std::vector<uint64_t> ref_words;
    std::vector<uint32_t> ref_at;
    const uint64_t checks0 = push_words_checks;
    int checked = 0;
    for (int it = 0; it < 3000; it++) {
        const Push p = random_push(rng);
        push_words_bulk_mode = it % 3;   // (HOS_AB flips between recordings: one Pushed, any mode after any other)
        checked += push_words_bulk_mode == 2;
        pushed_words_store(ps, p.ws);
        reference(p.ws, ref_words, ref_at);
        CHECK(ps.words == ref_words);
        CHECK(ps.at == ref_at);
    }
    CHECK(push_words_checks - checks0 == (uint64_t)checked);
    CHECK(push_words_mismatches == 0 && g_logged_mismatch == 0);
    // (=check sees a difference: the remembered words or where a write begins, not what the writes give)
    Push q = random_push(rng);
    while (q.ws.size() < 2) q = random_push(rng);
    push_words_bulk_mode = 0;
    pushed_words_store(ps, q.ws);
    ps.words[0] ^= 1;
    push_words_bulk_check(ps, q.ws);
    CHECK(push_words_mismatches == 1 && g_logged_mismatch == 1);
    pushed_words_store(ps, q.ws);
    ps.at[1]++;
    push_words_bulk_check(ps, q.ws);
    CHECK(push_words_mismatches == 2 && g_logged_mismatch == 2);
    push_words_bulk_mode = 1;
}

void test_begin_recording() {
    const int env = draw_overhead_lean::parse_mode(std::getenv("RX_VK_PUSH_WORDS_BULK"));
    host = nullptr, push_words_bulk_mode = -1;
    push_words_bulk_begin_recording();
    CHECK(push_words_bulk_mode == env);
    Host h{[](const char* name, int e) { return g_ab_name = name, g_ab_env = e, g_ab; }};
    host = &h;
    for (int v : {0, 1, 2, 0, 7, -3}) {
        g_ab = v;
        push_words_bulk_begin_recording();
        CHECK(push_words_bulk_mode == std::clamp(v, 0, 2));
    }
    CHECK(g_ab_name && std::strcmp(g_ab_name, "RX_VK_PUSH_WORDS_BULK") == 0 && g_ab_env == env);
    host = nullptr, push_words_bulk_mode = 1;
}

// (built with BROKEN_BULK: words_store_all's header words wrong on purpose)
void test_modes_with_broken_bulk() {
    std::mt19937_64 rng(99);
    Pushed ps;
    std::vector<uint64_t> ref_words;
    std::vector<uint32_t> ref_at;
    int pushes = 0;
    for (int it = 0; it < 500; it++) {
        const Push p = random_push(rng);
        if (p.ws.empty()) continue;
        pushes++;
        reference(p.ws, ref_words, ref_at);
        push_words_bulk_mode = 0;   // (words_append's words)
        pushed_words_store(ps, p.ws);
        CHECK(ps.words == ref_words && ps.at == ref_at);
        const uint64_t before = push_words_mismatches;
        push_words_bulk_mode = 2;   // (words_append's words kept, and the broken bulk's seen to differ)
        pushed_words_store(ps, p.ws);
        CHECK(ps.words == ref_words && ps.at == ref_at);
        CHECK(push_words_mismatches == before + 1);
        push_words_bulk_mode = 1;   // (the bulk words: here the broken ones)
        pushed_words_store(ps, p.ws);
        CHECK(ps.words != ref_words);
    }
    CHECK(pushes > 400);
    push_words_bulk_mode = 1;
}

// Market center's pushes, roughly: ~8.8 writes, uniform buffers alone, a storage buffer or two, combined images
Push market_push(std::mt19937_64& rng) {
    Push p;
    const int nubo = 3 + (int)(rng() % 3), nssbo = (int)(rng() % 3), nimg = 2 + (int)(rng() % 4);
    const int n = nubo + nssbo + nimg;
    p.ws.resize((size_t)n), p.bufs.resize((size_t)n), p.imgs.resize((size_t)n), p.views.resize((size_t)n);
    for (int i = 0; i < n; i++) {
        VkWriteDescriptorSet& w = p.ws[(size_t)i];
        w = {};
        w.dstBinding = (uint32_t)i, w.descriptorCount = 1;
        if (i < nubo + nssbo) {
            w.descriptorType = i < nubo ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            p.bufs[(size_t)i].push_back({handle<VkBuffer>(rng() | 1), rng() & 0xffff00, 256});
            w.pBufferInfo = p.bufs[(size_t)i].data();
        } else {
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            p.imgs[(size_t)i].push_back({handle<VkSampler>(rng()), handle<VkImageView>(rng()), VK_IMAGE_LAYOUT_GENERAL});
            w.pImageInfo = p.imgs[(size_t)i].data();
        }
    }
    return p;
}

void timing() {
    std::mt19937_64 rng(7);
    std::vector<Push> pushes;
    for (int i = 0; i < 1024; i++) pushes.push_back(market_push(rng));
    Pushed ps;
    uint64_t sink = 0;
    double best[2] = {1e30, 1e30};
    for (int round = 0; round < 7; round++) {
        for (int mode = 0; mode < 2; mode++) {
            push_words_bulk_mode = mode;
            const auto t0 = std::chrono::steady_clock::now();
            for (int rep = 0; rep < 100; rep++)
                for (const Push& p : pushes) pushed_words_store(ps, p.ws), sink += ps.words[ps.at.back()];
            const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() /
                              (100.0 * (double)pushes.size());
            best[mode] = std::min(best[mode], ns);
        }
    }
    push_words_bulk_mode = 1;
    std::printf("timing (%zu-push loop, best of 7): reference %.1f ns a push, bulk %.1f ns (%.2fx)%s\n", pushes.size(),
                best[0], best[1], best[0] / best[1], sink == 42 ? " " : "");
}
} // namespace

int main() {
#ifdef BROKEN_BULK
    test_modes_with_broken_bulk();
    if (g_fail) return std::printf("%d failure(s)\n", g_fail), 1;
    std::printf("PASS: with words_store_all broken, =0 and =check keep words_append's words and =check sees each difference\n");
#else
    test_words_of();   // (first: words_store_all sizes its words by it, so a wrong count writes past them)
    if (g_fail) return std::printf("%d failure(s)\n", g_fail), 1;
    test_fixed();
    test_random();
    test_modes();
    test_begin_recording();
    if (g_fail) return std::printf("%d failure(s)\n", g_fail), 1;
    timing();
    std::printf("PASS: words_store_all and pushed_words_store keep words_append's words\n");
#endif
    return 0;
}
"""


def check_source_wiring():
    switches = (ROOT / "gpu" / "vk" / "switches.def").read_text(encoding="utf-8")
    if "SW(RX_VK_PUSH_WORDS_BULK," not in switches:
        fail("gpu/vk/switches.def is missing RX_VK_PUSH_WORDS_BULK")
    hos_ab = (ROOT / "tests" / "test_hos_ab.py").read_text(encoding="utf-8")
    if '"RX_VK_PUSH_WORDS_BULK": "gpu/vk/vk_draw.cpp"' not in hos_ab:
        fail("tests/test_hos_ab.py WIRED is missing RX_VK_PUSH_WORDS_BULK")
    vk_draw = (ROOT / "gpu" / "vk" / "vk_draw.cpp").read_text(encoding="utf-8")
    key = (ROOT / "gpu" / "vk" / "draw_key.h").read_text(encoding="utf-8")
    if '#include "draw_key.h"' not in vk_draw:
        fail("vk_draw.cpp does not include draw_key.h: what runs here is not what a draw runs")
    if "void words_store_all(" not in key or "void words_store_all(" in vk_draw:
        fail("draw_key.h is not the one place that defines words_store_all")
    if "push_words_bulk_begin_recording();" not in block(vk_draw, "void draw_begin_recording("):
        fail("draw_begin_recording() does not call push_words_bulk_begin_recording()")
    lean = block(vk_draw, "bool bind_descriptors_lean(")
    full = lean[: lean.index("static const bool ub_every")]
    if "pushed_words_store(ps, wr.writes);" not in full or "words_append(" in full:
        fail("bind_descriptors_lean()'s full push does not remember its words through pushed_words_store")
    for rel in ("gpu/vk/vk_shader.cpp", "gpu/vk/vk_bank.cpp", "gpu/vk/vk_state.h"):   # (the shader-cache stamp's files)
        if "words_store_all" in (ROOT / rel).read_text(encoding="utf-8"):
            fail(rel + " is in the shader-cache stamp and must not hold the switch")


def cut_pieces():
    vk_draw = (ROOT / "gpu" / "vk" / "vk_draw.cpp").read_text(encoding="utf-8")
    return {
        "@PUSHED@": block(vk_draw, "struct Pushed {"),
        "@BEGIN@": block(vk_draw, "void push_words_bulk_begin_recording("),
        "@CHECK@": block(vk_draw, "void push_words_bulk_check("),
        "@STORE@": block(vk_draw, "inline void pushed_words_store("),
    }


def compile_and_run(cxx, headers, hdr_dir, tmp, name, pieces, broken=False):
    text = HARNESS
    for k, v in pieces.items():
        text = text.replace(k, v)
    cpp = Path(tmp) / f"{name}.cpp"
    exe = Path(tmp) / (f"{name}.exe" if os.name == "nt" else name)
    cpp.write_text(text, encoding="utf-8")
    # (hdr_dir first: the draw_key.h under test; gpu/vk then holds what it includes, ../render/nvn_api.h)
    cmd = [cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-Wno-unused-function",
           *(["-DBROKEN_BULK"] if broken else []),
           "-I", str(hdr_dir), "-I", str(ROOT / "gpu" / "vk"), "-I", str(headers), str(cpp), "-o", str(exe)]
    c = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
    if c.returncode != 0:
        return "compile", f"compile failed ({cxx}):\n{c.stdout}\n{c.stderr}"
    r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        return "run", f"run failed (status {r.returncode}):\n{r.stdout}\n{r.stderr}"
    return "pass", r.stdout.strip()


def write_header(d, text):
    """draw_key.h in d, a folder named apart from the programs (tmp/<name> where a program has no .exe)"""
    d.mkdir()
    (d / "draw_key.h").write_text(text, encoding="utf-8")
    return d


def both_builds(cxx, headers, tmp, name, key, pieces, broken_too):
    """The plain build over key, then (broken_too) the one over key with words_store_all broken: the first that does not
    pass, or the plain build's output"""
    plain = compile_and_run(cxx, headers, write_header(Path(tmp) / (name + "_h"), key), tmp, name, pieces)
    if plain[0] != "pass" or not broken_too:
        return plain
    if key.count(BROKEN_BULK[0]) != 1:
        fail("BROKEN_BULK's anchor is not in gpu/vk/draw_key.h once")
    broken = key.replace(*BROKEN_BULK)
    res = compile_and_run(cxx, headers, write_header(Path(tmp) / (name + "_broken_h"), broken), tmp, name + "_broken", pieces,
                          broken=True)
    return res if res[0] != "pass" else plain


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default=os.environ.get("CXX") or "clang++")   # (run_all.py passes its own)
    p.add_argument("--headers", type=Path, required=True)
    a = p.parse_args()
    cxx = shutil.which(a.cxx) or a.cxx
    check_source_wiring()
    key = (ROOT / "gpu" / "vk" / "draw_key.h").read_text(encoding="utf-8")
    pieces = cut_pieces()
    with tempfile.TemporaryDirectory(prefix="push-words-bulk-") as tmp:
        status, msg = both_builds(cxx, a.headers, tmp, "good", key, pieces, True)
        if status != "pass":
            fail(msg)
        print(msg)
        for i, (label, where, old, new) in enumerate(MUST_FAIL):
            hdr, mut = key, dict(pieces)
            if where == "h":
                if key.count(old) != 1:
                    fail(f"MUST_FAIL '{label}': anchor not found once in gpu/vk/draw_key.h")
                hdr = key.replace(old, new, 1)
            else:
                holding = [k for k, v in pieces.items() if v.count(old) == 1]
                if len(holding) != 1:
                    fail(f"MUST_FAIL '{label}': anchor not found once in the functions cut from gpu/vk/vk_draw.cpp")
                mut[holding[0]] = pieces[holding[0]].replace(old, new, 1)
            # (a broken header is run plainly; a broken function also over the broken bulk, where a mode's path shows)
            m_status, m_msg = both_builds(cxx, a.headers, tmp, f"mut_{i}", hdr, mut, where == "cpp")
            if m_status == "pass":
                fail(f"MUST_FAIL '{label}' passed: no check caught it")
            if m_status == "compile":   # (a variant that does not build proves nothing about the checks)
                fail(f"MUST_FAIL '{label}' does not compile:\n{m_msg}")
            if "FAIL(" not in m_msg:   # (a crash is not a check catching it)
                fail(f"MUST_FAIL '{label}' stopped without a failed check:\n{m_msg}")
        print(f"all {len(MUST_FAIL)} MUST_FAIL variants caught")
    print("PASS: RX_VK_PUSH_WORDS_BULK verified")


if __name__ == "__main__":
    main()
