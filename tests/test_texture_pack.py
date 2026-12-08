"""Texture packs replaced at upload, the renderer's side (gpu/vk/texture_pack.h; docs/dev/reference/architecture.md#texture-packs-replace-at-upload).

Compiles and runs tests/test_texture_pack.cpp: the two-stage lookup (a signature for each replaced size near the storage's,
the full XXH64 only on a candidate, an ASTC upload's own hash used as it is, S5's slack), the override's lifetime (it goes
when the GPU writes the texture or its storage is uploaded again; only a sampled view of the whole texture takes it) and the
cache of the pack's images. Then vk_texture.cpp's pack_attach, pack_detach, pack_format and pack_components, cut out as they
are, and the same numbers four ways (the header's full hash and signature, texture_ahead's signature, reuse_upload's blocks
hash) on the same bytes, across a 64 MB piece. Then the call sites in vk_texture.cpp, vk_draw.cpp, vk_api.h and
host/rx_backend.c, by their text. No game data: every byte here is made up. (The game side's numbers for a pack's
textures are game/crates/longshot-game's, checked there.)

    python -I tests/test_texture_pack.py [--cxx g++]
"""
import argparse
import os
import random
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block, between
from vk_host_members import api_version, host_members, host_sets, host_table, in_order

ROOT = Path(__file__).resolve().parents[1]

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

