// (longshot, MetalScratch) What each SPIR-V module asks of memory per invocation, and when the pipelines that run it are first bound,
// for Metal's private memory (reports/2026-11-14-metal-scratch.md). In run 22 the process's IOAccelerator memory grew from 17 to
// 53 GB in steps of gigabytes as programs ran for the first time, with no pipeline made and the renderer's own memory flat. A
// program's local memory (Maxwell LDL/STL) is a Private array of the size the program declares (the SPH's, or a compute program's
// control section's: spirv_emit_context.cpp DefineLocalMemory), which SPIRV-Cross makes a thread array of the entry point; a GPU
// backs such an array with memory for every thread it can keep resident. Log-only, and only with RX_VK_LMEM_LOG=1 (macOS only):
// nothing here changes a module, a pipeline or a draw, and with the switch unset nothing is scanned or kept.
//  - scan(): from a module's words, the bytes of its Private variables (per invocation), of its Function variables (each function's
//    once), of its Workgroup variables (per workgroup), the largest Private or Function variable with how many of its access chains
//    index it with a computed value, and a compute module's local size. Sizes as declared: scalars and vectors packed, arrays
//    their length times their element, structs their members' sum, pointers 8.
//  - Modules: vk_progcache.cpp notes every module where it notes its phis (each translated program and each one read from the
//    program cache): a line for each module of at least RX_VK_LMEM_LOG_MIN bytes a thread (Private and Function; 1024), at most
//    kModuleLines of them, and a count by size every kSummaryEvery modules.
//  - First binds: vk_draw.cpp tells each pipeline bound (the game's compute and graphics programs, mesh fallbacks); once a second
//    at most, a line counts the pipelines bound for the first time since the last line, names those whose programs ask for at
//    least the minimum, and gives the driver's memory in use (vk_draw.cpp private_memory_bound), to set beside the memory samples.
// tests/test_private_memory.py checks the scan against an independent reading of the back end's modules.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace private_memory {

/// What a module asks of memory, as declared; ok false for words that do not walk as a module (every count then 0)
struct Sizes {
    bool ok = false;
    uint64_t private_bytes = 0, function_bytes = 0, workgroup_bytes = 0;
    uint32_t private_vars = 0, function_vars = 0, workgroup_vars = 0;
    uint64_t largest = 0;              // (the largest Private or Function variable)
    uint32_t largest_chains = 0;       // (access chains based on it)
    uint32_t largest_computed = 0;     // (of them, those whose first index is not a constant)
    uint32_t local_size[3] = {0, 0, 0};   // (OpExecutionMode LocalSize, or LocalSizeId's constants; 0 without)
    /// Per invocation: Private and Function
    uint64_t per_thread() const { return private_bytes + function_bytes; }
};

constexpr uint64_t kSaturated = uint64_t{1} << 40;

inline uint64_t add_sat(uint64_t a, uint64_t b) {
    return std::min(kSaturated, a + b);
}
inline uint64_t mul_sat(uint64_t a, uint64_t b) {
    return a && b > kSaturated / a ? kSaturated : std::min(kSaturated, a * b);
}

/// (GiantCompile2) A module's local memory weight, the precompile's measure of a heavy compile (precompile_handoff.h
/// heavy_compile; vk_progcache.cpp note_local_weight, whatever the switch): its largest array's access chains times its 32-bit words
inline uint64_t local_weight(uint32_t largest_chains, uint64_t largest_bytes) { return uint64_t{largest_chains} * (largest_bytes / 4); }

