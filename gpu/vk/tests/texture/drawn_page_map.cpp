// A texture the GPU writes in a virtual pool keeps its texels when the game finalizes it (vk_texture.cpp): texture_written
// notes the page map of one the GPU drew first, so its first check after the finalize takes only what was remapped or
// written since, not its whole storage (the HUD's button labels blank after a zone change). texture_written,
// texture_released, texture_dirty and texture_touch's lines are cut over a fake mapping and page generations, run with the
// map, the tree and both (FAST, RX_VK_TEX_BTREE_GET_FAST: read once, so a process each). And every reason texture_written
// is given in gpu/vk is one kNotedBy lists, given by one writer in the file it names: such a writer notes the page map,
// which texture_dirty changes, so it must run on the recording thread.
#include "gpu/vk/compat/longshot_env.h"
#include "std_all.h"
#include <utility>
#include "tex_btree_get_fast.h"
#include "self_run.h"
#include "source_text.h"
#include <filesystem>
#include <regex>
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 13
// (texture_dirty's Texture::Run& last = runs.empty() ? runs.emplace_back(Run{...}) : runs.back(): GCC 13's
// -Wdangling-reference can take it for a reference to the temporary Run. It is the vector's element)
#pragma GCC diagnostic ignored "-Wdangling-reference"
#endif
namespace mkwvk {
using Ranges = std::vector<std::pair<uint64_t, uint64_t>>;
struct PackImage;   // (a texture pack's image, vk_texture.cpp: none here)
struct Texture {   // (the fields the code cut out uses, as gpu/vk/vk_texture.h has them)
    uint32_t width = 64, height = 64, layers = 1;
    bool sparse = false;
    uint64_t gpu = 0, guest = 0, guest_size = 0;
    int nvn_format = 0x25;
    bool uploaded = false;
    uint32_t upload_gen = 0;
    uint64_t map_sig = 0;
    std::vector<uint64_t> page_map;
    struct Run { uint64_t off, guest, n; };
    std::vector<Run> runs;
    uint32_t runs_maps_gen = ~0u;
    bool gpu_written = false, only_cleared = false, image_empty = false;
    uint64_t gpu_draw_value = 0;
    uint32_t gpu_gen = 0;
    bool released = false;
    uint32_t release_gen = 0;
    uint64_t retry_frame = 0;
    Ranges retry_dirty;
    uint64_t last_written = 0, first_written = 0, bytes = 0;
    uint32_t id = 0;
    uint64_t first_seen = 0, pool_key = 0, last_value = 0;
    PackImage* pack = nullptr;
};
struct nvn_tex { uint64_t gpu = 0; bool output_preview = false; struct { uint64_t size = 0; } L; };
struct TextureKey {
    uint64_t gpu;
    uint32_t id;
    auto operator<=>(const TextureKey&) const = default;
};
std::map<TextureKey, std::unique_ptr<Texture>> textures;
std::unordered_multimap<uint64_t, Texture*> by_gpu;
uint64_t frame_no = 1, rec_value = 0, completed_value = 0;
std::map<uint64_t, std::pair<uint64_t, uint64_t>> gpu_owned;
mkwvk::GpuOwnedBTree gpu_owned_btree;
// (RX_VK_TEX_BTREE_GET_FAST, the run's FAST: 0 the map, 1 the tree, 2 both, compared)
int tex_btree_fast_cur_mode() { static const int m = std::getenv("FAST") ? std::atoi(std::getenv("FAST")) : 0; return m; }
void sync_gpu_owned_mode(int) {}
std::vector<Texture*> rendered_targets;
Texture* present_source = nullptr;
uint64_t vk_retirement_value() { return rec_value; }
void destroy_later(Texture&, uint64_t) {}
void forget_gpu(Texture* texture) {
    auto [first, last] = by_gpu.equal_range(texture->gpu);
    for (auto it = first; it != last; ++it)
        if (it->second == texture) { by_gpu.erase(it); break; }
}
void logf(const char*, ...) {}
enum LogLevel : int { log_error, log_warn, log_info, log_debug, log_trace };   // (the leveled log, vk_internal.h)
void logf_at(LogLevel, const char*, ...) {}
void vw_note(Texture&) {}
void watch_tex(const Texture*, const char*) {}
void drawn_writeback_note(Texture*) {}
void note_drawn_storage(Texture*) {}
struct nvn_tex;
void reuse_released(const nvn_tex*) {}   // (decoded ASTC used again, gpu/vk/astc_reuse.h: none here)
void stream_on_released(const nvn_tex*) {}   // (unified texture stream queue, gpu/vk/texture_stream_queue.h: none here)
void pack_detach(Texture&, const char*) {}   // (texture packs, gpu/vk/texture_pack.h: none here)

// (the host's GPU mappings: each 64 KB virtual page's guest address, and their generations. `calls` counts what the code
// cut out asks of them and of the page generations: a page walk or a memory check)
std::map<uint64_t, uint64_t> vpages;
uint32_t maps_now = 1, vmaps_now = 1;
int calls = 0;
uint64_t gpu_guest(uint64_t gpu) {
    calls++;
    const auto it = vpages.find(gpu & ~0xFFFFull);
    return it == vpages.end() ? 0 : it->second + (gpu & 0xFFFF);
}
uint32_t maps_generation() {
    calls++;
    return maps_now;
}
uint32_t vmap_generation() {
    return vmaps_now;
}
struct Host {
    uint64_t (*gpu_guest)(uint64_t gpu);
    uint32_t (*maps_generation)();
    uint32_t (*vmap_generation)();
};
const Host the_host{gpu_guest, maps_generation, vmap_generation};
const Host* host = &the_host;

// (guest memory's page generations as vk_memory.cpp keeps them: 4 KB pages, a generation for each collection of the
// CPU's writes)
std::map<uint64_t, uint32_t> page_gen;
uint32_t gen_now = 1;
uint32_t memory_generation() {
    return gen_now;
}
void cpu_write(uint64_t guest, uint64_t n) {
    gen_now++;
    for (uint64_t p = guest >> 12; p <= (guest + n - 1) >> 12; p++) page_gen[p] = gen_now;
}
void memory_written_runs(uint64_t guest, uint64_t size, uint32_t gen, Ranges& out) {
    calls++;
    if (!size) return;
    for (uint64_t p = guest >> 12; p <= (guest + size - 1) >> 12; p++) {
        const auto it = page_gen.find(p);
        if (it == page_gen.end() || it->second <= gen) continue;
        const uint64_t lo = std::max(p << 12, guest) - guest, hi = std::min((p + 1) << 12, guest + size) - guest;
        if (!out.empty() && out.back().second == lo) out.back().second = hi;
        else out.push_back({lo, hi});
    }
}


// (async DLSS off: no frame's tail takes note of what is written)
[[maybe_unused]] static bool dlss_async_on() { return false; }
[[maybe_unused]] static void dlss_async_wrote(uint32_t) {}
#include "cut/dpm_mix.inc"


#include "cut/dpm_dirty.inc"


#include "cut/dpm_declaration.inc"



#include "cut/dpm_written.inc"


#include "cut/dpm_released.inc"

// (texture_touch, its lines as they are: what a check took for written is left in `dirty`, and an upload sets what it
// sets there)
Ranges dirty;
Ranges& cpu = dirty;
void upload_done(Texture* tex, uint32_t gen) {
    tex->uploaded = true, tex->upload_gen = gen, tex->gpu_written = tex->released = false;
}
// (its first upload of a texture, with the seed of the texture's page map: what a texture clear's resolve() makes,
// texture_get(t, true), before the clear)
void first_upload(Texture* tex) {
    const uint32_t gen = memory_generation();

#include "cut/dpm_seed.inc"

    upload_done(tex, gen);
}
// (its check of a texture uploaded, or marked so by texture_written: the texture back when it is not uploaded again,
// nullptr when it is)
Texture* touch(Texture* tex) {
    const bool gpu_dirty = false;   // (no buffer the GPU wrote over its storage)

#include "cut/dpm_since.inc"


#include "cut/dpm_check.inc"

    upload_done(tex, memory_generation());
    return nullptr;
}
// (its check of a texture the GPU owns, made for one only cleared or with RX_VK_CPU_OVER_GPU=1: the texture back when it
// takes nothing, nullptr when what the CPU wrote is uploaded)
Texture* live(Texture* tex) {

#include "cut/dpm_live.inc"

    return nullptr;
}
}  // namespace mkwvk

