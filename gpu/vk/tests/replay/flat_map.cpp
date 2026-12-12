// FlatMap (gpu/vk/flat_map.h), behind the replay's per-draw caches (handle_hits, picks, a thread's pipelines), answers as
// std::unordered_map did on keys shaped like the replay's, through growth and clears; texture_view_of, built over each,
// makes the same views, asks its stubs the same things in the same order.
#include "check.h"
#include "source_text.h"
#include "std_all.h"
#include <random>
#include <utility>
#include "flat_map.h"
#include "compat/longshot_env.h"   // (env_on, env_value_off: RX_VK_LOG_HITS, RX_VK_EXACT_STALE)

typedef struct VkImageView_T* VkImageView;
enum VkImageViewType { VK_IMAGE_VIEW_TYPE_1D, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_VIEW_TYPE_3D, VK_IMAGE_VIEW_TYPE_CUBE };
enum VkFormat { VK_FORMAT_UNDEFINED = 0, VK_FORMAT_R8G8B8A8_UNORM = 37, VK_FORMAT_R32_UINT = 98 };
#define VK_NULL_HANDLE nullptr
enum class ViewUse { Sample, Attachment, Storage };
struct Texture { uint32_t id; };   // (its creation number, as vk_texture.h's)
struct nvn_tex {
    struct { int target, format; uint32_t width, height, depth, levels; } d;
    uint64_t gpu;
};
struct nvn_view { bool set_format, set_target; int format, target; uint32_t level; };

std::string trace;   // what the stubs were asked, in order
uint32_t versions[4096];
uint64_t destroy_gen = 1;
uint32_t epoch = 1;
Texture textures[4096];
void note(const char* what, uint64_t a, uint64_t b = 0) {
    char line[96];
    snprintf(line, sizeof line, "%s %llx %llx;", what, (unsigned long long)a, (unsigned long long)b);
    trace += line;
}
uint32_t texture_slot_version(int id) { return versions[id & 4095]; }
uint64_t texture_destroy_generation() { return destroy_gen; }
uint64_t texture_pack_generation() { return 1; }   // (no texture pack: vk_texture.cpp's, which never moves then)
uint32_t texture_epoch() { return epoch; }
// (RX_VK_EXACT_STALE: whether the texture a handle resolved to is still there since that generation; either answer, in
// the trace, so both maps must ask it alike)
bool texture_still_resolved(uint32_t id, uint64_t since, uint64_t now) {
    note("still_resolved", id, since << 32 | now);
    return (id + since + now) % 3 != 0;
}
void logf(const char*, ...) {}
bool texture_touch_quick(Texture* t, bool sampling) {
    note("touch_quick", (uint64_t)t->id, sampling);
    return (t->id + epoch) % 3 != 0;
}
void texture_touch(Texture* t, bool sampling) { note("touch", (uint64_t)t->id, sampling); }
bool texture_of(int id, nvn_tex* t, nvn_view* v, bool* has_view) {
    note("texture_of", (uint64_t)id, versions[id & 4095]);
    if (id % 17 == 0) return false;
    *t = {};
    t->d.width = 64, t->gpu = (uint64_t)id << 12;
    *v = {};
    v->level = id % 4;
    *has_view = id % 2;
    return true;
}
Texture* texture_get(const nvn_tex* t, bool for_sampling) {
    note("texture_get", t->gpu, for_sampling);
    const uint64_t id = t->gpu >> 12;
    if (id % 13 == 0) return nullptr;
    textures[id & 4095].id = (uint32_t)id;
    return &textures[id & 4095];
}
VkImageView texture_view(Texture* tex, const nvn_tex*, const nvn_view* v, VkImageViewType want, ViewUse use, VkFormat* last,
                         VkFormat storage_as) {
    note("texture_view", (uint64_t)tex->id, (uint64_t)want << 8 | (uint64_t)use << 4 | (v != nullptr));
    *last = storage_as;
    if ((tex->id + (int)want) % 11 == 0) return VK_NULL_HANDLE;
    return (VkImageView)(uintptr_t)(((uint64_t)tex->id << 16 | (uint64_t)want << 8 | (uint64_t)use << 4) + destroy_gen * 0x1000000 +
                                    (uint64_t)storage_as * 0x100000000ull + versions[tex->id & 4095] * 0x10000000000ull);
}
uint32_t view_level(const nvn_view* v) { return v->level; }
uint32_t image_level(Texture*, uint32_t level) { return level + 1; }
namespace old_impl {
template <class K, class V> using FlatMap = std::unordered_map<K, V>;
VkFormat last_view_format = VK_FORMAT_UNDEFINED;
#include "cut/flat_texture_view_of.inc"
}
namespace new_impl {
VkFormat last_view_format = VK_FORMAT_UNDEFINED;
#include "cut/flat_texture_view_of.inc"
}

template <class A, class B>
void same_maps(A& a, B& b, uint64_t key, int line) {
    auto x = a.find(key);
    auto y = b.find(key);
    if ((x == a.end()) != (y == b.end()) || a.size() != b.size()) {
        FAIL("maps differ at key ", key, " (line ", line, ")");
    }
    if (x != a.end() && !(x->second == y->second)) {
        FAIL("values differ at key ", key, " (line ", line, ")");
    }
}

struct Pick {
    const void* p = nullptr;
    std::vector<uint32_t> handles;
    bool operator==(const Pick& o) const { return p == o.p && handles == o.handles; }
};

