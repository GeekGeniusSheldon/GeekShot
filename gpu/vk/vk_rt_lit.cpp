// The lit variants of the Ray tracing rows that change the game's own lighting programs (vk_rt.h): global illumination adds a
// term to a lit fragment stage's ambient light, and the reflections replace its environment-map lookup with a traced one. The
// rows change while the game runs, so a program is not patched when it is translated (every player's programs would carry it,
// rows on or off, and a row would take a restart): a patched copy of it, a variant, is made the first time a draw wants it and
// drawn with once its own pipelines are built (vk_draw.cpp draw: its graphics pipeline and, for the mesh fallback, its compute
// pipelines, each on a worker behind every build of the game's own, jobs_push_late). Until then the program's own is drawn with, so a row switched on shows no gap.
//
// A variant is a Program of its own: its stages' modules are made again from the SPIR-V the program cache keeps (the program's own
// may be let go once the precompile has built its pipelines), the fragment stage's with the patches. Its variant number differs
// from the program's, so its pipelines have keys of their own, and none of them is noted in the pipeline state lists
// (vk_draw.cpp graphics_pipeline). Its layout has the patches' descriptor sets after the program's own (Program::rt_gi,
// Program::rt_refl), bound by the draw's hooks (gi_bind_set, refl_bind_set).
#include "vk_rt.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "vk_internal.h"
#include "vk_jobs.h"
#include "vk_progcache.h"
#include "vk_shader.h"
#include "vk_work.h"   // (after the others: its module destructions drain the recorder first, RX_VK_RECORDER=defer)