using namespace mkwvk;
namespace {
int failed = 0;
Ranges span(uint64_t lo, uint64_t hi) {
    return Ranges{{lo, hi}};
}
std::string text(const Ranges& r) {
    std::string s;
    for (const auto& [lo, hi] : r) {
        char b[64];
        std::snprintf(b, sizeof b, "%s{%#llx, %#llx}", s.empty() ? "" : " ", (unsigned long long)lo, (unsigned long long)hi);
        s += b;
    }
    return s.empty() ? "nothing" : s;
}
void expect(bool ok, const char* what, const Ranges* got = nullptr) {
    if (ok) return;
    failed++;
    std::printf("FAIL: %s%s%s\n", what, got ? "; taken for written: " : "", got ? text(*got).c_str() : "");
}
Texture* make(uint64_t gpu, uint64_t guest, uint64_t size) {
    auto t = std::make_unique<Texture>();
    t->id = (uint32_t)textures.size() + 1, t->gpu = gpu, t->guest = guest, t->guest_size = t->bytes = size;
    for (uint64_t off = 0; gpu >= (1ull << 40) && off < size; off += 0x10000) vpages[gpu + off] = guest + off;
    Texture* p = t.get();
    by_gpu.emplace(gpu, p);
    textures[{gpu, p->id}] = std::move(t);
    return p;
}
void finalize(Texture* t) {   // (the game finalizes it: texture_released, as the replay calls it)
    nvn_tex n;
    n.gpu = t->gpu;
    texture_released(&n);
    frame_no++;
}
}  // namespace