inline Sizes scan(const uint32_t* w, size_t count) {
    Sizes s;
    if (!w || count < 5 || w[0] != 0x07230203u) return s;
    enum : uint32_t { kWorkgroup = 4, kPrivate = 6, kFunction = 7 };
    std::unordered_map<uint32_t, uint64_t> size;                         // (type id: bytes)
    std::unordered_map<uint32_t, uint64_t> constant;                     // (constant id: value)
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> pointer; // (pointer type id: storage class, pointee)
    struct Var { uint64_t bytes; uint32_t chains, computed; };
    std::unordered_map<uint32_t, Var> vars;                              // (Private and Function variables)
    uint32_t size_ids[3] = {0, 0, 0};
    for (size_t at = 5; at < count;) {
        const uint32_t op = w[at] & 0xFFFFu, n = w[at] >> 16;
        if (n == 0 || n > count - at) return Sizes{};
        const uint32_t* a = w + at;
        switch (op) {
        case 20: if (n >= 2) size[a[1]] = 1; break;                                          // OpTypeBool
        case 21: case 22: if (n >= 3) size[a[1]] = a[2] / 8; break;                          // OpTypeInt, OpTypeFloat
        case 23: case 24:                                                                    // OpTypeVector, OpTypeMatrix
            if (n >= 4) size[a[1]] = mul_sat(size.count(a[2]) ? size[a[2]] : 0, a[3]);
            break;
        case 28:                                                                             // OpTypeArray
            if (n >= 4) size[a[1]] = mul_sat(size.count(a[2]) ? size[a[2]] : 0, constant.count(a[3]) ? constant[a[3]] : 0);
            break;
        case 30: {                                                                           // OpTypeStruct
            uint64_t total = 0;
            for (uint32_t i = 2; i < n; i++) total = add_sat(total, size.count(a[i]) ? size[a[i]] : 0);
            if (n >= 2) size[a[1]] = total;
            break;
        }
        case 32:                                                                             // OpTypePointer
            if (n >= 4) size[a[1]] = 8, pointer[a[1]] = {a[2], a[3]};
            break;
        case 43: case 50:                                                                    // OpConstant, OpSpecConstant
            if (n >= 4) constant[a[2]] = n >= 5 ? (uint64_t{a[4]} << 32 | a[3]) : a[3];
            break;
        case 16:                                                                             // OpExecutionMode LocalSize
            if (n >= 6 && a[2] == 17) s.local_size[0] = a[3], s.local_size[1] = a[4], s.local_size[2] = a[5];
            break;
        case 331:                                                                            // OpExecutionModeId LocalSizeId
            if (n >= 6 && a[2] == 38) size_ids[0] = a[3], size_ids[1] = a[4], size_ids[2] = a[5];
            break;
        case 59: {                                                                           // OpVariable
            if (n < 4) break;
            const auto p = pointer.find(a[1]);
            if (p == pointer.end()) break;
            const uint64_t bytes = size.count(p->second.second) ? size[p->second.second] : 0;
            if (a[3] == kPrivate) s.private_bytes = add_sat(s.private_bytes, bytes), s.private_vars++;
            else if (a[3] == kFunction) s.function_bytes = add_sat(s.function_bytes, bytes), s.function_vars++;
            else if (a[3] == kWorkgroup) s.workgroup_bytes = add_sat(s.workgroup_bytes, bytes), s.workgroup_vars++;
            if (a[3] == kPrivate || a[3] == kFunction) vars[a[2]] = Var{bytes, 0, 0};
            break;
        }
        case 65: case 66: case 67: {                                                         // OpAccessChain, InBounds, Ptr
            if (n < 5) break;
            const auto v = vars.find(a[3]);
            if (v == vars.end()) break;
            v->second.chains++;
            if (!constant.count(a[4])) v->second.computed++;
            break;
        }
        default: break;
        }
        at += n;
    }
    for (int i = 0; i < 3; i++)
        if (size_ids[i] && constant.count(size_ids[i])) s.local_size[i] = static_cast<uint32_t>(constant[size_ids[i]]);
    // (the largest; between equals the one with the most computed accesses, then the lowest id: the same answer every run)
    std::vector<std::pair<uint32_t, Var>> order(vars.begin(), vars.end());
    std::sort(order.begin(), order.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    for (const auto& entry : order) {
        const Var& v = entry.second;
        if (v.bytes > s.largest || (v.bytes == s.largest && v.computed > s.largest_computed))
            s.largest = v.bytes, s.largest_chains = v.chains, s.largest_computed = v.computed;
    }
    s.ok = true;
    return s;
}

/// Vulkan's stage bits, by their values (fixed by the specification): the names the slow compile's line uses
inline const char* stage_name(uint32_t bits) {
    return bits == 0x20 ? "compute" : bits == 0x1 ? "vertex" : bits == 0x10 ? "fragment" : bits == 0x40 ? "task" : bits == 0x80 ? "mesh"
                                                                                                                          : "stage";
}
/// A program's kind as vk_shader.cpp's spv_profile_lines names it
inline const char* kind_name(bool compute, bool fallback, uint32_t bits) {
    return compute ? "compute" : fallback && bits == 0x20 ? "mesh fallback" : fallback ? "mesh fallback graphics" : "graphics";
}

/// RX_VK_LMEM_LOG: on macOS only (Metal's private memory is what it measures); elsewhere always off, whatever the variable says
inline bool on() {
#if defined(__APPLE__)
    static const bool on = [] {
        const char* v = std::getenv("RX_VK_LMEM_LOG");
        return v && v[0] && v[0] != '0';
    }();
    return on;
#else
    return false;
#endif
}
/// RX_VK_LMEM_LOG_MIN: the bytes a thread from which a module or a first bind is named (1024)
inline uint64_t min_bytes() {
    static const uint64_t min = [] {
        const char* v = std::getenv("RX_VK_LMEM_LOG_MIN");
        return v && *v ? std::strtoull(v, nullptr, 10) : uint64_t{1024};
    }();
    return min;
}

constexpr uint32_t kModuleLines = 2000;   // (named modules at most; the count by size goes on)
constexpr uint32_t kSummaryEvery = 4096;  // (modules noted between two counts by size)
constexpr uint32_t kNamedFirstBinds = 8;  // (first binds named in one line at most)

inline std::string module_line(const char* kind, uint64_t key, uint64_t variant, const char* stage, const Sizes& s, size_t words) {
    char b[640];
    int n = std::snprintf(b, sizeof b,
                          "vk: private memory: %s %016llx variant %016llx, %s stage: %llu B a thread in %u Private variables, %llu B in %u "
                          "Function variables (the largest %llu B, %u of its %u access chains at computed indexes), %llu B of workgroup "
                          "memory",
                          kind, (unsigned long long)key, (unsigned long long)variant, stage, (unsigned long long)s.private_bytes,
                          s.private_vars, (unsigned long long)s.function_bytes, s.function_vars, (unsigned long long)s.largest,
                          s.largest_computed, s.largest_chains, (unsigned long long)s.workgroup_bytes);
    if (n > 0 && s.local_size[0] && (size_t)n < sizeof b)
        n += std::snprintf(b + n, sizeof b - n, ", local size %ux%ux%u", s.local_size[0], s.local_size[1], s.local_size[2]);
    if (n > 0 && (size_t)n < sizeof b) std::snprintf(b + n, sizeof b - n, "; %zu SPIR-V words (RX_VK_LMEM_LOG)", words);
    return b;
}

/// Modules noted so far: each (key, variant, stage index, words) once, by its bytes a thread
struct Census {
    std::mutex mu;
    std::unordered_set<std::string> seen;
    uint32_t noted = 0, named = 0;
    uint32_t buckets[6] = {0, 0, 0, 0, 0, 0};   // (0, below 1 KB, 4 KB, 16 KB, 64 KB, and more)
    uint64_t largest = 0;
    std::string largest_name;

    static int bucket(uint64_t b) { return b == 0 ? 0 : b < 1024 ? 1 : b < 4096 ? 2 : b < 16384 ? 3 : b < 65536 ? 4 : 5; }
    std::string summary_locked() const {
        char b[512];
        std::snprintf(b, sizeof b,
                      "vk: private memory: %u modules noted, by bytes a thread (Private and Function): 0: %u, 1-1023: %u, 1024-4095: %u, "
                      "4096-16383: %u, 16384-65535: %u, 65536 and more: %u; the largest %llu B%s%s (RX_VK_LMEM_LOG)",
                      noted, buckets[0], buckets[1], buckets[2], buckets[3], buckets[4], buckets[5], (unsigned long long)largest,
                      largest_name.empty() ? "" : ", ", largest_name.c_str());
        return b;
    }
    /// The lines to log for one module (none when it was noted already): its own when it asks for at least min bytes (until the
    /// cap, then one line saying so), and the count by size every kSummaryEvery modules
    std::vector<std::string> note(const char* kind, uint64_t key, uint64_t variant, size_t stage_index, const char* stage, const Sizes& s,
                                  size_t words, uint64_t min) {
        std::vector<std::string> lines;
        char id[96];
        std::snprintf(id, sizeof id, "%016llx/%016llx/%zu/%zu", (unsigned long long)key, (unsigned long long)variant, stage_index, words);
        std::lock_guard lk(mu);
        if (!seen.insert(id).second) return lines;
        noted++;
        const uint64_t t = s.per_thread();
        buckets[bucket(t)]++;
        if (t > largest || largest_name.empty()) {
            char name[96];
            std::snprintf(name, sizeof name, "%s %016llx %s", kind, (unsigned long long)key, stage);
            largest = t, largest_name = name;
        }
        if (t >= min && t > 0) {
            if (named < kModuleLines) lines.push_back(module_line(kind, key, variant, stage, s, words));
            else if (named == kModuleLines)
                lines.push_back("vk: private memory: " + std::to_string(kModuleLines) +
                                " modules named, the cap: no more are named, they are still counted (RX_VK_LMEM_LOG)");
            named++;
        }
        if (noted % kSummaryEvery == 0) lines.push_back(summary_locked());
        return lines;
    }
};
inline Census& census() {
    static Census c;
    return c;
}

/// Pipelines bound for the first time, counted until the next line
struct FirstBinds {
    std::mutex mu;
    std::unordered_set<uint64_t> seen;   // (pipeline handles)
    uint32_t compute = 0, graphics = 0, big = 0;
    uint64_t total_compute = 0, total_graphics = 0;
    std::string named;
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    bool started = false;

    /// One bind of a pipeline: counted when it is its first. per_thread: the most any of its program's stages asks a thread for (0
    /// while not noted); stage: that stage's name
    void bound(uint64_t pipeline, bool is_compute, const char* kind, uint64_t key, uint64_t per_thread, const char* stage, uint64_t min) {
        std::lock_guard lk(mu);
        if (!seen.insert(pipeline).second) return;
        if (!started) started = true, last = std::chrono::steady_clock::now();
        (is_compute ? compute : graphics)++;
        (is_compute ? total_compute : total_graphics)++;
        if (per_thread >= min && per_thread > 0) {
            if (big++ < kNamedFirstBinds) {
                char b[128];
                std::snprintf(b, sizeof b, "%s%s %016llx %s %llu B", named.empty() ? "" : ", ", kind, (unsigned long long)key, stage,
                              (unsigned long long)per_thread);
                named += b;
            }
        }
    }
    /// The counts since the last line, when there are any and a second has passed (seconds: since that line); the counts start again
    bool due(std::string* line, double* seconds, uint64_t min) {
        std::lock_guard lk(mu);
        const auto now = std::chrono::steady_clock::now();
        const double s = std::chrono::duration<double>(now - last).count();
        if (!(compute + graphics) || s < 1.0) return false;
        char b[1024];
        std::snprintf(b, sizeof b,
                      "vk: private memory: first binds in %.1f s: %u pipelines (%u compute, %u graphics; %llu and %llu in all), %u of them "
                      "with programs of at least %llu B a thread%s%s%s",
                      s, compute + graphics, compute, graphics, (unsigned long long)total_compute, (unsigned long long)total_graphics, big,
                      (unsigned long long)min, named.empty() ? "" : ": ", named.c_str(),
                      big > kNamedFirstBinds ? ", and more" : "");
        *line = b;
        *seconds = s;
        compute = graphics = big = 0;
        named.clear();
        last = now;
        return true;
    }
};
inline FirstBinds& first_binds() {
    static FirstBinds f;
    return f;
}

}   // namespace private_memory
