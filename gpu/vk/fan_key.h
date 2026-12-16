// (longshot, FanKey) Fans on MoltenVK. LS keys a graphics pipeline by its topology's class (vk_draw.cpp topology_class: points,
// lines, triangles, patches), builds a class's pipeline with the topology of the draw that first asked for it, and sets the
// topology per draw (VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY). MoltenVK 1.4.2 converts a fan by the pipeline's static topology instead
// (MVKCmdDraw.mm:183, :456, :731, :1052, MVKPipeline.mm:873), and draws a dynamic TRIANGLE_FAN as MTLPrimitiveTypeTriangle
// (mvk_datatypes.mm:507): a fan drawn with a pipeline a list or strip draw made is drawn as a triangle list, and a list or strip
// drawn with a pipeline a fan made is converted as a fan. NVN's POLYGON is drawn as a fan (vk_draw.cpp topology).
// The fix: on MoltenVK a fan has a key of its own (key_class), so that a fan's pipeline is always built as a fan and no other
// triangle draw's ever is (MoltenVK draws those by the topology set per draw); the pipelines and notes kept under the class key
// are not used there (kStampWord, in program_cache_stamp). Every other driver keys as before, byte for byte. MoltenVK's other
// static-topology decisions (the topology class of a pipeline's Metal descriptor, point sizes, line widths, cull state,
// tessellation) follow the class, which LS's key already holds (reports/2026-11-14-fan-key.md).
// The census counts the draws against their pipelines on MoltenVK, log-only: it changes no draw, pipeline or shader. Each whole
// graphics pipeline built is registered by its handle with whether its static topology is a fan (a handle the driver reuses is
// registered again by its new pipeline); each draw in the triangle class is compared with the pipeline it binds. Apart from
// Vulkan, so that tests/test_fan_key.py can run it.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_set>