static int run_case(const char*) {
    const uint64_t vpool = 1ull << 40;
    cpu_write(0x80003000, 0x100);   // (the game wrote some of that memory once, before any of this)

    // A HUD label's kind: 48 KB in a virtual pool, drawn by a pass before anything uploaded it, finalized by the game and
    // sampled again with nothing written since
    Texture* label = make(vpool + 0x1f000000, 0x80000000, 0xC000);
    texture_written(label, "a pass's colour target");
    const bool noted = !label->page_map.empty();
    finalize(label);
    Texture* kept = touch(label);
    expect(kept == label, "a texture the GPU drew in a virtual pool, finalized, nothing written since: not uploaded again",
           &dirty);
    expect(noted, "its page map noted at the GPU's first write");

    // The same after other pages were mapped anew (a zone change's): its own as they were
    Texture* icon = make(vpool + 0x1f010000, 0x80010000, 0x8000);
    texture_written(icon, "a pass's colour target");
    finalize(icon);
    vpages[vpool + 0x2f000000] = 0x81000000, maps_now++;
    kept = touch(icon);
    expect(kept == icon, "other pages remapped, its own as they were: not uploaded again", &dirty);

    // What the CPU wrote after the finalize still counts: that page alone
    Texture* rewritten = make(vpool + 0x1f020000, 0x80020000, 0x4000);
    texture_written(rewritten, "a pass's colour target");
    finalize(rewritten);
    cpu_write(0x80021000, 0x10);
    kept = touch(rewritten);
    expect(!kept && dirty == span(0x1000, 0x2000), "written by the CPU after the finalize: that page", &dirty);

    // A page remapped after the finalize: that page alone
    Texture* depth = make(vpool + 0x1f100000, 0x80100000, 0x20000);
    texture_written(depth, "a pass's depth target");
    finalize(depth);
    vpages[vpool + 0x1f110000] = 0x80300000, vmaps_now++;
    kept = touch(depth);
    expect(!kept && dirty == span(0x10000, 0x20000), "its second 64 KB page remapped: that page", &dirty);

    // RX_VK_CPU_OVER_GPU=1 checks a texture the GPU still owns too: what the CPU wrote since the GPU's write, that page alone
    Texture* target = make(vpool + 0x1f600000, 0x80700000, 0x8000);
    texture_written(target, "the dry pass (a draw's target)");
    cpu_write(0x80704000, 0x10);
    kept = live(target);
    expect(!kept && dirty == span(0x4000, 0x5000),
           "RX_VK_CPU_OVER_GPU=1, the CPU's write over a texture the GPU owns: that page", &dirty);

    // Drawn and finalized twice: one page walk, at the first write, and nothing taken either time
    Texture* twice = make(vpool + 0x1f400000, 0x80500000, 0x10000);
    texture_written(twice, "a pass's colour target");
    finalize(twice);
    kept = touch(twice);
    expect(kept == twice, "drawn and finalized: not uploaded again", &dirty);
    int before = calls;
    texture_written(twice, "a pass's colour target");
    expect(calls == before, "drawn again: no second page walk");
    finalize(twice);
    kept = touch(twice);
    expect(kept == twice, "drawn and finalized again, nothing written since: not uploaded again", &dirty);

    // A writer that gives no reason ("?", the declaration's default: the upscaler's stand-ins, a texture clear) notes no
    // map. A texture only such a writer wrote (a stand-in's output, which it does not sample first), finalized: all of it
    // at its first check, as before
    Texture* scene = make(vpool + 0x1f300000, 0x80400000, 0x10000);
    before = calls;
    texture_written(scene);
    texture_written(scene, "?");
    expect(calls == before && scene->page_map.empty(), "a writer that gives no reason: no page walk, no map");
    finalize(scene);
    kept = touch(scene);
    expect(!kept && dirty == span(0, 0x10000), "a texture only a writer with no reason wrote, finalized: all of it, as before",
           &dirty);

    // Such a texture (a stand-in's output) that a pass then draws: its map noted at the pass's write; finalized, not uploaded
    // again
    Texture* later = make(vpool + 0x1f700000, 0x80800000, 0x10000);
    texture_written(later);
    texture_written(later, "a pass's colour target");
    const bool later_noted = !later->page_map.empty();
    finalize(later);
    kept = touch(later);
    expect(kept == later, "written with no reason, then drawn by a pass, finalized: not uploaded again", &dirty);
    expect(later_noted, "written with no reason, then drawn by a pass: its page map noted at the pass's write");

    // A texture clear's texture: resolve() samples it before the clear (texture_get(t, true)), and that first upload noted
    // its map. The clear walks nothing, and what the CPU writes after it (a font cache's letters) is taken alone at the
    // check of a texture only cleared, as before
    Texture* glyphs = make(vpool + 0x1f200000, 0x80200000, 0x10000);
    first_upload(glyphs);
    expect(!glyphs->page_map.empty(), "a texture sampled before its clear: its page map noted at that first upload");
    before = calls;
    texture_written(glyphs);
    glyphs->only_cleared = true;   // (as clear_tex sets it, after the call)
    expect(calls == before, "a texture clear (no reason): no page walk");
    cpu_write(0x80205000, 0x40);
    kept = live(glyphs);
    expect(!kept && dirty == span(0x5000, 0x6000), "a texture only cleared, then written by the CPU: that page alone, as before",
           &dirty);

    // A failed upload over the GPU's texels leaves its ranges in retry_dirty (and a deadline). The next GPU write, a clear of
    // a part of the texture too (the retry would write older texels over the cleared ones), supersedes them and the wait
    glyphs->retry_dirty = span(0x7000, 0x8000), glyphs->retry_frame = frame_no + 30;
    texture_written(glyphs);
    expect(glyphs->retry_dirty.empty() && glyphs->retry_frame == 0,
           "a texture clear: what a failed upload had to take is dropped, and its wait with it");
    glyphs->only_cleared = true;
    cpu_write(0x80205000, 0x40);
    kept = live(glyphs);
    expect(!kept && dirty == span(0x5000, 0x6000),
           "... so a letter the CPU writes after that clear is taken at the next check, not 30 frames on", &dirty);
    // ... and, finalized in between, the check of a finalized texture takes it too (a remap is reported once)
    Texture* fin = make(vpool + 0x1f300000, 0x80300000, 0x10000);
    first_upload(fin);
    texture_written(fin, "a pass's colour target");
    fin->retry_dirty = span(0x7000, 0x8000);
    finalize(fin);
    kept = touch(fin);
    expect(!kept, "a finalized texture with ranges a failed upload had to take: uploaded again, with no CPU write since");
    Texture* fin2 = make(vpool + 0x1f400000, 0x80400000, 0x10000);
    first_upload(fin2);
    texture_written(fin2, "a pass's colour target");
    finalize(fin2);
    kept = touch(fin2);
    expect(kept == fin2, "a finalized texture with nothing pending and nothing written since: as before", &dirty);

    // Below 1 TB the pages are checked where they are: no map
    Texture* low = make(0x90000000, 0x90000000, 0x8000);
    before = calls;
    texture_written(low, "a pass's colour target");
    expect(calls == before && low->page_map.empty(), "below 1 TB: no page walk, no map");
    finalize(low);
    kept = touch(low);
    expect(kept == low, "below 1 TB, finalized, nothing written since: not uploaded again, as before", &dirty);

    // A texture of no size: no page walk
    Texture* none = make(vpool + 0x1f500000, 0x80600000, 0);
    before = calls;
    texture_written(none, "a pass's colour target");
    expect(calls == before, "a texture of no size: no page walk");

    if (failed) return 1;
    std::printf("PASS: a texture the GPU drew in a virtual pool has its page map noted at that write: after a finalize, only "
                "what was remapped or written since is taken for written\n");
    return 0;
}

