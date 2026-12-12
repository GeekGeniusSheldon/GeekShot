// A renderer-owned actor turf list never shrinks below the game's own size (vk_draw.cpp SimTurfPrivate and its growth, cut):
// released to 0 in Market, it came back to Hyrule Field empty and each growth stalled the replay 250 ms (#2174).
#include "check.h"
#include "std_all.h"
#include "sim_turf_capacity.h"

using VkBuffer = void*;
using VmaAllocation = void*;
#define VK_NULL_HANDLE nullptr
constexpr unsigned VK_BUFFER_USAGE_STORAGE_BUFFER_BIT = 1, VK_BUFFER_USAGE_TRANSFER_SRC_BIT = 2;
constexpr unsigned VK_BUFFER_USAGE_TRANSFER_DST_BIT = 4;
namespace Shader::Optimization {
inline constexpr uint32_t kSimTurfBladeCap = 143360;
inline constexpr uint32_t kSimTurfPoolCap = 138240;
inline constexpr uint32_t kSimTurfListHeader = 64;
}
namespace mkwvk {
namespace sim_turf_population { constexpr uint64_t ring_bytes = 65544; }
struct { struct { struct { uint64_t maxStorageBufferRange = 1u << 30; } limits; } props; } dev;
uint64_t frame_no = 100;
uint64_t texture_frame_no() { return frame_no; }
int buffer;
bool memory_available = true;
bool create_device_buffer(uint64_t, unsigned, VkBuffer& out, VmaAllocation&) {
    if (!memory_available) return false;
    out = &buffer;
    return true;
}
#include "cut/turf_private_types.inc"
;
std::vector<SimTurfPrivate> sim_turf_private[2];
std::mutex sim_turf_mu;
void sim_turf_retire(SimTurfPrivate& g) { g.buf = nullptr; }
#include "cut/turf_growth.inc"
}

TEST_CASE("the lists keep the game's size through an area without turf, and a failed growth is tried again") {
    using mkwvk::SimTurfPrivate;
    for (const bool pool : {false, true}) {
        const uint32_t stock = pool ? 138240u : 143360u;
        SimTurfPrivate g(pool, 1u << 20);
        CHECK(g.policy.capacity() == stock);
        // Demand in an empty area and in a lightly populated area stays within the installed capacity.
        g.policy.reserve(0);
        CHECK(g.policy.target() == stock);
        g.policy.reserve(pool ? 10069u : 17013u);
        CHECK(g.policy.target() == stock);
        CHECK(g.policy.capacity() == stock);
    }
    using namespace mkwvk;
    auto& list = sim_turf_private[0].emplace_back(false, 1u << 20);
    list.addr = 0x1000;
    CHECK(sim_turf_resize(list, false, 64));
    SimTurfSample samples[3]{{.addr = list.addr, .pool = false}, {.pool = true}, {.pool = true}};
    constexpr uint32_t demand = 170000;
    const auto installed = list.buf;
    sim_turf_grow_actor(samples, demand);
    CHECK(list.policy.target() >= demand);
    memory_available = false;
    CHECK(!sim_turf_resize(list, false, 64));
    CHECK((list.buf == installed && list.policy.capacity() == 143360));
    sim_turf_grow_actor(samples, demand);
    CHECK(list.policy.target() == list.policy.capacity());
    frame_no += 600;
    memory_available = true;
    sim_turf_grow_actor(samples, demand);
    CHECK(list.policy.target() >= demand);
    CHECK((sim_turf_resize(list, false, 64) && list.policy.capacity() >= demand));
}