LIFETIME = r"""
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>
#include "texture_pack.h"
using namespace mkwvk;
// (the Vulkan and NVN names the cut code uses, with Vulkan's values: the ASTC formats' sRGB ones are the odd ones after 4x4)
enum VkFormat {
    VK_FORMAT_UNDEFINED = 0, VK_FORMAT_R4G4B4A4_UNORM_PACK16 = 2, VK_FORMAT_R5G6B5_UNORM_PACK16 = 4,
    VK_FORMAT_B5G6R5_UNORM_PACK16 = 5, VK_FORMAT_A1R5G5B5_UNORM_PACK16 = 8, VK_FORMAT_R8_UNORM = 9, VK_FORMAT_R8G8_UNORM = 16,
    VK_FORMAT_R8G8B8A8_UNORM = 37, VK_FORMAT_R8G8B8A8_SRGB = 43, VK_FORMAT_B8G8R8A8_UNORM = 44, VK_FORMAT_B8G8R8A8_SRGB = 50,
    VK_FORMAT_A8B8G8R8_UNORM_PACK32 = 51, VK_FORMAT_A8B8G8R8_SRGB_PACK32 = 57, VK_FORMAT_A2B10G10R10_UNORM_PACK32 = 64,
    VK_FORMAT_R8_UINT = 13, VK_FORMAT_R16G16B16A16_SFLOAT = 97, VK_FORMAT_D32_SFLOAT = 126,
    VK_FORMAT_BC1_RGB_UNORM_BLOCK = 131, VK_FORMAT_BC1_RGB_SRGB_BLOCK = 132, VK_FORMAT_BC1_RGBA_UNORM_BLOCK = 133,
    VK_FORMAT_BC1_RGBA_SRGB_BLOCK = 134, VK_FORMAT_BC2_UNORM_BLOCK = 135, VK_FORMAT_BC2_SRGB_BLOCK = 136,
    VK_FORMAT_BC3_UNORM_BLOCK = 137, VK_FORMAT_BC3_SRGB_BLOCK = 138, VK_FORMAT_BC4_UNORM_BLOCK = 139,
    VK_FORMAT_BC4_SNORM_BLOCK = 140, VK_FORMAT_BC5_UNORM_BLOCK = 141, VK_FORMAT_BC6H_UFLOAT_BLOCK = 143,
    VK_FORMAT_BC7_UNORM_BLOCK = 145, VK_FORMAT_BC7_SRGB_BLOCK = 146, VK_FORMAT_ASTC_4x4_UNORM_BLOCK = 157,
    VK_FORMAT_ASTC_4x4_SRGB_BLOCK = 158, VK_FORMAT_ASTC_8x6_UNORM_BLOCK = 169, VK_FORMAT_ASTC_8x6_SRGB_BLOCK = 170,
    VK_FORMAT_ASTC_12x12_SRGB_BLOCK = 184, VK_FORMAT_A4B4G4R4_UNORM_PACK16 = 1000340001
};
enum VkComponentSwizzle { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ONE,
                          VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_A };
struct VkComponentMapping { VkComponentSwizzle r, g, b, a; };
enum { NVN_TEXTURE_SWIZZLE_ZERO, NVN_TEXTURE_SWIZZLE_ONE, NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B,
       NVN_TEXTURE_SWIZZLE_A };
struct PackImage {
    uint64_t hash = 0;
    int index = -1;
    std::atomic<int> state{0};
    int users = 0;
    uint64_t bytes = 0, last_frame = 0, last_value = 0;
    bool busy() const { return state == 0 || state == 1; }
};
struct Texture {
    PackImage* pack = nullptr;
    uint64_t last_value = 0, gpu = 0x1000;
    uint32_t id = 1;
    uint64_t guest_size = 0, bytes_hash = 0;   // (bytes_hash: stands for what its storage holds)
    bool uploaded = true, gpu_written = false;
    uint64_t pack_size = 0, pack_hash = 0, blocks_hash = 0;
    bool astc = false;
    // (where its storage is, for whether it still holds what was uploaded)
    struct Run { uint64_t off, guest, n; };
    uint64_t guest = 0, upload_gen = 0, buffer_wrote = 0;
    uint32_t runs_maps_gen = 0;
    std::vector<Run> runs;
    std::vector<uint64_t> page_map;
};
static std::vector<uint64_t> written;   // (guest addresses the CPU wrote since the upload)
bool memory_written_since(uint64_t guest, uint64_t, uint64_t) {
    return std::find(written.begin(), written.end(), guest) != written.end();
}
uint64_t gpu_wrote_into(const Texture& t) { return t.buffer_wrote; }
static int looked = 0;
std::mutex pack_mu;
texture_pack::Images<PackImage> pack_images;
std::deque<PackImage*> pack_queue;
std::condition_variable pack_cv;
std::atomic<uint64_t> pack_generation{1};
uint64_t rec_value = 0, frame_no = 0;
int64_t pack_dropped = 0, pack_attached = 0;
int logged = 0;
void logf(const char*, ...) { logged++; }
@@CUT@@
// ---- the packs changing while the game runs: the game side's list, and the textures looked up again ----
struct GameTextureReplacement { uint64_t hash, signature, size; const char *name, *mod_id; uint32_t id; };
static uint64_t game_generation = 0;
static std::vector<GameTextureReplacement> game_list;
struct Host {
    uint64_t (*game_texture_replacements_generation)();
    int (*game_texture_replacement)(int, GameTextureReplacement*);
    uint64_t (*gpu_guest)(uint64_t);
    uint32_t (*maps_generation)();
    uint32_t (*vmap_generation)();
};
static uint64_t mapped_at = 0x5000;   // (where a virtual pool's pages are mapped now)
static uint32_t maps = 0;
static Host host_stand{[] { return game_generation; },
                       [](int i, GameTextureReplacement* out) {
                           if ((size_t)i >= game_list.size()) return 0;
                           *out = game_list[i];
                           return 1;
                       },
                       [](uint64_t gpu) { return mapped_at + (gpu & 0xFFFFFF); },
                       []() { return maps; },
                       []() { return 0u; }};
static Host* host = &host_stand;
std::atomic<const texture_pack::Table*> pack_table_now{nullptr};
std::vector<std::unique_ptr<const texture_pack::Table>> pack_tables;
std::atomic<uint64_t> pack_seen{0};
std::atomic<bool> pack_any{false};
void pack_decode_thread() {}
bool pack_replaceable(const Texture&) { return true; }
// (the lookup stood in for by the texture's one number: the real two stages are test_texture_pack.cpp's)
const texture_pack::Table& pack_table();
const texture_pack::Wanted* pack_lookup(const Texture& tex, uint64_t total, uint64_t) {
    looked++;
    return pack_table().find(total, tex.bytes_hash);
}
void pack_attached_log(const Texture&, const texture_pack::Wanted&) {}
std::unordered_map<int, std::unique_ptr<Texture>> textures;
using Key = int;
std::deque<Key> pack_sweep;
bool pack_failed_stale = false;
constexpr int64_t kPackSweepNs = 1000000000;
@@SWAP@@
static int failures = 0;
static void expect(bool ok, const char* what) {
    if (!ok) std::printf("FAIL: %s\n", what), failures++;
}
static bool same(VkComponentMapping m, VkComponentSwizzle r, VkComponentSwizzle g, VkComponentSwizzle b, VkComponentSwizzle a) {
    return m.r == r && m.g == g && m.b == b && m.a == a;
}
int main() {
    // ---- attaching: one image per hash, decoded once, none for an image that could not be read ----
    Texture a, b, c;
    {
        std::lock_guard lk(pack_mu);
        expect(pack_attach(a, {7, 1, 100, 0}) && a.pack && a.pack->users == 1, "the first texture with those bytes gets an image");
        expect(pack_queue.size() == 1, "...queued for decoding");
        expect(pack_attach(b, {7, 1, 100, 0}) && b.pack == a.pack && a.pack->users == 2, "a second one shares it");
        expect(pack_queue.size() == 1, "...decoded once");
        a.pack->state = PACK_FAILED;
        expect(!pack_attach(c, {7, 1, 100, 0}) && !c.pack && a.pack->users == 2, "an image that could not be read: no override");
        a.pack->state = PACK_READY;
    }
    // ---- detaching: the image may still be read by what recorded it, and the resolved views go stale ----
    PackImage* img = a.pack;
    img->last_value = 5, a.last_value = 30, rec_value = 20, frame_no = 77;
    const uint64_t gen = pack_generation;
    pack_detach(a, "test");
    expect(!a.pack && img->users == 1, "detach: the texture lets go of it");
    expect(img->last_value == 30, "detach: the image lives as long as the texture's last use");
    expect(pack_generation != gen, "detach: the draws' resolved views go stale (else a freed image stays bound)");
    expect(img->last_frame == 77, "detach: stamped with the frame, for the oldest-first trim");
    b.last_value = 3;
    pack_detach(b, nullptr);
    expect(img->last_value == 30 && img->users == 0, "detach: never earlier than the recording now (rec_value) nor than before");
    rec_value = 40;
    PackImage* again = nullptr;
    {
        std::lock_guard lk(pack_mu);
        if (pack_attach(c, {7, 1, 100, 0})) again = c.pack;
    }
    pack_detach(c, nullptr);
    expect(again == img && img->last_value == 40, "detach: the recording that used it last");
    pack_detach(c, "twice");
    expect(img->users == 0, "detach without an override does nothing");

    // ---- the formats an override stands for, and how many channels each has ----
    struct { VkFormat f; int kind, channels; const char* what; } formats[] = {
        {VK_FORMAT_R8G8B8A8_UNORM, 1, 4, "RGBA8"}, {VK_FORMAT_R8G8B8A8_SRGB, 2, 4, "RGBA8 sRGB"},
        {VK_FORMAT_A1R5G5B5_UNORM_PACK16, 1, 4, "the 5-5-5-1 image"}, {VK_FORMAT_R5G6B5_UNORM_PACK16, 1, 3, "R5G6B5"},
        {VK_FORMAT_R8_UNORM, 1, 1, "R8"}, {VK_FORMAT_R8G8_UNORM, 1, 2, "RG8"}, {VK_FORMAT_BC4_UNORM_BLOCK, 1, 1, "BC4"},
        {VK_FORMAT_BC5_UNORM_BLOCK, 1, 2, "BC5"}, {VK_FORMAT_BC1_RGB_UNORM_BLOCK, 1, 3, "BC1 RGB"},
        {VK_FORMAT_BC1_RGB_SRGB_BLOCK, 2, 3, "BC1 RGB sRGB"}, {VK_FORMAT_BC3_SRGB_BLOCK, 2, 4, "BC3 sRGB"},
        {VK_FORMAT_BC7_UNORM_BLOCK, 1, 4, "BC7"}, {VK_FORMAT_ASTC_4x4_UNORM_BLOCK, 1, 4, "ASTC sampled natively"},
        {VK_FORMAT_ASTC_8x6_SRGB_BLOCK, 2, 4, "ASTC 8x6 sRGB"}, {VK_FORMAT_ASTC_12x12_SRGB_BLOCK, 2, 4, "ASTC 12x12 sRGB"},
        {VK_FORMAT_ASTC_8x6_UNORM_BLOCK, 1, 4, "ASTC 8x6"}, {VK_FORMAT_BC6H_UFLOAT_BLOCK, 0, 0, "BC6H (HDR)"},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 0, 0, "float"}, {VK_FORMAT_R8_UINT, 0, 0, "integer"},
        {VK_FORMAT_BC4_SNORM_BLOCK, 0, 0, "signed"}, {VK_FORMAT_D32_SFLOAT, 0, 0, "depth"},
    };
    for (const auto& x : formats) {
        const PackFormat pf = pack_format(x.f);
        if (pf.kind != x.kind || (x.kind && pf.channels != x.channels)) std::printf("FAIL: pack_format: %s\n", x.what), failures++;
    }
    // ---- the swizzle: the game's, on a plain RGBA image, the channels the format lacks reading as there ----
    const unsigned plain[4] = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A};
    using S = VkComponentSwizzle;
    const S R = VK_COMPONENT_SWIZZLE_R, G = VK_COMPONENT_SWIZZLE_G, B = VK_COMPONENT_SWIZZLE_B, A = VK_COMPONENT_SWIZZLE_A,
            Z = VK_COMPONENT_SWIZZLE_ZERO, O = VK_COMPONENT_SWIZZLE_ONE;
    expect(same(pack_components(plain, 4), R, G, B, A), "RGBA: as it is (red stays red, the 5-5-5 formats too)");
    expect(same(pack_components(plain, 3), R, G, B, O), "RGB (BC1, R5G6B5): alpha one");
    expect(same(pack_components(plain, 2), R, G, Z, O), "RG (BC5, RG8): blue zero, alpha one");
    expect(same(pack_components(plain, 1), R, Z, Z, O), "R (BC4, R8): green and blue zero, alpha one");
    const unsigned grey[4] = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_ONE};
    expect(same(pack_components(grey, 1), R, R, R, O), "a BC4 sampled as grey: the game's swizzle kept");
    const unsigned bgra[4] = {NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_ZERO};
    expect(same(pack_components(bgra, 4), B, G, R, Z), "a swizzle that swaps: the game's, on the pack's image");
    const unsigned alpha[4] = {NVN_TEXTURE_SWIZZLE_A, NVN_TEXTURE_SWIZZLE_A, NVN_TEXTURE_SWIZZLE_A, NVN_TEXTURE_SWIZZLE_A};
    expect(same(pack_components(alpha, 3), O, O, O, O), "the alpha of an RGB format reads one");
    // ---- no pack: the game side is not even listed ----
    expect(!pack_load() && !pack_table_now.load() && !pack_any, "generation 0: nothing is read");
    // ---- a pack comes while textures are already uploaded ----
    for (int i = 1; i <= 3; i++) {
        auto t = std::make_unique<Texture>();
        t->guest_size = 64, t->bytes_hash = 100 + i, t->guest = 0x100 * i;
        textures[i] = std::move(t);
    }
    textures[3]->gpu_written = true;
    game_list = {{101, 1, 64, "f:a", "a/pack", 40}, {103, 1, 64, "f:c", "a/pack", 41}};
    game_generation = 1;
    expect(pack_load() && pack_any, "a new generation: a new table");
    expect(!pack_load(), "the same generation: not read again");
    uint64_t before = pack_generation;
    pack_sweep_start();
    pack_sweep_step();
    expect(textures[1]->pack && textures[1]->pack->index == 40, "an uploaded texture a new pack replaces takes its image");
    expect(!textures[2]->pack, "...one it does not replace keeps its own");
    expect(!textures[3]->pack, "...and one the GPU wrote is the game's content");
    expect(pack_generation != before && pack_sweep.empty(), "the resolved views go stale once an override came");
    // ---- the image edited: another id for the same bytes, another image ----
    PackImage* first = textures[1]->pack;
    game_list[0].id = 42;
    game_generation = 2;
    expect(pack_load(), "edited");
    pack_sweep_start();
    pack_sweep_step();
    expect(textures[1]->pack && textures[1]->pack->index == 42 && textures[1]->pack != first && first->users == 0,
           "an edited image takes the old one's place");
    // ---- the pack switched off: every override goes ----
    game_list.clear();
    game_generation = 3;
    before = pack_generation;
    expect(pack_load(), "the last pack switched off: an empty table");
    pack_sweep_start();
    pack_sweep_step();
    expect(!textures[1]->pack && pack_generation != before, "the game's own texture is drawn again");
    // ---- an image that could not be read (its pack moved away while it was decoded), then the same one back ----
    game_list = {{101, 1, 64, "f:a", "a/pack", 50}};
    game_generation = 4;
    expect(pack_load(), "back");
    pack_sweep_start();
    pack_sweep_step();
    expect(textures[1]->pack != nullptr, "attached");
    textures[1]->pack->state = PACK_FAILED;
    game_list.clear();
    game_generation = 5;
    expect(pack_load(), "moved away");
    pack_sweep_start();
    pack_sweep_step();
    game_list = {{101, 1, 64, "f:a", "a/pack", 50}};
    game_generation = 6;
    expect(pack_load(), "and back");
    pack_queue.clear();
    pack_sweep_start();
    pack_sweep_step();
    expect(textures[1]->pack && textures[1]->pack->state == PACK_QUEUED && pack_queue.size() == 1,
           "an image that failed before is decoded again");
    if (failures) return 1;
    // ---- the storage rewritten since the upload, with another replaced texture's bytes: the image still holds the old ones ----
    textures[1]->pack->state = PACK_READY;
    textures[3]->gpu_written = false;
    game_list = {{101, 1, 64, "f:a", "a/pack", 60}, {103, 1, 64, "f:c", "a/pack", 61}, {102, 1, 64, "f:b", "a/pack", 62}};
    textures[1]->bytes_hash = 103, textures[2]->bytes_hash = 103;
    written = {0x100, 0x200};
    game_generation = 7;
    looked = 0;
    expect(pack_load(), "rewritten");
    pack_sweep_start();
    pack_sweep_step();
    expect(textures[1]->pack && textures[1]->pack->index == 60,
           "an override follows the bytes its upload matched, not what the storage holds now");
    expect(!textures[2]->pack, "a rewritten storage is not matched against an image that never had those bytes");
    expect(textures[3]->pack && textures[3]->pack->index == 61 && looked == 1,
           "...and only the storage still as uploaded is read");
    game_list.erase(game_list.begin());
    game_generation = 8;
    expect(pack_load(), "its pack off");
    pack_sweep_start();
    pack_sweep_step();
    expect(!textures[1]->pack, "an override whose pack went is dropped, rewritten storage or not");
    // ---- whether a storage is as uploaded: a GPU buffer's write, and a virtual pool's pages ----
    Texture t;
    t.guest = 0x900, t.guest_size = 64;
    expect(pack_storage_unchanged(t), "nothing wrote it");
    t.buffer_wrote = 3;
    expect(!pack_storage_unchanged(t), "a GPU buffer wrote it");
    Texture v;
    v.gpu = 1ull << 40, v.guest_size = 0x20000;
    v.page_map = {0x5000, 0x15000};
    v.runs = {{0, 0x5000, 0x20000}};
    maps = 1;
    expect(pack_storage_unchanged(v), "mappings changed elsewhere: its own pages as they were");
    expect(v.runs_maps_gen == 0 && v.page_map[0] == 0x5000, "...asked only: its next use still sees any change");
    mapped_at = 0x9000;
    expect(!pack_storage_unchanged(v), "a page mapped elsewhere");
    mapped_at = 0x5000, written = {0x5000};
    expect(!pack_storage_unchanged(v), "a page's memory written");
    std::printf("texture_pack lifetime: ok\n");
    return 0;
}
"""


