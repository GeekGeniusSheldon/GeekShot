// The CPU's writes over a texture the GPU only cleared survive an upload that failed (gpu/vk/vk_texture.cpp texture_touch,
// its branch for a texture the GPU wrote and has not finalized: by default the one it only cleared, the game's font cache).
//
// The game clears its font cache on the GPU and writes the letters with the CPU as text appears; texture_touch uploads the
// pages the CPU wrote since upload_gen. With the VRAM or RAM full the upload can fail for want of staging memory. upload_gen
// moved on all the same, so those pages were never found again and the letters stayed missing until the game wrote them
// again. Checked here: a failed upload leaves upload_gen, waits 30 frames (frame 129 still skips, 130 retries) like the main
// path's retry, then uploads the pages; a texture no upload takes (upload_never) moves on as before, not tried forever; a
// virtual texture's page mapped anew, which texture_dirty reports once (it keeps the mapping it saw), is still taken by the
// retry. (What a later GPU write drops: drawn_page_map.cpp, with texture_written's own lines.)
#include "check.h"
#include "std_all.h"
#include <utility>

namespace mkwvk {
using Ranges = std::vector<std::pair<uint64_t, uint64_t>>;
struct Texture {
    uint32_t width = 64, height = 64, layers = 1, nvn_format = 0x25;
    uint64_t gpu = 0, guest_size = 0;
    bool gpu_written = false, released = false, only_cleared = false;
    uint64_t upload_gen = 0, gpu_gen = 0, retry_frame = 0;
    uint32_t checked_epoch = 0;
    Ranges retry_dirty;
    bool never = false;   // (stand-in: upload_never)
};
static void logf(const char*, ...) {}
static bool env_on(const char*) { return false; }
static uint32_t epoch = 1;
static uint64_t frame_no = 1, mem_gen = 100;
static uint64_t memory_generation() { return mem_gen; }
// the CPU wrote [0x1000, 0x2000) of the texture at generation cpu_gen; a virtual texture's page [0x3000, 0x4000) mapped
// anew is reported once, by the scan that notes the new mapping (texture_dirty keeps the mapping it saw)
static uint64_t cpu_gen = 0;
static bool remap_pending = false;
static bool texture_dirty(Texture&, uint64_t gen, Ranges& out) {
    out.clear();
    if (cpu_gen && cpu_gen >= gen) out.push_back({0x1000, 0x2000});
    if (remap_pending) out.push_back({0x3000, 0x4000}), remap_pending = false;
    return !out.empty();
}
static bool upload_ok = true;
static int uploads = 0;
static Ranges uploaded;   // (what the last upload that went through took)
static bool upload(Texture& t, const Ranges* dirty) {
    if (!dirty || dirty->empty()) return true;
    if (!upload_ok || t.never) return false;
    ++uploads;
    uploaded = *dirty;
    return true;
}
static bool upload_never(const Texture& t) { return t.never; }

static Texture* touch_written(Texture* tex) {
#include "cut/cleared_touch.inc"
    return tex;
}
static void frame(Texture& t, uint32_t e, uint64_t f, uint64_t g) {
    epoch = e, frame_no = f, mem_gen = g;
    touch_written(&t);
}
}  // namespace mkwvk

using namespace mkwvk;

TEST_CASE("a failed upload over a cleared texture is retried after exactly 30 frames") {
    Texture t;
    t.gpu = 0x40000000ull, t.guest_size = 0x10000, t.gpu_written = true, t.only_cleared = true, t.gpu_gen = 50;
    cpu_gen = 90;   // (a page of letters the CPU wrote after the GPU's clear)
    remap_pending = false, uploads = 0;
    upload_ok = false;   // (no staging memory)
    frame(t, 10, 100, 101);
    CHECK(uploads == 0);
    upload_ok = true;
    frame(t, 11, 101, 102);
    CHECK(uploads == 0);
    frame(t, 12, 129, 103);   // (one frame short of the wait)
    CHECK(uploads == 0);
    frame(t, 13, 130, 104);   // (30 frames on: the page is found again and uploaded)
    CHECK(uploads == 1);
    CHECK(t.upload_gen == 104);
    frame(t, 14, 131, 105);   // (once taken, not again)
    CHECK(uploads == 1);
}

TEST_CASE("a texture no upload takes moves on, not tried forever") {
    Texture t;
    t.gpu = 0x50000000ull, t.guest_size = 0x10000, t.gpu_written = true, t.only_cleared = true, t.gpu_gen = 50;
    t.never = true;
    cpu_gen = 90;
    remap_pending = false, uploads = 0;
    upload_ok = true;
    frame(t, 20, 200, 201);
    CHECK((t.upload_gen == 201 && t.retry_frame == 0));
}

TEST_CASE("a page mapped anew over a failed upload is still taken by the retry") {
    Texture t;
    t.gpu = 0x10000000000ull, t.guest_size = 0x10000, t.gpu_written = true, t.only_cleared = true, t.gpu_gen = 50;
    cpu_gen = 0;   // (no CPU write: a page mapped anew over memory that already holds the letters)
    remap_pending = true, uploads = 0;
    upload_ok = false;
    frame(t, 40, 400, 401);
    CHECK(uploads == 0);
    upload_ok = true;
    frame(t, 41, 429, 402);   // (one frame short of the wait)
    CHECK(uploads == 0);
    frame(t, 42, 430, 403);   // (the remapped page is taken, though the scan no longer reports it)
    CHECK(uploads == 1);
    REQUIRE(uploaded.size() == 1);
    CHECK((uploaded[0].first == 0x3000 && uploaded[0].second == 0x4000));
    CHECK(t.retry_dirty.empty());
    frame(t, 43, 431, 404);   // (and not again)
    CHECK(uploads == 1);
}
