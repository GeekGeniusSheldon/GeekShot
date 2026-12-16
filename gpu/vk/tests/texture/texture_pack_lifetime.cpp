// Texture packs' overrides (vk_texture.cpp: pack_attach, pack_detach, pack_format, pack_components, pack_load and the
// sweep, cut): one image a hash, decoded once; a detach keeps the image as long as its last use and makes the draws'
// views stale; packs coming, edited, off and back while textures are uploaded; a storage rewritten keeps its match.
#include "gpu/vk/thread_stack.h"   // (the cut starts its threads on it)
#include "check.h"
#include "std_all.h"
#include <condition_variable>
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
#include "cut/tp_lifetime.inc"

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
// (the lookup stood in for by the texture's one number: the real two stages are gpu/vk/tests/texture/texture_pack.cpp's)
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
#include "cut/tp_swap.inc"

static bool same(VkComponentMapping m, VkComponentSwizzle r, VkComponentSwizzle g, VkComponentSwizzle b, VkComponentSwizzle a) {
    return m.r == r && m.g == g && m.b == b && m.a == a;
}
TEST_CASE("pack overrides: attached once a hash, detached safely, looked up again as the packs change") {
    // ---- attaching: one image per hash, decoded once, none for an image that could not be read ----
    Texture a, b, c;
    {
        std::lock_guard lk(pack_mu);
        CHECK_MESSAGE((pack_attach(a, {7, 1, 100, 0}) && a.pack && a.pack->users == 1), "the first texture with those bytes gets an image");
        CHECK_MESSAGE((pack_queue.size() == 1), "...queued for decoding");
        CHECK_MESSAGE((pack_attach(b, {7, 1, 100, 0}) && b.pack == a.pack && a.pack->users == 2), "a second one shares it");
        CHECK_MESSAGE((pack_queue.size() == 1), "...decoded once");
        a.pack->state = PACK_FAILED;
        CHECK_MESSAGE((!pack_attach(c, {7, 1, 100, 0}) && !c.pack && a.pack->users == 2), "an image that could not be read: no override");
        a.pack->state = PACK_READY;
    }
    // ---- detaching: the image may still be read by what recorded it, and the resolved views go stale ----
    PackImage* img = a.pack;
    img->last_value = 5, a.last_value = 30, rec_value = 20, frame_no = 77;
    const uint64_t gen = pack_generation;
    pack_detach(a, "test");
    CHECK_MESSAGE((!a.pack && img->users == 1), "detach: the texture lets go of it");
    CHECK_MESSAGE((img->last_value == 30), "detach: the image lives as long as the texture's last use");
    CHECK_MESSAGE((pack_generation != gen), "detach: the draws' resolved views go stale (else a freed image stays bound)");
    CHECK_MESSAGE((img->last_frame == 77), "detach: stamped with the frame, for the oldest-first trim");
    b.last_value = 3;
    pack_detach(b, nullptr);
    CHECK_MESSAGE((img->last_value == 30 && img->users == 0), "detach: never earlier than the recording now (rec_value) nor than before");
    rec_value = 40;
    PackImage* again = nullptr;
    {
        std::lock_guard lk(pack_mu);
        if (pack_attach(c, {7, 1, 100, 0})) again = c.pack;
    }
    pack_detach(c, nullptr);
    CHECK_MESSAGE((again == img && img->last_value == 40), "detach: the recording that used it last");
    pack_detach(c, "twice");
    CHECK_MESSAGE((img->users == 0), "detach without an override does nothing");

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
        CHECK_MESSAGE(((pf.kind == x.kind && (!x.kind || pf.channels == x.channels))), x.what);
    }
    // ---- the swizzle: the game's, on a plain RGBA image, the channels the format lacks reading as there ----
    const unsigned plain[4] = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A};
    using S = VkComponentSwizzle;
    const S R = VK_COMPONENT_SWIZZLE_R, G = VK_COMPONENT_SWIZZLE_G, B = VK_COMPONENT_SWIZZLE_B, A = VK_COMPONENT_SWIZZLE_A,
            Z = VK_COMPONENT_SWIZZLE_ZERO, O = VK_COMPONENT_SWIZZLE_ONE;
    CHECK_MESSAGE((same(pack_components(plain, 4), R, G, B, A)), "RGBA: as it is (red stays red, the 5-5-5 formats too)");
    CHECK_MESSAGE((same(pack_components(plain, 3), R, G, B, O)), "RGB (BC1, R5G6B5): alpha one");
    CHECK_MESSAGE((same(pack_components(plain, 2), R, G, Z, O)), "RG (BC5, RG8): blue zero, alpha one");
    CHECK_MESSAGE((same(pack_components(plain, 1), R, Z, Z, O)), "R (BC4, R8): green and blue zero, alpha one");
    const unsigned grey[4] = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_ONE};
    CHECK_MESSAGE((same(pack_components(grey, 1), R, R, R, O)), "a BC4 sampled as grey: the game's swizzle kept");
    const unsigned bgra[4] = {NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_ZERO};
    CHECK_MESSAGE((same(pack_components(bgra, 4), B, G, R, Z)), "a swizzle that swaps: the game's, on the pack's image");
    const unsigned alpha[4] = {NVN_TEXTURE_SWIZZLE_A, NVN_TEXTURE_SWIZZLE_A, NVN_TEXTURE_SWIZZLE_A, NVN_TEXTURE_SWIZZLE_A};
    CHECK_MESSAGE((same(pack_components(alpha, 3), O, O, O, O)), "the alpha of an RGB format reads one");
    // ---- no pack: the game side is not even listed ----
    CHECK_MESSAGE((!pack_load() && !pack_table_now.load() && !pack_any), "generation 0: nothing is read");
    // ---- a pack comes while textures are already uploaded ----
    for (int i = 1; i <= 3; i++) {
        auto t = std::make_unique<Texture>();
        t->guest_size = 64, t->bytes_hash = 100 + i, t->guest = 0x100 * i;
        textures[i] = std::move(t);
    }
    textures[3]->gpu_written = true;
    game_list = {{101, 1, 64, "f:a", "a/pack", 40}, {103, 1, 64, "f:c", "a/pack", 41}};
    game_generation = 1;
    CHECK_MESSAGE((pack_load() && pack_any), "a new generation: a new table");
    CHECK_MESSAGE((!pack_load()), "the same generation: not read again");
    uint64_t before = pack_generation;
    pack_sweep_start();
    pack_sweep_step();
    CHECK_MESSAGE((textures[1]->pack && textures[1]->pack->index == 40), "an uploaded texture a new pack replaces takes its image");
    CHECK_MESSAGE((!textures[2]->pack), "...one it does not replace keeps its own");
    CHECK_MESSAGE((!textures[3]->pack), "...and one the GPU wrote is the game's content");
    CHECK_MESSAGE((pack_generation != before && pack_sweep.empty()), "the resolved views go stale once an override came");
    // ---- the image edited: another id for the same bytes, another image ----
    PackImage* first = textures[1]->pack;
    game_list[0].id = 42;
    game_generation = 2;
    CHECK_MESSAGE((pack_load()), "edited");
    pack_sweep_start();
    pack_sweep_step();
    CHECK_MESSAGE((textures[1]->pack && textures[1]->pack->index == 42 && textures[1]->pack != first && first->users == 0), "an edited image takes the old one's place");
    // ---- the pack switched off: every override goes ----
    game_list.clear();
    game_generation = 3;
    before = pack_generation;
    CHECK_MESSAGE((pack_load()), "the last pack switched off: an empty table");
    pack_sweep_start();
    pack_sweep_step();
    CHECK_MESSAGE((!textures[1]->pack && pack_generation != before), "the game's own texture is drawn again");
    // ---- an image that could not be read (its pack moved away while it was decoded), then the same one back ----
    game_list = {{101, 1, 64, "f:a", "a/pack", 50}};
    game_generation = 4;
    CHECK_MESSAGE((pack_load()), "back");
    pack_sweep_start();
    pack_sweep_step();
    CHECK_MESSAGE((textures[1]->pack != nullptr), "attached");
    textures[1]->pack->state = PACK_FAILED;
    game_list.clear();
    game_generation = 5;
    CHECK_MESSAGE((pack_load()), "moved away");
    pack_sweep_start();
    pack_sweep_step();
    game_list = {{101, 1, 64, "f:a", "a/pack", 50}};
    game_generation = 6;
    CHECK_MESSAGE((pack_load()), "and back");
    pack_queue.clear();
    pack_sweep_start();
    pack_sweep_step();
    CHECK_MESSAGE((textures[1]->pack && textures[1]->pack->state == PACK_QUEUED && pack_queue.size() == 1), "an image that failed before is decoded again");
    // ---- the storage rewritten since the upload, with another replaced texture's bytes: the image still holds the old ones ----
    textures[1]->pack->state = PACK_READY;
    textures[3]->gpu_written = false;
    game_list = {{101, 1, 64, "f:a", "a/pack", 60}, {103, 1, 64, "f:c", "a/pack", 61}, {102, 1, 64, "f:b", "a/pack", 62}};
    textures[1]->bytes_hash = 103, textures[2]->bytes_hash = 103;
    written = {0x100, 0x200};
    game_generation = 7;
    looked = 0;
    CHECK_MESSAGE((pack_load()), "rewritten");
    pack_sweep_start();
    pack_sweep_step();
    CHECK_MESSAGE((textures[1]->pack && textures[1]->pack->index == 60), "an override follows the bytes its upload matched, not what the storage holds now");
    CHECK_MESSAGE((!textures[2]->pack), "a rewritten storage is not matched against an image that never had those bytes");
    CHECK_MESSAGE((textures[3]->pack && textures[3]->pack->index == 61 && looked == 1), "...and only the storage still as uploaded is read");
    game_list.erase(game_list.begin());
    game_generation = 8;
    CHECK_MESSAGE((pack_load()), "its pack off");
    pack_sweep_start();
    pack_sweep_step();
    CHECK_MESSAGE((!textures[1]->pack), "an override whose pack went is dropped, rewritten storage or not");
    // ---- whether a storage is as uploaded: a GPU buffer's write, and a virtual pool's pages ----
    Texture t;
    t.guest = 0x900, t.guest_size = 64;
    CHECK_MESSAGE((pack_storage_unchanged(t)), "nothing wrote it");
    t.buffer_wrote = 3;
    CHECK_MESSAGE((!pack_storage_unchanged(t)), "a GPU buffer wrote it");
    Texture v;
    v.gpu = 1ull << 40, v.guest_size = 0x20000;
    v.page_map = {0x5000, 0x15000};
    v.runs = {{0, 0x5000, 0x20000}};
    maps = 1;
    CHECK_MESSAGE((pack_storage_unchanged(v)), "mappings changed elsewhere: its own pages as they were");
    CHECK_MESSAGE((v.runs_maps_gen == 0 && v.page_map[0] == 0x5000), "...asked only: its next use still sees any change");
    mapped_at = 0x9000;
    CHECK_MESSAGE((!pack_storage_unchanged(v)), "a page mapped elsewhere");
    mapped_at = 0x5000, written = {0x5000};
    CHECK_MESSAGE((!pack_storage_unchanged(v)), "a page's memory written");
}