namespace mkwvk::rt {
namespace {

enum class Made : uint8_t { None, Building, Ready, Impossible };
struct Slot {
    Made made = Made::None;
    std::unique_ptr<Program> program;
};
struct Entry {
    const Program* plain = nullptr;
    Slot slot[4];   // (by the rows wanted: 1 global illumination, 2 reflections, 3 both)
};

std::mutex mu;
std::unordered_map<uint64_t, Entry> entries;   // (by the program's key and variant)
std::vector<std::unique_ptr<Program>> let_be;  // (variants of a program that is gone: a pipeline may still name one, so they stay)

uint64_t entry_key(const Program& p) { return (p.key * 0x9e3779b97f4a7c15ull) ^ (p.variant + 0x517cc1b727220a95ull); }

/// What make() reads of a program, copied while the program is known to stand (lit_variant, under the draw that names it): the
/// late job runs after, when the program may have been made again or let go, so it reads this copy alone
std::unique_ptr<Program> snapshot(const Program& plain) {
    auto c = std::make_unique<Program>();
    c->key = plain.key, c->variant = plain.variant;
    c->failed = plain.failed, c->compute = plain.compute;
    c->stages = plain.stages;
    c->workgroup = plain.workgroup, c->shared_memory = plain.shared_memory;
    c->mesh = plain.mesh, c->curve = plain.curve;
    c->fallback = plain.fallback, c->fallback_task = plain.fallback_task, c->fallback_topology = plain.fallback_topology;
    c->fallback_vertices_per_workgroup = plain.fallback_vertices_per_workgroup;
    c->fallback_record_words = plain.fallback_record_words, c->fallback_payload_words = plain.fallback_payload_words;
    c->fallback_task_threads = plain.fallback_task_threads;
    c->answers = plain.answers, c->questions = plain.questions;
    std::copy(std::begin(plain.codes), std::end(plain.codes), std::begin(c->codes));
    return c;
}

/// The variant for `bits` of plain (a snapshot), or null: the program takes no patch, or a stage's SPIR-V is not to be had
std::unique_ptr<Program> make(const Program& plain, int bits) {
    if (plain.failed || plain.compute || plain.stages.empty()) return nullptr;
    size_t fragment = plain.stages.size();
    for (size_t k = 0; k < plain.stages.size(); k++)
        if (plain.stages[k].vk_stage == VK_SHADER_STAGE_FRAGMENT_BIT) fragment = k;
    if (fragment == plain.stages.size()) return nullptr;
    // (the fragment stage first: most programs are not lit, and take no patch)
    std::vector<uint32_t> code;
    if (!program_cache_stage_code(plain, fragment, code)) return nullptr;
    bool gi = false;
    uint32_t refl = 0;
    if (bits & 1) gi = gi_patch_fragment(code);
    if (bits & 2) refl = refl_patch_fragment(code, gi);
    if (!gi && !refl) return nullptr;

    auto v = std::make_unique<Program>();
    v->key = plain.key;
    v->stages = plain.stages;
    v->workgroup = plain.workgroup, v->shared_memory = plain.shared_memory;
    v->mesh = plain.mesh, v->curve = plain.curve;
    v->fallback = plain.fallback, v->fallback_task = plain.fallback_task, v->fallback_topology = plain.fallback_topology;
    v->fallback_vertices_per_workgroup = plain.fallback_vertices_per_workgroup;
    v->fallback_record_words = plain.fallback_record_words, v->fallback_payload_words = plain.fallback_payload_words;
    v->fallback_task_threads = plain.fallback_task_threads;
    v->answers = plain.answers, v->questions = plain.questions;
    std::copy(std::begin(plain.codes), std::end(plain.codes), std::begin(v->codes));
    v->rt_gi = gi, v->rt_refl = (uint8_t)refl;
    // (a number of its own: its pipelines are keyed by it)
    v->variant = plain.variant ^ (0x5254000000000000ull | (uint64_t)bits << 48 | 0x4c49);
    bool ok = true;
    for (size_t k = 0; k < v->stages.size() && ok; k++) {
        Stage& st = v->stages[k];
        std::vector<uint32_t> own;
        const std::vector<uint32_t>* words = &code;
        if (k != fragment) {
            ok = program_cache_stage_code(plain, k, own);
            words = &own;
        }
        st.module = ok ? make_module(*words, plain.key, nullptr) : VK_NULL_HANDLE;
        ok = ok && st.module != VK_NULL_HANDLE;
        st.code_at = 0, st.code_words = 0;   // (its module stays: nothing lets it go or makes it again)
    }
    if (!ok) {
        for (Stage& st : v->stages)
            if (st.module && (st.module != plain.stages[&st - v->stages.data()].module)) vkDestroyShaderModule(dev.device, st.module, nullptr);
        return nullptr;
    }
    v->ready.store(true, std::memory_order_release);
    return v;
}

}   // namespace

Program* lit_variant(const Program& plain) {
    const int m = mode();
    int bits = ((m & kGI) ? 1 : 0) | ((m & kRefl) ? 2 : 0);
    if (!bits || !scene_supported() || plain.compute || plain.failed || !plain.ready.load(std::memory_order_acquire)) return nullptr;
    // (a patch whose sets are not made yet waits for them: its draw hook makes them at the first draw after the row is on; one that
    // could not be made is not asked for: its program would name a set nothing binds)
    const int gs = (bits & 1) ? gi_state() : 1, rs = (bits & 2) ? refl_state() : 1;
    if (gs == 0 || rs == 0) return nullptr;
    if (gs == 2) bits &= ~1;
    if (rs == 2) bits &= ~2;
    if (!bits) return nullptr;
    if (Program* ready = plain.rt_lit[bits].load(std::memory_order_acquire)) return ready;   // (made: no lock, no lookup)
    std::lock_guard lk(mu);
    Entry& e = entries[entry_key(plain)];
    if (e.plain != &plain) {   // (new, or the program was made again: what was made for the one before stays, unused)
        for (Slot& s : e.slot)
            if (s.program) let_be.push_back(std::move(s.program));
        e = Entry{};
        e.plain = &plain;
    }
    Slot& s = e.slot[bits];
    switch (s.made) {
    case Made::Ready:   // (noted on the program, which stands while its draw is recorded; the variant is never freed: let_be)
        const_cast<Program&>(plain).rt_lit[bits].store(s.program.get(), std::memory_order_release);
        return s.program.get();
    case Made::Building:
    case Made::Impossible: return nullptr;
    case Made::None: break;
    }
    s.made = Made::Building;
    const Program* from = &plain;   // (compared, never read, in the job: the program may be gone by then)
    const uint64_t key = entry_key(plain);
    std::shared_ptr<Program> snap = snapshot(plain);
    jobs_push_late([from, snap, bits, key] {   // (behind the game's own builds: no draw waits for a variant)
        std::unique_ptr<Program> v = make(*snap, bits);
        std::lock_guard lk(mu);
        const auto it = entries.find(key);
        if (it == entries.end() || it->second.plain != from) {   // (the program is gone meanwhile)
            if (v) let_be.push_back(std::move(v));
            return;
        }
        Slot& s = it->second.slot[bits];
        s.made = v ? Made::Ready : Made::Impossible;
        s.program = std::move(v);
        static std::atomic<int> told{0};
        if (s.program && told++ < 6)
            logf("vk: rt: the first lit variants made (program %016llx, %s%s)", (unsigned long long)snap->key,
                 (bits & 1) ? "global illumination" : "", (bits & 2) ? ((bits & 1) ? " and reflections" : "reflections") : "");
    }, nullptr, [from, bits, key] {   // (it threw: settled as Impossible, never Building for ever. Must not throw)
        std::lock_guard lk(mu);
        const auto it = entries.find(key);
        if (it != entries.end() && it->second.plain == from && it->second.slot[bits].made == Made::Building)
            it->second.slot[bits].made = Made::Impossible;
    });
    return nullptr;
}

}   // namespace mkwvk::rt