template <class V, class Make>
void map_against_std(std::mt19937_64& r, uint64_t (*key)(std::mt19937_64&), Make make, size_t cap, int ops) {
    std::unordered_map<uint64_t, V> a;
    FlatMap<uint64_t, V> b;
    for (int i = 0; i < ops; i++) {
        const uint64_t k = key(r);
        switch (r() % 8) {
        case 0: case 1: case 2:
            same_maps(a, b, k, __LINE__);
            break;
        case 3: {   // (texture_view_of: a search, then the entry written whether it was there or not)
            const V v = make(r);
            a[k] = v, b[k] = v;
            break;
        }
        case 4: {   // (program_for: the entry made empty on a miss, then filled in through the reference)
            V& x = a[k];
            V& y = b[k];
            REQUIRE_MESSAGE(x == y, "operator[] differs");
            const V v = make(r);
            x = v, y = v;
            break;
        }
        default: {
            auto x = a.find(k);
            auto y = b.find(k);
            if (x != a.end() && y != b.end()) {
                const V v = make(r);
                x->second = v, y->second = v;
            }
            break;
        }
        }
        if (a.size() > cap) a.clear();
        if (b.size() > cap) (i & 1 ? b.clear() : b.reset());   // (either empties it: reset keeps the array)
        same_maps(a, b, k, __LINE__);
    }
    REQUIRE_MESSAGE(a.size() == b.size(), "sizes differ");
    for (const auto& [k, v] : a) same_maps(a, b, k, __LINE__);
}

uint64_t texture_key(std::mt19937_64& r) {
    return (r() % 3000) | (r() % 8) << 20 | (r() % 3) << 28 | (uint64_t)(r() % 4 ? 0 : 37 + r() % 70) << 32;
}
uint64_t hash_key(std::mt19937_64& r) { return r() % 4 ? (r() % 900) * 0x9E3779B97F4A7C15ull ^ 0x5EED : r(); }
uint64_t slot_key(std::mt19937_64& r) { return r() % 4096; }
uint64_t dense_key(std::mt19937_64& r) { return r() % 2 ? r() % 64 : (r() % 64) << 40; }   // (the same low bits)

TEST_CASE("FlatMap answers as std::unordered_map, and texture_view_of the same over either") {
    std::mt19937_64 r(2107);
    {   // (clear gives a big array back; reset, as c1_at's at every recording's start, keeps it and empties it)
        FlatMap<uintptr_t, int> m;
        for (uintptr_t i = 1; i <= 10000; i++) m[i << 8] = (int)i;
        const size_t big = m.capacity();
        m.reset();
        CHECK_MESSAGE(!(m.size() || m.capacity() != big || m.find(5 << 8)), "reset did not empty and keep");
        for (uintptr_t i = 1; i <= 10000; i++) m[i << 8] = (int)i + 1;
        CHECK_MESSAGE(!(m.capacity() != big || m.find(77 << 8)->second != 78), "refilled after reset: wrong");
        m.clear();
        CHECK_MESSAGE(!(m.size() || m.capacity() || m.find(5 << 8)), "clear kept a big array");
        m[3] = 4;
        m.clear();
        CHECK_MESSAGE(m.capacity() == 16, "clear gave a small array back");
    }
    map_against_std<uint64_t>(r, texture_key, [](std::mt19937_64& g) { return g(); }, 2048, 400000);
    map_against_std<uint64_t>(r, hash_key, [](std::mt19937_64& g) { return g(); }, 1 << 30, 200000);
    map_against_std<std::pair<uint32_t, uint8_t>>(r, slot_key, [](std::mt19937_64& g) {
        return std::pair<uint32_t, uint8_t>((uint32_t)g(), (uint8_t)g());
    }, 1 << 30, 200000);
    map_against_std<uint64_t>(r, dense_key, [](std::mt19937_64& g) { return g(); }, 1 << 30, 100000);
    map_against_std<Pick>(r, hash_key, [](std::mt19937_64& g) {
        Pick p;
        p.p = (const void*)(uintptr_t)(g() % 50 * 16);
        for (int i = (int)(g() % 6); i > 0; i--) p.handles.push_back((uint32_t)g());
        return p;
    }, 600, 200000);

    // the replay's own code, over each map
    for (int step = 0; step < 300000; step++) {
        const uint64_t what = r() % 1000;
        if (what < 6) {
            versions[r() % 4096]++;
        } else if (what < 8) {
            destroy_gen++;
        } else if (what < 12) {
            epoch++;
            if (old_impl::handle_hits().size() > 1024) old_impl::handle_hits().clear();
            if (new_impl::handle_hits().size() > 1024) new_impl::handle_hits().clear();
        } else {
            const uint32_t handle = (uint32_t)(r() % 3000 + 1) | (uint32_t)(r() % 8) << 20;
            const VkImageViewType want = (VkImageViewType)(r() % 4);
            const ViewUse use = (ViewUse)(r() % 3);
            const VkFormat as = r() % 4 ? VK_FORMAT_UNDEFINED : VK_FORMAT_R32_UINT;
            Texture* ta = nullptr;
            Texture* tb = nullptr;
            uint32_t la = 7, lb = 7;
            trace.clear();
            const VkImageView va = old_impl::texture_view_of(handle, want, use, as, &ta, &la);
            const std::string sa = trace;
            trace.clear();
            const VkImageView vb = new_impl::texture_view_of(handle, want, use, as, &tb, &lb);
            if (va != vb || ta != tb || la != lb || sa != trace) {
                FAIL("texture_view_of(", handle, ") differs at step ", step, ": [", sa, "] against [", trace, "]");
            }
        }
    }
    CHECK(old_impl::handle_hits().size() == new_impl::handle_hits().size());
}