namespace fan_key {

/// VkPrimitiveTopology's values (fixed by the specification; vk_draw.cpp checks them): TRIANGLE_FAN 5, and the triangle class's
/// others: TRIANGLE_LIST 3, TRIANGLE_STRIP 4, TRIANGLE_LIST_WITH_ADJACENCY 8, TRIANGLE_STRIP_WITH_ADJACENCY 9
constexpr int kTriangleFan = 5;
constexpr bool triangle_class(int topo) {
    return topo == 3 || topo == 4 || topo == 5 || topo == 8 || topo == 9;
}

/// What MoltenVK 1.4.2 draws, from the bound pipeline's static topology and the draw's own (dynamic) one, both in the triangle
/// class: a fan pipeline converts every draw as a fan; any other draws a dynamic fan as a triangle list
enum Drawn : int { kAsAsked = 0, kFanAsList = 1, kOtherAsFan = 2 };
constexpr Drawn moltenvk_draws(bool static_fan, bool drawn_fan) {
    return static_fan == drawn_fan ? kAsAsked : drawn_fan ? kFanAsList : kOtherAsFan;
}

/// The topology class a graphics pipeline is keyed by (draw_key.h topology_class: pipeline_key, graphics_pipeline's last-two
/// cache, gpl_link's vertex input library): LS's own (topology_class: 0 points, 1 lines, 2 triangles, 3 patches), and on MoltenVK a
/// class of their own for fans
constexpr int kFanClass = 4;
constexpr int key_class(int topology_class, bool moltenvk, bool fan) {
    return moltenvk && fan ? kFanClass : topology_class;
}
/// (program_cache_stamp, vk_progcache.cpp) On MoltenVK the pipelines' stamp takes this word ("fank"): what was kept under the class
/// key alone (the pipeline notes: a fan's note handed its fan pipeline to the lists and strips of its key) is not used
constexpr uint32_t kStampWord = 0x66616e6bu;

/// The census. made() at every whole graphics pipeline built, draw() at every draw recorded, report() for the log
class Census {
public:
    /// A whole graphics pipeline built (handle, its static topology)
    void made(uint64_t pipeline, int topo) {
        if (!pipeline) return;
        const bool fan = topo == kTriangleFan;
        if (fan) made_fan_.fetch_add(1, std::memory_order_relaxed);
        else if (triangle_class(topo)) made_other_.fetch_add(1, std::memory_order_relaxed);
        if (!fan && fans_.load(std::memory_order_acquire) == 0) return;   // (no fan pipeline: nothing a handle could have been)
        std::lock_guard lk(mu_);
        const bool changed = fan ? fan_handles_.insert(pipeline).second : fan_handles_.erase(pipeline) != 0;
        if (!changed) return;
        fans_.store(fan_handles_.size(), std::memory_order_release);
        gen_.fetch_add(1, std::memory_order_release);
    }
    /// Whether the pipeline was registered as built with a fan (this thread's last answer kept until the handle or the registry
    /// changes)
    bool fan_built(uint64_t pipeline) {
        thread_local const Census* last_census = nullptr;
        thread_local uint64_t last = 0, last_gen = 0;
        thread_local bool last_fan = false;
        const uint64_t gen = gen_.load(std::memory_order_acquire);
        if (last_census == this && pipeline == last && gen == last_gen) return last_fan;
        bool fan = false;
        if (fans_.load(std::memory_order_acquire) != 0) {
            std::lock_guard lk(mu_);
            fan = fan_handles_.count(pipeline) != 0;
        }
        last_census = this, last = pipeline, last_gen = gen, last_fan = fan;
        return fan;
    }
    /// A draw recorded with pipeline (the handle bound) of the entry whose bits are drawn_by (1: drawn by a fan, 2: by another
    /// triangle draw), in topology topo; polygon: NVN's POLYGON, drawn as a fan
    void draw(uint64_t pipeline, std::atomic<uint8_t>& drawn_by, int topo, bool polygon) {
        const bool fan = topo == kTriangleFan;
        if (!fan && !triangle_class(topo)) return;   // (points, lines, patches: their class has no fan to share a pipeline with)
        if (fan) {
            fan_draws_.fetch_add(1, std::memory_order_relaxed);
            if (polygon) polygons_.fetch_add(1, std::memory_order_relaxed);
        }
        switch (moltenvk_draws(fan_built(pipeline), fan)) {
        case kFanAsList: fan_as_list_.fetch_add(1, std::memory_order_relaxed); break;
        case kOtherAsFan: other_as_fan_.fetch_add(1, std::memory_order_relaxed); break;
        default: break;
        }
        const uint8_t bit = fan ? 1 : 2;
        if (drawn_by.load(std::memory_order_relaxed) & bit) return;
        const uint8_t had = drawn_by.fetch_or(bit, std::memory_order_relaxed);
        if (!(had & bit) && (had | bit) == 3) both_.fetch_add(1, std::memory_order_relaxed);   // (once an entry: the second kind's first)
    }
    struct Counts {
        int64_t fan_draws, polygons, fan_as_list, other_as_fan, both, made_fan, made_other;
    };
    Counts counts() const {
        return {fan_draws_.load(), polygons_.load(), fan_as_list_.load(), other_as_fan_.load(), both_.load(), made_fan_.load(),
                made_other_.load()};
    }
    /// The log line (totals since the start)
    std::string report(const char* when) const {
        const Counts c = counts();
        char line[768];
        snprintf(line, sizeof line,
                 "vk: fans on MoltenVK (%s; MoltenVK 1.4.2 converts a fan by its pipeline's static topology, and LS sets the topology "
                 "per draw): %lld fan draws (%lld of them NVN polygons); drawn wrong: %lld fans on a pipeline made with another "
                 "triangle topology (drawn as triangle lists), %lld other triangle draws on a pipeline made as a fan (drawn as fans); "
                 "%lld pipelines drawn both by fans and by other triangle draws; graphics pipelines built: %lld as fans, %lld with "
                 "another triangle topology",
                 when, (long long)c.fan_draws, (long long)c.polygons, (long long)c.fan_as_list, (long long)c.other_as_fan,
                 (long long)c.both, (long long)c.made_fan, (long long)c.made_other);
        return line;
    }

private:
    std::mutex mu_;
    std::unordered_set<uint64_t> fan_handles_;   // (the live fan pipelines' handles, and destroyed ones until reused)
    std::atomic<size_t> fans_{0};
    std::atomic<uint64_t> gen_{0};
    std::atomic<int64_t> fan_draws_{0}, polygons_{0}, fan_as_list_{0}, other_as_fan_{0}, both_{0}, made_fan_{0}, made_other_{0};
};

}  // namespace fan_key