LS_SELF_MAIN(run_case)

TEST_CASE("a texture the GPU drew in a virtual pool: after a finalize only what was remapped or written since is taken") {
    for (const char* fast : {"0", "1", "2"}) {
        CAPTURE(fast);
        ScopedEnv mode("FAST", fast), remap("RX_VK_LOG_REMAP", nullptr);
        const SelfRun r = run_self("touch");
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
}

TEST_CASE("texture_written's declaration keeps why = \"?\" for the writers that give no reason") {
    const std::string header = read_repo_file("gpu/vk/vk_texture.h");
    const size_t at = src_at(header, "void texture_written(");
    REQUIRE(at != std::string::npos);
    CHECK(src_has(header.substr(at, header.find('\n', at) - at), "const char* why = \"?\")"));
}

// The reasons texture_written is given, each by one writer: the file it is in, and where it runs. With a reason,
// texture_written notes the page map of a virtual-pool texture that has none, and texture_dirty changes the map (page_map,
// runs, map_sig) there: each of these writers was checked by hand to run on the recording thread. Another writer given one
// of these reasons is one more to check: it fails this case until it has a reason of its own here. The writers that give no
// reason ("?") note none: the upscaler's stand-ins (vk_draw.cpp upscale_stub, temporal_rejected_network), and the texture
// clear (vk_xfer.cpp clear_tex), which needs none: resolve() samples its texture first (texture_get(t, true)).
static const std::map<std::string, std::pair<std::string, std::string>> kNotedBy = {
    {"a storage image of a draw", {"gpu/vk/vk_draw.cpp", "build_descriptors, on the recording thread"}},
    {"a pass's colour target", {"gpu/vk/vk_draw.cpp", "begin_pass, on the recording thread"}},
    {"a pass's depth target", {"gpu/vk/vk_draw.cpp", "begin_pass: as the colour targets"}},
    {"a waiting clear's colour target", {"gpu/vk/vk_draw.cpp", "pending_clears (RX_VK_CLEAR_LOAD_OP): a clear queued for its "
                                         "pass's begin, by clear_color_target and clear_depth_stencil where they called "
                                         "begin_pass, on the recording thread"}},
    {"a waiting clear's depth target", {"gpu/vk/vk_draw.cpp", "pending_clears: as the colour targets"}},
    {"a buffer-to-texture copy", {"gpu/vk/vk_xfer.cpp", "copy_b2t: NOP_COPY_B2T and NOP_COPY_T2B (vk_replay.cpp)"}},
    {"a copy into a BC texture", {"gpu/vk/vk_xfer.cpp", "copy_t2t: NOP_COPY_T2T (vk_replay.cpp)"}},
    {"a texture-to-texture copy", {"gpu/vk/vk_xfer.cpp", "copy_t2t: NOP_COPY_T2T (vk_replay.cpp)"}},
    {"rt mask: the AO into the game's SSAO image", {"gpu/vk/vk_rt_mask.cpp", "the AO's write in place of the game's SSAO: run by "
                                                    "rt_ssao_stand_in on the recording thread (vk_draw.cpp)"}},
    {"rt lamps", {"gpu/vk/vk_rt_lamps.cpp", "the lamp shadows' write over the lit colour: lamps_before_draw, called by draw() on "
                                            "the recording thread (vk_draw.cpp)"}},
};

// (comments blanked, and string and character literals too when `strings`, each character but a newline a space)
static std::string blank(const std::string& t, bool strings) {
    std::string s = t;
    const auto wipe = [&](size_t from, size_t to) {
        for (size_t k = from; k < to && k < s.size(); k++)
            if (s[k] != '\n') s[k] = ' ';
    };
    for (size_t i = 0; i < s.size();) {
        if (t.compare(i, 2, "//") == 0) {
            const size_t e = std::min(t.find('\n', i), t.size());
            wipe(i, e), i = e;
        } else if (t.compare(i, 2, "/*") == 0) {
            const size_t e = t.find("*/", i + 2), stop = e == std::string::npos ? t.size() : e + 2;
            wipe(i, stop), i = stop;
        } else if (t[i] == 'R' && i + 1 < t.size() && t[i + 1] == '"') {   // (a raw string: R"delim( ... )delim")
            const size_t open = t.find('(', i + 2);
            const std::string close = ")" + t.substr(i + 2, open - i - 2) + "\"";
            const size_t e = t.find(close, open), stop = e == std::string::npos ? t.size() : e + close.size();
            if (strings) wipe(i, stop);
            i = stop;
        } else if (t[i] == '"' || t[i] == '\'') {
            const char q = t[i];
            size_t k = i + 1;
            while (k < t.size() && t[k] != q && t[k] != '\n') k += t[k] == '\\' ? 2 : 1;
            if (strings) wipe(i, k + 1);
            i = k + 1;
        } else {
            i++;
        }
    }
    return s;
}

TEST_CASE("every reason texture_written is given is one kNotedBy lists, by one writer in its file") {
    std::map<std::string, std::vector<std::string>> given;   // (reason: where)
    const std::regex name(R"(\btexture_written\b)"), call(R"re(texture_written\s*\(((?:[^()"]|"[^"]*")*)\))re");
    const std::regex with_reason(R"re([^,"]+,\s*"([^"]*)")re"), without(R"re([^,"]+)re"), declared(R"(\bvoid\s+$)");
    std::vector<std::filesystem::path> files;
    for (const auto& e : std::filesystem::recursive_directory_iterator(repo_path("gpu/vk")))
        if ((e.path().extension() == ".cpp" || e.path().extension() == ".h") &&
            std::filesystem::relative(e.path(), repo_path("gpu/vk")).generic_string().find("tests/") == std::string::npos)
            files.push_back(e.path());   // (the checks' own stand-ins beside the renderer, gpu/vk/tests, left out)
    std::sort(files.begin(), files.end());
    for (const auto& path : files) {
        const std::string text = read_file(path.string());
        if (!src_has(text, "texture_written")) continue;
        const std::string code = blank(text, false), bare = blank(text, true);
        const std::string rel = std::filesystem::relative(path, repo_path("")).generic_string();
        for (std::sregex_iterator m(bare.begin(), bare.end(), name), end; m != end; ++m) {
            const size_t at = m->position(0);
            const size_t back = at < 16 ? 0 : at - 16;
            if (std::regex_search(bare.substr(back, at - back), declared)) continue;   // (its declaration and its definition)
            const std::string where = rel + ":" + std::to_string(std::count(text.begin(), text.begin() + at, '\n') + 1);
            CAPTURE(where);
            std::smatch c;
            const std::string rest = code.substr(at);
            REQUIRE_MESSAGE((std::regex_search(rest, c, call, std::regex_constants::match_continuous)),
                            "texture_written where this check cannot read the call");
            std::string args = c[1];
            args.erase(0, args.find_first_not_of(" \t\n"));
            args.erase(args.find_last_not_of(" \t\n") + 1);
            std::smatch r;
            const bool has_reason = std::regex_match(args, r, with_reason);
            REQUIRE_MESSAGE((has_reason || std::regex_match(args, without)),
                            "texture_written(", args, "): a reason that is not a string literal, or one more argument");
            if (has_reason && r[1] != "?") given[r[1]].push_back(where);
        }
    }
    for (const auto& [reason, where] : given) {
        CAPTURE(reason);
        const auto known = kNotedBy.find(reason);
        CHECK_MESSAGE(known != kNotedBy.end(), "a reason not in kNotedBy: with a reason texture_written notes a virtual-pool "
                                               "texture's page map: check the writer runs on the recording thread, then add it");
        if (known == kNotedBy.end()) continue;
        // (a writer that reuses a reason kNotedBy has for another, copied with its call: one more writer to check)
        for (const auto& w : where)
            CHECK_MESSAGE(w.substr(0, w.rfind(':')) == known->second.first, "given in ", w, ", not in ", known->second.first);
        CHECK_MESSAGE(where.size() == 1, "given by more than one writer");
    }
    for (const auto& [reason, _] : kNotedBy) CHECK_MESSAGE(given.count(reason), "kNotedBy names a reason no writer gives any more: ", reason);
}