def lifetime_source():
    """pack_attach, pack_detach, pack_format and pack_components cut out of vk_texture.cpp as they are, in LIFETIME"""
    src = (ROOT / "gpu/vk/vk_texture.cpp").read_text(encoding="utf-8")
    cut = [between(src, "enum { PACK_QUEUED", "\n") + "\n",
           block(src, "struct PackFormat {") + ";",
           block(src, "PackFormat pack_format(VkFormat f) {"),
           block(src, "VkComponentMapping pack_components(const unsigned sw[4], int channels) {"),
           block(src, "void pack_decode_queue(PackImage* img) {"),
           block(src, "void pack_detach(Texture& tex, const char* why) {"),
           block(src, "bool pack_attach(Texture& tex, const texture_pack::Wanted& w) {")]
    swap = [block(src, "const texture_pack::Table& pack_table() {"),
            block(src, "bool pack_load() {"),
            block(src, "void pack_reupload(Texture& tex, uint64_t total) {"),
            block(src, "bool pack_storage_unchanged(const Texture& tex) {"),
            block(src, "void pack_resweep(Texture& tex) {"),
            block(src, "void pack_sweep_start() {"),
            block(src, "void pack_sweep_step() {")]
    return LIFETIME.replace("@@CUT@@", "\n".join(cut)).replace("@@SWAP@@", "\n".join(swap))


