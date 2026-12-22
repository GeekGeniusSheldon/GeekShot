// The lit variants of the Ray tracing rows that change the game's own lighting programs (vk_rt.h): global illumination adds a
// term to a lit fragment stage's ambient light, and the reflections replace its environment-map lookup with a traced one. And of
// a mod's coat (vk_coat.h: snow over what faces the sky), which is asked for by the draw, not by a row, and goes with either. The
// rows change while the game runs, so a program is not patched when it is translated (every player's programs would carry it,
// rows on or off, and a row would take a restart): a patched copy of it, a variant, is made the first time a draw wants it and
// drawn with once its own pipelines are built (vk_draw.cpp draw: its graphics pipeline and, for the mesh fallback, its compute
// pipelines, each on a worker behind every build of the game's own, jobs_push_late). Until then the program's own is drawn with, so a row switched on shows no gap.
//
// A variant is a Program of its own: its stages' modules are made again from the SPIR-V the program cache keeps (the program's own
// may be let go once the precompile has built its pipelines), the fragment stage's with the patches. Its variant number differs
// from the program's, so its pipelines have keys of their own, and none of them is noted in the pipeline state lists
// (vk_draw.cpp graphics_pipeline). Its layout has the patches' descriptor sets after the program's own (Program::rt_gi,
// Program::rt_refl, Program::coat_set), bound by the draw's hooks (gi_bind_set, refl_bind_set, coat::bind_set).
#include "vk_rt.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "coat_view.h"   // (kFades)
#include "vk_coat.h"
#include "vk_internal.h"
#include "vk_jobs.h"
#include "vk_progcache.h"
#include "vk_shader.h"
#include "vk_texture.h"   // (texture_frame_no)
#include "vk_work.h"   // (after the others: its module destructions drain the recorder first, RX_VK_RECORDER=defer)

namespace mkwvk::rt {
namespace {

constexpr int kCoat = 4;

enum class Made : uint8_t { None, Building, Ready, Impossible };
struct Slot {
    Made made = Made::None;
    std::unique_ptr<Program> program;
};
struct Entry {
    const Program* plain = nullptr;
    Slot slot[8];   // (by what is wanted: 1 global illumination, 2 reflections, kCoat a mod's coat, or'ed)
};

std::mutex mu;
std::unordered_map<uint64_t, Entry> entries;   // (by the program's key and variant)
std::vector<std::unique_ptr<Program>> let_be;  // (variants of a program that is gone: a pipeline may still name one, so they stay)

std::vector<Program*> coming;                  // (the coat's variants coming in, Program::coat_fade below its last step; the render thread's)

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
    // (the coat first: the traced light goes into the ambient where the game has made it, and the coat's part of the ambient, its hue
    // taken out, stands on what they made of it. After them it finds the ambient of one program in three)
    const bool coated = (bits & kCoat) && coat::patch_fragment(code, plain.mesh || plain.fallback);
    bool gi = false;
    uint32_t refl = 0;
    if (bits & 1) gi = gi_patch_fragment(code);
    if (bits & 2) refl = refl_patch_fragment(code, gi);
    if (!gi && !refl && !coated) return nullptr;
    const uint32_t coat = 1 + (gi ? 1u : 0u) + (refl ? 1u : 0u);   // (its set, after the others: 1, 2 or 3)
    if (coated && !coat::patched_set(code, coat)) return nullptr;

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
    v->rt_gi = gi, v->rt_refl = (uint8_t)refl, v->coat_set = coated ? (uint8_t)coat : (uint8_t)0;
    // (a number of its own: its pipelines are keyed by it)
    v->variant = plain.variant ^ lit_mark(bits);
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

Program* lit_variant(const Program& plain, bool coated, bool ask) {
    const int m = mode();
    int bits = scene_supported() ? ((m & kGI) ? 1 : 0) | ((m & kRefl) ? 2 : 0) : 0;
    if (coated) bits |= kCoat;
    if (!bits || plain.compute || plain.failed || !plain.ready.load(std::memory_order_acquire)) return nullptr;
    // (a patch whose sets are not made yet waits for them: its draw hook makes them at the first draw after the row is on; one that
    // could not be made is not asked for: its program would name a set nothing binds)
    const int gs = (bits & 1) ? gi_state() : 1, rs = (bits & 2) ? refl_state() : 1;
    if (gs == 0 || rs == 0) return nullptr;
    if (gs == 2) bits &= ~1;
    if (rs == 2) bits &= ~2;
    // (those it cannot have, most programs of a scene for the coat: no lock for each of their draws)
    if (!bits || (plain.lit_none.load(std::memory_order_relaxed) >> bits & 1)) return nullptr;
    // (made: no lock, no lookup. The coat's have one place for all the rows' settings: the last one drawn with, if it is this one)
    const int quick = bits & kCoat ? 0 : bits;
    // (with the coat it is the one last drawn with, lit_drawn: kept until the next one draws, to draw with meanwhile)
    if (Program* ready = plain.rt_lit[quick].load(std::memory_order_acquire); ready && (ready->variant ^ plain.variant) == lit_mark(bits)) return ready;
    if (!ask) return nullptr;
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
        if (quick || !s.program->coat_set) const_cast<Program&>(plain).rt_lit[quick].store(s.program.get(), std::memory_order_release);
        return s.program.get();
    case Made::Impossible: const_cast<Program&>(plain).lit_none.fetch_or(static_cast<uint8_t>(1 << bits), std::memory_order_relaxed); return nullptr;
    case Made::Building: return nullptr;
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
            logf("vk: rt: the first lit variants made (program %016llx:%s%s%s)", (unsigned long long)snap->key,
                 bits & 1 ? " global illumination" : "", bits & 2 ? " reflections" : "", bits & kCoat ? " a mod's coat" : "");
    }, nullptr, [from, bits, key] {   // (it threw: settled as Impossible, never Building for ever. Must not throw)
        std::lock_guard lk(mu);
        const auto it = entries.find(key);
        if (it != entries.end() && it->second.plain == from && it->second.slot[bits].made == Made::Building)
            it->second.slot[bits].made = Made::Impossible;
    });
    return nullptr;
}

Program* lit_choice(const Program& plain, bool coated, bool rows, int nth) {
    if (nth == 0) return lit_variant(plain, coated, true);
    if (nth == 1 && coated) {
        Program* last = plain.rt_lit[0].load(std::memory_order_acquire);
        return last && last->coat_set ? last : nullptr;
    }
    return nth == 2 && coated && rows ? lit_variant(plain, false, false) : nullptr;
}

void lit_drawn(const Program& plain, Program& v) {
    if (!v.coat_set) return;
    std::atomic<Program*>& kept = const_cast<Program&>(plain).rt_lit[0];
    Program* last = kept.load(std::memory_order_acquire);
    if (last == &v) return;
    if (!v.coat_fade) {
        v.coat_fade = last && last->coat_fade ? last->coat_fade : (uint8_t)1;
        if (v.coat_fade < coat_view::kFades - 1) coming.push_back(&v);
    }
    kept.store(&v, std::memory_order_release);
}

void lit_present() {
    if (coming.empty() || texture_frame_no() % 4) return;   // (half a second at 60 frames a second)
    std::erase_if(coming, [](Program* v) { return ++v->coat_fade >= coat_view::kFades - 1; });
}

}   // namespace mkwvk::rt
