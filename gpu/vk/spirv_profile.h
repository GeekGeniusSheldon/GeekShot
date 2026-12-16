// (longshot, RX_VK_SPV_PROFILE) What a big SPIR-V module is made of, for Metal's slow compiles (reports/2026-11-14-spv-size.md).
//
// MoltenVK's Metal compiles of the biggest compute modules take 17-20 s each, some minutes, and crashed its compiler service. The
// precompile hand-off's slow compile line (vk_draw.cpp compile_watch_end, where the tree has it) gives a module's SPIR-V words only.
// With RX_VK_SPV_PROFILE=1 each module of a program translated in the run whose SPIR-V is over RX_VK_SPV_PROFILE_MIN words (100000
// by default) gets one line more, at most kLines lines a run (each line says its number and the cap; the first one past it says the
// cap was reached), with the key, variant and stage the slow compile's line names:
//   - its instructions by kind (count: functions, calls, loads, stores, access chains, image ops, atomics and compare-exchanges,
//     branches (switches among them), blocks, loops, selections, phis, barriers, OpArrayLength, Function and Private variables),
//     its largest function and its entry point, in words;
//   - the entry point with every call written out in place ("inlined"): SPIRV-Cross 6c09849f prints each SPIR-V function as an MSL
//     function `static inline __attribute__((always_inline))` (spirv_msl.cpp:37, emit_function_prototype 12116-12128), whatever its
//     SPIR-V function control says, so Metal's compiler gets that one function. Split by who the written-out words come from: the
//     entry point's own, NullShader's null_* helpers, the segmented binding's seg_* helpers, the texel codecs' texel_* functions
//     (their OpNames, spirv_emit_context.cpp 2444-2706 and 3040) and the rest (the global memory searches, the compare-exchange loops,
//     the shared memory helpers: unnamed), and the one function whose copies weigh most;
//   - what each of the Apple-only translation features adds, in SPIR-V words and in inlined words: the same program emitted again
//     with that one feature off (emit_measured, from vk_shader.cpp spv_profiled::EmitSPIRV): NullShader's guards
//     (Profile::emulate_null_descriptors, "nnul"), TexOrder's stored reads and image barriers (materialize_image_reads, "rord"),
//     MslDepth's bound (bound_forwarded_depth, "msld"), the texel codecs (RuntimeInfo::texel_codecs, "txcd") and the segmented
//     binding (RuntimeInfo::segmented, "seg"). EmitSPIRV turns the IR's pseudo-operations (a result's zero, sign, carry, overflow,
//     sparse and in-bounds flags) into Void as it emits them, so a second emission of the same IR leaves their few instructions out:
//     the features are measured against a second emission with every feature as it was (the line's "again" words), never against
//     the module itself, which nothing here changes.
// Unset (or 0), nothing here runs: no walk, no second emission, no line; the SPIR-V is the same byte for byte either way. The
// switches are read in vk_shader.cpp (env_on, env_int), the line printed there before a translated program is kept: this header has
// no Vulkan and no environment, plain code over the words and templates over the translator's Profile, RuntimeInfo and Bindings.
// tests/test_spv_profile.py checks it against the back end's synthetic modules (tests/seg_shader_ir.cpp's programs).
#pragma once

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace spirv_profile {

/// The most profile lines a run prints (the cap's own line aside)
constexpr int kLines = 200;
/// RX_VK_SPV_PROFILE_MIN's default: a module over this many SPIR-V words is profiled
constexpr int kMinWords = 100000;

/// Who the words of the entry point written out come from (a function's OpName: Category)
enum Category { kEntry, kNull, kSeg, kTexel, kOther, kCategories };
inline const char* category_name(int c) {
    static const char* const names[] = {"entry", "null", "seg", "texel", "other"};
    return c >= 0 && c < kCategories ? names[c] : "?";
}

struct Share {
    uint32_t functions = 0;   // (the module's functions of the category)
    uint32_t calls = 0;       // (OpFunctionCall instructions naming one, anywhere)
    uint64_t words = 0;       // (their own SPIR-V words, OpFunction to OpFunctionEnd)
    uint64_t inlined = 0;     // (the words their copies add to the entry point written out)
};

struct Counts {
    bool ok = false;   // (the words walk as a module with an entry point)
    uint64_t words = 0;
    uint32_t functions = 0, calls = 0, loads = 0, stores = 0, access_chains = 0, image_ops = 0, atomics = 0, cas = 0,
             branches = 0, labels = 0, loops = 0, selections = 0, switches = 0, phis = 0, barriers = 0, array_lengths = 0,
             function_vars = 0, private_vars = 0;
    uint64_t largest_words = 0;   // (the largest function's words, and its id)
    uint32_t largest_id = 0;
    uint64_t entry_words = 0;     // (the entry point's function's own words, and its id)
    uint32_t entry_id = 0;
    uint64_t inlined = 0;         // (the entry point with every call written out in place, saturating at kSaturated)
    Share share[kCategories];
    uint32_t top_id = 0;          // (the function, the entry point aside, whose copies weigh most: copies times words)
    uint64_t top_copies = 0, top_words = 0;
    std::string top_name;         // (its OpName, or %<id>)
};

/// Where the words and the written-out words stop counting: 10^15, past anything Metal compiles, and at most 16 digits on the line
constexpr uint64_t kSaturated = 1000000000000000ull;
inline uint64_t sat_add(uint64_t a, uint64_t b) { return a >= kSaturated - std::min(b, kSaturated) ? kSaturated : a + b; }
inline uint64_t sat_mul(uint64_t a, uint64_t b) { return a == 0 || b == 0 ? 0 : a > kSaturated / b ? kSaturated : std::min(a * b, kSaturated); }

/// Image instructions: OpImageTexelPointer (60), OpSampledImage to OpImageQuerySamples (86-107) and the sparse forms (305-316, 320)
inline bool image_op(uint32_t op) { return op == 60 || (op >= 86 && op <= 107) || (op >= 305 && op <= 316) || op == 320; }
/// Atomics: OpAtomicLoad to OpAtomicXor (227-242), the flag ones (318, 319), OpAtomicFMinEXT, OpAtomicFMaxEXT, OpAtomicFAddEXT
inline bool atomic_op(uint32_t op) { return (op >= 227 && op <= 242) || op == 318 || op == 319 || op == 5614 || op == 5615 || op == 6035; }

/// The category a function's name gives it (the entry point's is kEntry, whatever its name)
inline Category category_of(const std::string& name) {
    if (name.rfind("null_", 0) == 0) return kNull;
    if (name.rfind("seg_", 0) == 0) return kSeg;
    if (name.rfind("texel_", 0) == 0) return kTexel;
    return kOther;
}

/// The counts of the module in words[0, count); ok false (and everything 0) for words that are not a module or have no entry point
inline Counts count(const uint32_t* words, size_t count) {
    Counts c;
    if (count < 5 || words[0] != 0x07230203u) return c;
    struct Function {
        uint32_t id = 0;
        uint64_t words = 0;
        std::vector<uint32_t> callees;   // (one entry a call)
    };
    std::vector<Function> functions;
    std::unordered_map<uint32_t, size_t> index;   // (a function's id: its place in functions)
    std::unordered_map<uint32_t, std::string> names;
    uint32_t entry = 0;
    bool inside = false;
    size_t start = 0;
    for (size_t at = 5; at < count;) {
        const uint32_t op = words[at] & 0xFFFFu, length = words[at] >> 16;
        if (length == 0 || length > count - at) return Counts{};
        const uint32_t* w = words + at;
        switch (op) {
        case 5:   // OpName <id> <string>
            if (length >= 3) {
                const char* s = reinterpret_cast<const char*>(w + 2);
                names[w[1]] = std::string(s, std::find(s, s + (length - 2) * sizeof(uint32_t), '\0'));
            }
            break;
        case 15:   // OpEntryPoint <model> <function> ...
            if (length >= 3 && !entry) entry = w[2];
            break;
        case 54:   // OpFunction <type> <result> ...
            if (inside || length < 5) return Counts{};
            inside = true, start = at;
            index.emplace(w[2], functions.size());
            functions.push_back({w[2], 0, {}});
            c.functions++;
            break;
        case 56:   // OpFunctionEnd
            if (!inside) return Counts{};
            inside = false;
            functions.back().words = at + length - start;
            break;
        case 57:   // OpFunctionCall <type> <result> <function> ...
            c.calls++;
            if (inside && length >= 4) functions.back().callees.push_back(w[3]);
            break;
        case 59:   // OpVariable <type> <result> <storage class>
            if (length >= 4) {
                c.function_vars += w[3] == 7;   // (Function)
                c.private_vars += w[3] == 6;    // (Private)
            }
            break;
        case 61: c.loads++; break;
        case 62: c.stores++; break;
        case 65: case 66: case 67: case 70: c.access_chains++; break;
        case 68: c.array_lengths++; break;
        case 224: case 225: c.barriers++; break;
        case 230: case 231: c.cas++; break;
        case 245: c.phis++; break;
        case 246: c.loops++; break;
        case 247: c.selections++; break;
        case 248: c.labels++; break;
        case 249: case 250: c.branches++; break;
        case 251: c.branches++, c.switches++; break;
        default: break;
        }
        c.image_ops += image_op(op);
        c.atomics += atomic_op(op);
        at += length;
    }
    const auto entry_at = index.find(entry);
    if (inside || entry_at == index.end()) return Counts{};
    c.words = std::min<uint64_t>(count, kSaturated);
    c.entry_id = entry;
    c.entry_words = functions[entry_at->second].words;
    const auto name_of = [&](uint32_t id) {
        const auto n = names.find(id);
        return n != names.end() && !n->second.empty() ? n->second : "%" + std::to_string(id);
    };
    std::vector<Category> category(functions.size(), kOther);
    for (size_t i = 0; i < functions.size(); i++) {
        const auto n = names.find(functions[i].id);
        category[i] = i == entry_at->second ? kEntry : n != names.end() ? category_of(n->second) : kOther;
        c.share[category[i]].functions++;
        c.share[category[i]].words += functions[i].words;
        if (functions[i].words > c.largest_words) c.largest_words = functions[i].words, c.largest_id = functions[i].id;
    }
    for (const Function& f : functions)
        for (const uint32_t callee : f.callees)
            if (const auto k = index.find(callee); k != index.end()) c.share[category[k->second]].calls++;
    // (each function's copies in the entry point written out: 1 for the entry point, and a callee as many as its callers' copies
    // times their calls of it, its callers taken first: the reverse of a depth-first post-order from the entry point. SPIR-V for
    // shaders has no recursion; a call back into a function on the path is not followed)
    std::vector<uint8_t> state(functions.size(), 0);   // (0 unseen, 1 on the path, 2 done)
    std::vector<size_t> post;
    std::vector<std::pair<size_t, size_t>> stack{{entry_at->second, 0}};
    state[entry_at->second] = 1;
    while (!stack.empty()) {
        auto& [f, next] = stack.back();
        if (next < functions[f].callees.size()) {
            const auto k = index.find(functions[f].callees[next++]);
            if (k != index.end() && state[k->second] == 0) state[k->second] = 1, stack.push_back({k->second, 0});
            continue;
        }
        state[f] = 2;
        post.push_back(f);
        stack.pop_back();
    }
    std::vector<uint64_t> copies(functions.size(), 0);
    copies[entry_at->second] = 1;
    for (auto f = post.rbegin(); f != post.rend(); ++f)
        for (const uint32_t callee : functions[*f].callees)
            if (const auto k = index.find(callee); k != index.end() && k->second != *f)
                copies[k->second] = sat_add(copies[k->second], copies[*f]);
    uint64_t top = 0;
    for (size_t i = 0; i < functions.size(); i++) {
        const uint64_t weight = sat_mul(copies[i], functions[i].words);
        c.inlined = sat_add(c.inlined, weight);
        c.share[category[i]].inlined = sat_add(c.share[category[i]].inlined, weight);
        if (category[i] != kEntry && weight > top)
            top = weight, c.top_id = functions[i].id, c.top_copies = copies[i], c.top_words = functions[i].words;
    }
    if (c.top_id) c.top_name = name_of(c.top_id);
    c.ok = true;
    return c;
}

/// The Apple-only features measure re-emits without
enum Feature { kNnul, kRord, kMsld, kTxcd, kSegmented, kFeatures };
inline const char* feature_name(int f) {
    static const char* const names[] = {"nnul", "rord", "msld", "txcd", "seg"};
    return f >= 0 && f < kFeatures ? names[f] : "?";
}

/// What measure found: the second emission's words, and what each feature adds to it
struct FeatureWords {
    enum State : int8_t { kNotMeasured, kOff, kMeasured, kFailed };
    State again = kNotMeasured;           // (the second emission with every feature as it was: kMeasured, or kFailed)
    uint64_t again_words = 0, again_inlined = 0;
    struct One {
        State state = kNotMeasured;       // (kOff: the feature is not on for this module)
        int64_t words = 0, inlined = 0;   // (the second emission's less the one without the feature)
    } feature[kFeatures];
};

/// The same program emitted again (emit(profile, runtime_info, bindings) -> the SPIR-V words, from bindings as they were before the
/// module's own emission) with every feature as it was, then once without each feature that is on: Profile's
/// emulate_null_descriptors, materialize_image_reads and bound_forwarded_depth, RuntimeInfo's texel_codecs and segmented. An emission
/// that throws is that feature's kFailed (or every feature's, for the first); nothing it does reaches the module already made
template <class Profile, class RuntimeInfo, class Bindings, class Emit>
FeatureWords measure(const Profile& profile, const RuntimeInfo& runtime_info, const Bindings& before, Emit&& emit) {
    FeatureWords out;
    const auto run = [&](const Profile& p, const RuntimeInfo& r, Counts& c) {
        try {
            Bindings b{before};
            const std::vector<uint32_t> code = emit(p, r, b);
            c = count(code.data(), code.size());
            return c.ok;
        } catch (...) {   // (a diagnostic: whatever the emission throws is that measure's failure)
            return false;
        }
    };
    Counts again;
    if (!run(profile, runtime_info, again)) {
        out.again = FeatureWords::kFailed;
        return out;
    }
    out.again = FeatureWords::kMeasured, out.again_words = again.words, out.again_inlined = again.inlined;
    const auto without = [&](Feature f, bool is_on, const Profile& p, const RuntimeInfo& r) {
        FeatureWords::One& one = out.feature[f];
        if (!is_on) {
            one.state = FeatureWords::kOff;
            return;
        }
        Counts c;
        if (!run(p, r, c)) {
            one.state = FeatureWords::kFailed;
            return;
        }
        one.state = FeatureWords::kMeasured;
        one.words = static_cast<int64_t>(again.words) - static_cast<int64_t>(c.words);
        one.inlined = static_cast<int64_t>(again.inlined) - static_cast<int64_t>(c.inlined);
    };
    {
        Profile p{profile};
        p.emulate_null_descriptors = false;
        without(kNnul, profile.emulate_null_descriptors, p, runtime_info);
    }
    {
        Profile p{profile};
        p.materialize_image_reads = false;
        without(kRord, profile.materialize_image_reads, p, runtime_info);
    }
    {
        Profile p{profile};
        p.bound_forwarded_depth = false;
        without(kMsld, profile.bound_forwarded_depth, p, runtime_info);
    }
    {
        RuntimeInfo r{runtime_info};
        r.texel_codecs.clear();
        without(kTxcd, !runtime_info.texel_codecs.empty(), profile, r);
    }
    {
        RuntimeInfo r{runtime_info};
        r.segmented.clear();
        without(kSegmented, !runtime_info.segmented.empty(), profile, r);
    }
    return out;
}

/// The lines printed so far this run (and the cap's line, once)
inline std::atomic<int>& lines_used() {
    static std::atomic<int> n{0};
    return n;
}
/// Whether a line is still to be had (measure is skipped once the cap is reached: nothing would print it)
inline bool lines_left() { return lines_used().load(std::memory_order_relaxed) < kLines; }
/// The number of the line about to be printed, 1 to kLines; 0: past the cap, *cap_line set for the first one past it (its line
/// says the cap was reached)
inline int take_line(bool* cap_line) {
    const int n = lines_used().fetch_add(1, std::memory_order_relaxed) + 1;
    *cap_line = n == kLines + 1;
    return n <= kLines ? n : 0;
}

/// The measures emit_measured made, until vk_shader.cpp spv_profile_lines prints the module's line, by the module's words (its
/// size and an FNV-1a hash of them: the same words are the same module, whichever translation made them). One measured and never
/// printed (a seed trial left out, a translation that threw after its emission) stays until kKept are held; then all are dropped
constexpr size_t kKept = 512;
inline uint64_t module_key(const uint32_t* words, size_t count) {
    uint64_t h = 0xCBF29CE484222325ull ^ count;
    for (size_t i = 0; i < count; i++) h = (h ^ words[i]) * 1099511628211ull;
    return h;
}
struct Store {
    std::mutex mutex;
    std::unordered_map<uint64_t, FeatureWords> by_module;
};
inline Store& store() {
    static Store s;
    return s;
}
inline void keep(const std::vector<uint32_t>& code, const FeatureWords& f) {
    const uint64_t key = module_key(code.data(), code.size());
    Store& s = store();
    std::lock_guard lock(s.mutex);
    if (s.by_module.size() >= kKept) s.by_module.clear();
    s.by_module[key] = f;
}
/// The measure kept for these words, or one that says kNotMeasured; taken out of the store with take
inline FeatureWords find(const uint32_t* words, size_t count, bool take) {
    const uint64_t key = module_key(words, count);
    Store& s = store();
    std::lock_guard lock(s.mutex);
    const auto it = s.by_module.find(key);
    if (it == s.by_module.end()) return {};
    const FeatureWords f = it->second;
    if (take) s.by_module.erase(it);
    return f;
}
inline FeatureWords take(const uint32_t* words, size_t count) { return find(words, count, true); }

/// EmitSPIRV as the translator calls it (emit(profile, runtime_info, bindings) -> the module's words). With is_on, a module over min
/// words and a line still to be had, also measure, kept for the module's line (keep) and given to *measured when that is not null;
/// words measured already and not yet printed are not measured again (the seed's precompile translates a program once for each of
/// its texture answers it tries, vk_shader.cpp seed_compute, and a try may make the words another made). With is_on false: emit
/// once and nothing else, the same call with the same arguments
template <class Profile, class RuntimeInfo, class Bindings, class Emit>
std::vector<uint32_t> emit_measured(bool is_on, size_t min, const Profile& profile, const RuntimeInfo& runtime_info, Bindings& bindings,
                                    Emit&& emit, FeatureWords* measured = nullptr) {
    if (!is_on) return emit(profile, runtime_info, bindings);
    const Bindings before{bindings};
    std::vector<uint32_t> code = emit(profile, runtime_info, bindings);
    if (code.size() > min && lines_left()) {
        FeatureWords f = find(code.data(), code.size(), false);
        if (f.again == FeatureWords::kNotMeasured) {
            f = measure(profile, runtime_info, before, emit);
            keep(code, f);
        }
        if (measured) *measured = f;
    }
    return code;
}

/// The first line (before line 1): the switch and the cap
inline std::string intro(size_t min) {
    char b[256];
    std::snprintf(b, sizeof b, "vk: spv profile: on (RX_VK_SPV_PROFILE), modules over %zu SPIR-V words translated this run, at most %d lines",
                  min, kLines);
    return b;
}
/// The line past the cap, once
inline std::string cap_reached() {
    char b[160];
    std::snprintf(b, sizeof b, "vk: spv profile: %d lines printed, the cap; no more modules profiled this run (RX_VK_SPV_PROFILE)", kLines);
    return b;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
inline void appendf(std::string& s, const char* fmt, ...) {
    char b[512];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    s += b;
}

/// Line n of the cap: kind, key, variant and stage as the precompile hand-off's slow compile line has them (its vk_draw.cpp
/// compute_tag, graphics_tag); the entry point written out ("inlined"), by origin (each with the calls naming its functions); what
/// each feature adds, SPIR-V words / written-out words ("off": not on for this module; "again": the second emission's words they are
/// measured from); the heaviest callee (its copies and words); the largest function and the entry point; the counts ("var"
/// Function+Private). Under 1000 characters with every count at its widest and every word count saturated (vk_main.cpp vlogf's
/// line is 1024 bytes)
inline std::string line(int n, const char* kind, uint64_t key, uint64_t variant, const char* stage, const Counts& c, const FeatureWords& f) {
    std::string s;
    appendf(s, "vk: spv profile %d/%d: %s %016" PRIx64 " variant %016" PRIx64 ", %s, %" PRIu64 " SPIR-V words", n, kLines, kind, key,
            variant, stage, c.words);
    if (!c.ok) return s + ": not a module";
    // (what matters most first: the entry point written out, by origin with the calls naming each; what each feature adds)
    appendf(s, "; inlined %" PRIu64 " = entry %" PRIu64, c.inlined, c.share[kEntry].inlined);
    for (int k = kEntry + 1; k < kCategories; k++)
        appendf(s, " + %s %" PRIu64 " (%u calls)", category_name(k), c.share[k].inlined, c.share[k].calls);
    if (f.again == FeatureWords::kNotMeasured) {
        s += "; features not measured";
    } else if (f.again == FeatureWords::kFailed) {
        s += "; features: the second emission failed";
    } else {
        s += "; adds";
        for (int k = 0; k < kFeatures; k++) {
            const FeatureWords::One& one = f.feature[k];
            if (one.state == FeatureWords::kMeasured)
                appendf(s, " %s %" PRId64 "/%" PRId64, feature_name(k), one.words, one.inlined);
            else
                appendf(s, " %s %s", feature_name(k), one.state == FeatureWords::kOff ? "off" : one.state == FeatureWords::kFailed ? "failed" : "-");
        }
        appendf(s, " (again %" PRIu64 ")", f.again_words);
    }
    if (c.top_id) appendf(s, "; top %.24s x%" PRIu64 " of %" PRIu64, c.top_name.c_str(), c.top_copies, c.top_words);
    appendf(s, "; largest fn %" PRIu64 ", entry %" PRIu64, c.largest_words, c.entry_words);
    appendf(s, "; fn %u call %u load %u store %u chain %u image %u atomic %u cas %u branch %u block %u loop %u select %u phi %u "
               "barrier %u length %u var %u+%u",
            c.functions, c.calls, c.loads, c.stores, c.access_chains, c.image_ops, c.atomics, c.cas, c.branches, c.labels, c.loops,
            c.selections, c.phis, c.barriers, c.array_lengths, c.function_vars, c.private_vars);
    return s;
}

} // namespace spirv_profile