def check_source():
    src = (ROOT / "gpu/vk/vk_texture.cpp").read_text(encoding="utf-8")
    for needle in ('#include "texture_pack.h"',
                   "if ((dirty || tex.uploaded) && (tex.pack || pack_on())) pack_reupload(tex, total);",
                   "pack_first_upload(tex, total);   // (texture packs: the hash just made is the full one",
                   "texture_pack::lookup(pack_table(), total, known, read, bytes, &c)",
                   "pack_lookup(tex, total, tex.astc ? tex.blocks_hash : 0)",
                   "pack_frame();"):
        if needle not in src:
            raise SystemExit("vk_texture.cpp no longer has: " + needle)
    upload = block(src, "bool upload_inner(Texture& tex, const Ranges* dirty) {")
    if upload.index("pack_reupload(tex, total)") > upload.index("reuse_upload(tex, total)"):
        raise SystemExit("upload_inner must look an upload after the first up again before the upload's other paths return")
    if "if (tex.pack && w && tex.pack->index == w->index) return;" not in block(src, "void pack_reupload(Texture& tex, uint64_t total) {"):
        raise SystemExit("pack_reupload no longer keeps the override for the same bytes")
    if "} else if (!dirty && !tex.uploaded) {\n        pack_first_upload(tex, total);" not in upload:
        raise SystemExit("upload_inner no longer looks up a non-ASTC texture's first whole upload")
    reuse = block(src, "bool reuse_upload(Texture& tex, uint64_t total) {")
    if reuse.index("pack_first_upload(tex, total);") < reuse.index("tex.blocks_hash = blocks_hash_memoized(tex, total);") or \
            reuse.index("pack_first_upload(tex, total);") > reuse.index("if (tex.sparse"):
        raise SystemExit("reuse_upload must look a texture up right after its blocks are hashed, before it can return")
    written = block(src, "void texture_written(Texture* tex, const char* why) {")
    if "pack_detach(*tex" not in written or written.index("pack_detach(*tex") > written.index("tex->gpu_written = true;"):
        raise SystemExit("texture_written must take the override away when the GPU writes the texture")
    if "pack_detach(*tex, nullptr);" not in block(src, "void forget_gpu(Texture* tex) {"):
        raise SystemExit("forget_gpu must give the pack's image back when a texture goes")
    view = block(src, "VkImageView texture_view(Texture* tex, const nvn_tex* t, const nvn_view* v, VkImageViewType type, ViewUse use,")
    sample = block(view, "    if (use == ViewUse::Sample) {")
    if "pack_view(tex, type, f, pack_sw, level0, nlevels, layer0, nlayers, format_out)" not in sample:
        raise SystemExit("texture_view must use the override in sampled views only, with the swizzle pack_view takes")
    # (the pack's image is plain RGBA: its swizzle is the descriptor's and the view's, X formats' alpha one, before the
    # game's own image's storage needs: the 5-5-5 formats' R and B, RX_VK_9E5_SWAP. texture_view takes both from
    # sampled_swizzle, which texture_sampled_moves_rgb shares)
    if "sampled_swizzle(*tex, nf, t, v, sw, pack_sw);" not in sample:
        raise SystemExit("texture_view must take its sampled swizzle and pack_sw from sampled_swizzle")
    swizzle = block(src, "void sampled_swizzle(")
    at = swizzle.index("std::memcpy(pack_sw, sw, sizeof pack_sw);")
    if not swizzle.index("s = NVN_TEXTURE_SWIZZLE_ONE;") < at < swizzle.index("nf == NVN_FORMAT_RGB5A1 || nf == NVN_FORMAT_RGB5") \
            or at > swizzle.index("swap_9e5 && nf == NVN_FORMAT_RGB9E5F"):
        raise SystemExit("texture_view: pack_sw must be taken after the X formats' alpha and before the storage's swaps")
    hit = block((ROOT / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8"), "VkImageView texture_view_of(")
    if "it->second.pack_gen == pgen" not in hit or "{view, tex, dgen, pgen," not in hit:
        raise SystemExit("texture_view_of must look a view up again when texture_pack_generation changed")
    # (RX_VK_EXACT_STALE keeps a resolved view through another texture's going: never through an override that came or went)
    if hit.index("it->second.pack_gen == pgen") < hit.index("texture_still_resolved("):
        raise SystemExit("texture_view_of: the pack generation must be checked after the exact-stale path, on every hit")
    draw = (ROOT / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    if "cb.desc.dgen == dgen && cb.desc.pgen == pgen &&" not in draw or "cb.desc.pgen = pgen;" not in draw:
        raise SystemExit("vk_draw.cpp: a draw's descriptors are not kept past a texture pack's override coming or going")
    if "destroy_gen" in block(src, "void pack_frame() {") + block(src, "void pack_detach(Texture& tex, const char* why) {"):
        raise SystemExit("texture packs must not bump destroy_gen (the upscalers read it as a texture gone)")
    view = block(src, "VkImageView pack_view(Texture* tex,")
    # (one render thread since #1763: the pack image's layout change, copy and blits go on the upload command buffer, which
    # is submitted before the recording that samples it; no segment of a parallel replay can sample it first)
    up = block(src, "bool pack_to_gpu(")
    if "VkCommandBuffer cmd = upload_cmd();" not in up or "vkCmdPipelineBarrier2(cmd, &di);" not in up:
        raise SystemExit("pack_to_gpu must record the image's first layout change on the upload command buffer, before its copy")
    if view.count("pack_view(") != 1:
        raise SystemExit("texture_view uses the override outside its sampled views")
    wanted = block(src, "bool pack_wanted() {")
    if "if (!host->game_texture_replacement || !host->game_texture_replacement_image ||" not in wanted:
        raise SystemExit("pack_wanted must answer false for a host without the packs' functions")
    frame = block(src, "void pack_frame() {")
    if frame.index("pack_on()") > frame.index("pack_images.trim"):
        raise SystemExit("pack_frame must do nothing with no pack")
    api = (ROOT / "gpu/vk/vk_api.h").read_text(encoding="utf-8")
    # (version 54: the game side's three functions in MkwVkHost, then version 55's two and 56's one, later versions'
    #  after them: tests/vk_host_members.py; host/rx_backend.c's vk_host sets each to the game side's function)
    want = ["game_texture_replacement", "game_texture_replacement_image", "game_texture_replacement_free"]
    later = ["game_post_report", "game_world_draws", "game_world_models"]
    if api_version(api) < 93 or not in_order(host_members(api), ["builder_perf_send"] + want + later) or \
            not in_order(host_members(api), ["game_reshade_generation", "game_texture_replacements_generation"]):
        raise SystemExit("vk_api.h: MkwVkHost's game_texture_replacement functions are not version 54's, before 55's and 56's")
    backend = (ROOT / "host/rx_backend.c").read_text(encoding="utf-8")
    wrong = host_sets(host_table(backend), [(m, m) for m in want + later + ["game_texture_replacements_generation"]])
    if wrong:
        raise SystemExit("host/rx_backend.c: vk_host does not set the texture packs' three, 55's two and 56's one to the game "
                         "side's (member, wanted, set): %r" % wrong)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
    a = p.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="texture-pack-") as tmp:
        tmp = Path(tmp)
        exe = tmp / "texture-pack"
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests/test_texture_pack.cpp"),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
        (tmp / "lifetime.cpp").write_text(lifetime_source(), encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(ROOT / "gpu/vk"),
                        str(tmp / "lifetime.cpp"), "-o", str(tmp / "lifetime")], check=True)
        subprocess.run([str(tmp / "lifetime")], check=True)
        rng = random.Random(5)
        sizes = [0, 1, 31, 32, 33, 63, 64, 65, 100, 4096, 177152, (64 << 20) + 33]
        for n in sizes:
            data = bytes(rng.getrandbits(8) for _ in range(min(n, 1 << 16))) * (n // (1 << 16) + 1)
            data = data[:n]
            f = tmp / ("d%d.bin" % n)
            f.write_bytes(data)
            full, sig, ahead, blocks = (int(x, 16) for x in subprocess.run([str(exe), "hashes", str(f)], check=True,
                                                                           capture_output=True, text=True).stdout.split())
            if full != blocks:
                raise SystemExit("FAIL: %d bytes: the full hash differs: header %x, reuse_upload %x" % (n, full, blocks))
            if sig != ahead:
                raise SystemExit("FAIL: %d bytes: the signature differs: header %x, texture_ahead %x" % (n, sig, ahead))
            f.unlink()
    print("texture pack: ok")


if __name__ == "__main__":
    main()
