// The pushed descriptors' remembered words (draw_key.h words_*, vk_draw.cpp Pushed and pushed_words_store, cut): kept in one
// vector, compared in place; RX_VK_PUSH_WORDS_BULK sizes them once (words_store_all) with words_append's words bit for bit, 0
// and =check keep words_append's, HOS_AB flips it. "bad" is built over a words_store_all broken on purpose.
#include "check.h"
#include <algorithm>
#include <random>
#include <vulkan/vulkan_core.h>
#include "gpu/vk/draw_overhead_lean.h"
namespace mkwvk {
int g_logged_mismatch = 0;
void logf(const char* f, ...) { g_logged_mismatch += std::strstr(f, "mismatch:") != nullptr; }
int g_ab = 1, g_ab_env = -1;
const char* g_ab_name = nullptr;
struct Host { int (*ab_value)(const char* name, int env); };
Host* host = nullptr;
int push_words_bulk_mode = 1;
uint64_t push_words_checks = 0, push_words_mismatches = 0;
namespace good {
#include "cut/push_words_key.inc"
#include "cut/push_words_pushed.inc"
;
#include "cut/push_words_draw.inc"
}
namespace bad {
#include "cut/push_words_key_broken.inc"
#include "cut/push_words_pushed.inc"
;
#include "cut/push_words_draw.inc"
}
}   // namespace mkwvk
using namespace mkwvk;
using namespace mkwvk::good;
template <typename T> T handle(uint64_t v) { return (T)(uintptr_t)v; }
static void reference(const std::vector<VkWriteDescriptorSet>& ws, std::vector<uint64_t>& words, std::vector<uint32_t>& at) {
    words.clear(), at.clear();
    for (const VkWriteDescriptorSet& w : ws) at.push_back((uint32_t)words.size()), good::words_append(w, words);
}
struct Push {
    std::vector<VkWriteDescriptorSet> ws;
    std::vector<std::vector<VkDescriptorBufferInfo>> bufs;
    std::vector<std::vector<VkDescriptorImageInfo>> imgs;
    std::vector<std::vector<VkBufferView>> views;
};
static Push random_push(std::mt19937_64& rng) {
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
        const int r = (int)(rng() % 10);
        const int mask = r < 6 ? 1 << (r % 3) : r == 6 ? 0 : (int)(rng() % 8);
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

TEST_CASE("words_of counts what words_append adds, for every kind of write") {
    std::mt19937_64 rng(0x30f);
    int kinds = 0;   // (1 buffers, 2 images, 4 texel views, 8 no pointer, 16 a mix, each with a count; 32 a zero count)
    std::vector<uint64_t> one;
    for (int it = 0; it < 5000; it++) {
        const Push p = random_push(rng);
        for (const VkWriteDescriptorSet& w : p.ws) {
            one.clear(), words_append(w, one);
            CHECK(words_of(w) == one.size());
            const int mask = (w.pBufferInfo ? 1 : 0) | (w.pImageInfo ? 2 : 0) | (w.pTexelBufferView ? 4 : 0);
            kinds |= w.descriptorCount == 0 ? 32 : mask == 0 ? 8 : (mask & (mask - 1)) ? 16 : mask;
        }
    }
    CHECK(kinds == 63);
}

TEST_CASE("words_store_all over words left from before: a fixed push") {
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
    CHECK((words.empty() && at.empty()));
}

TEST_CASE("20,000 random pushes: the bulk words are words_append's, and words_same_store keeps each") {
    std::mt19937_64 rng(0x5eed1205);
    std::vector<uint64_t> words, ref_words;
    std::vector<uint32_t> at, ref_at;
    int compared = 0;
    for (int it = 0; it < 20000; it++) {
        const Push p = random_push(rng);
        words.resize(rng() % 300), at.resize(rng() % 90);
        for (uint64_t& v : words) v = rng();
        for (uint32_t& v : at) v = (uint32_t)rng();
        words_store_all(p.ws.data(), p.ws.size(), words, at);
        reference(p.ws, ref_words, ref_at);
        CHECK(words == ref_words);
        CHECK(at == ref_at);
        if (words != ref_words || at != ref_at) break;
        for (size_t i = 0; i < p.ws.size(); i++) {
            uint64_t* end = words.data() + (i + 1 < at.size() ? at[i + 1] : words.size());
            CHECK(words_same_store(p.ws[i], words.data() + at[i], end) == 1);
        }
        CHECK(words == ref_words);
        compared++;
    }
    CHECK(compared == 20000);
}

TEST_CASE("pushed_words_store at 0, 1 and =check, flipped between pushes") {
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
    CHECK((push_words_mismatches == 0 && g_logged_mismatch == 0));
    Push q = random_push(rng);
    while (q.ws.size() < 2) q = random_push(rng);
    push_words_bulk_mode = 0;
    pushed_words_store(ps, q.ws);
    ps.words[0] ^= 1;
    push_words_bulk_check(ps, q.ws);
    CHECK((push_words_mismatches == 1 && g_logged_mismatch == 1));
    pushed_words_store(ps, q.ws);
    ps.at[1]++;
    push_words_bulk_check(ps, q.ws);
    CHECK((push_words_mismatches == 2 && g_logged_mismatch == 2));
    push_words_bulk_mode = 1;
}

TEST_CASE("HOS_AB's value for the switch at each recording, clamped") {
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
    CHECK((g_ab_name && std::strcmp(g_ab_name, "RX_VK_PUSH_WORDS_BULK") == 0 && g_ab_env == env));
    host = nullptr, push_words_bulk_mode = 1;
}

TEST_CASE("over a broken words_store_all, each mode takes the path it names") {
    std::mt19937_64 rng(99);
    bad::Pushed ps;
    std::vector<uint64_t> ref_words;
    std::vector<uint32_t> ref_at;
    int pushes = 0;
    for (int it = 0; it < 500; it++) {
        const Push p = random_push(rng);
        if (p.ws.empty()) continue;
        pushes++;
        reference(p.ws, ref_words, ref_at);
        push_words_bulk_mode = 0;   // (words_append's words)
        bad::pushed_words_store(ps, p.ws);
        CHECK((ps.words == ref_words && ps.at == ref_at));
        const uint64_t before = push_words_mismatches;
        push_words_bulk_mode = 2;   // (words_append's words kept, and the broken bulk's seen to differ)
        bad::pushed_words_store(ps, p.ws);
        CHECK((ps.words == ref_words && ps.at == ref_at));
        CHECK(push_words_mismatches == before + 1);
        push_words_bulk_mode = 1;   // (the bulk words: here the broken ones)
        bad::pushed_words_store(ps, p.ws);
        CHECK(ps.words != ref_words);
    }
    CHECK(pushes > 400);
    push_words_bulk_mode = 1;
}

TEST_CASE("words_same_store finds the write that changed, and keeps it") {
    VkDescriptorBufferInfo b[2] = {{handle<VkBuffer>(1), 2, 3}, {handle<VkBuffer>(4), 5, 6}};
    VkDescriptorImageInfo i[1] = {{handle<VkSampler>(7), handle<VkImageView>(8), (VkImageLayout)1}};
    VkBufferView t[1] = {handle<VkBufferView>(9)};
    VkWriteDescriptorSet w[3] = {};
    w[0].descriptorCount = 2, w[0].descriptorType = (VkDescriptorType)6, w[0].pBufferInfo = b;
    w[1].dstBinding = 1, w[1].descriptorCount = 1, w[1].descriptorType = (VkDescriptorType)1, w[1].pImageInfo = i;
    w[2].dstBinding = 2, w[2].descriptorCount = 1, w[2].descriptorType = (VkDescriptorType)4, w[2].pTexelBufferView = t;
    std::vector<uint64_t> words;
    std::vector<uint32_t> at;
    words_store_all(w, 3, words, at);
    auto same = [&](int k) { return words_same_store(w[k], words.data() + at[k], words.data() + (k < 2 ? at[k + 1] : words.size())); };
    for (int k = 0; k < 3; k++) CHECK(same(k) == 1);
    b[1].range = 60;
    CHECK(same(0) == 0);
    CHECK(same(0) == 1);
    CHECK((same(1) == 1 && same(2) == 1));
    i[0].imageView = handle<VkImageView>(80);
    CHECK((same(1) == 0 && same(1) == 1));
    t[0] = handle<VkBufferView>(90);
    CHECK((same(2) == 0 && same(2) == 1));
    CHECK((words[at[0] + 6] == 60 && words[at[1] + 2] == 80 && words[at[2] + 1] == 90 && words.size() == 12));
    w[0].descriptorCount = 1;   // not the write the words were made for: refused, nothing touched
    const std::vector<uint64_t> before = words;
    CHECK((same(0) == -1 && words == before));
}
