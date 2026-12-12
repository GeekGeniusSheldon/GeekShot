// Actor turf's lists fit the group limit of what reads them (vk_draw.cpp sim_turf_max_records, cut): a pool of 2.8 M records
// asked 70,195 groups of a device that takes 65,535 a mesh draw; and create_device's query of that limit (vk_main.cpp, cut).
#include "check.h"
#include "std_all.h"
#include "sim_turf_capacity.h"

namespace Shader::Optimization {
inline constexpr uint32_t kSimTurfBladeCap = 143360;
inline constexpr uint32_t kSimTurfPoolCap = 138240;
inline constexpr uint32_t kSimTurfListHeader = 64;
}
struct Limits { uint32_t maxStorageBufferRange = UINT32_MAX; uint32_t maxComputeWorkGroupCount[3] = {65535, 65535, 65535}; };
struct Device {
    struct { Limits limits; } props;
    uint32_t max_mesh_groups = UINT32_MAX;
    bool fallback = false, mesh_shader = false;
    void* physical = nullptr;
    bool uses_mesh_fallback(bool) const { return fallback; }
} dev;
namespace mkwvk {
#include "cut/turf_group_limit.inc"
}

// Vulkan's property structures, as far as the query names them: the driver fills the ones in the chain
enum { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES = 1, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
       VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES,
       VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
struct Link { int sType = 0; void* pNext = nullptr; };
struct VkPhysicalDeviceFloatControlsProperties { int sType = 0; void* pNext = nullptr; };
struct VkPhysicalDeviceDriverProperties { int sType = 0; void* pNext = nullptr; };
struct VkPhysicalDeviceSubgroupSizeControlProperties { int sType = 0; void* pNext = nullptr; };
struct VkPhysicalDeviceSubgroupProperties { int sType = 0; void* pNext = nullptr; };
struct VkPhysicalDeviceProperties2 { int sType = 0; void* pNext = nullptr; };
struct VkPhysicalDeviceMeshShaderPropertiesEXT {
    int sType = 0;
    void* pNext = nullptr;
    uint32_t maxMeshWorkGroupCount[3] = {};
    uint32_t maxMeshWorkGroupTotalCount = 0;
};
static uint32_t driver_x, driver_total;
static int asked;
void vkGetPhysicalDeviceProperties2(void*, VkPhysicalDeviceProperties2* p) {
    for (Link* l = reinterpret_cast<Link*>(p); l; l = static_cast<Link*>(l->pNext))
        if (l->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT) {
            auto* m = reinterpret_cast<VkPhysicalDeviceMeshShaderPropertiesEXT*>(l);
            m->maxMeshWorkGroupCount[0] = driver_x, m->maxMeshWorkGroupTotalCount = driver_total, asked++;
        }
}
static uint32_t queried(bool mesh, uint32_t x, uint32_t total) {   // dev.max_mesh_groups after create_device's query
    dev.max_mesh_groups = UINT32_MAX, dev.mesh_shader = mesh, driver_x = x, driver_total = total, asked = 0;
    {
#include "cut/turf_mesh_query.inc"
    }
    return dev.max_mesh_groups;
}


// the groups the game's program asks for once the list has grown for a demand past every cap
static uint64_t groups_at_most(bool pool) {
    const uint32_t stock = pool ? Shader::Optimization::kSimTurfPoolCap : Shader::Optimization::kSimTurfBladeCap;
    const uint32_t group = pool ? 32 : 64;
    mkwvk::sim_turf_capacity::Policy policy(stock, mkwvk::sim_turf_max_records(pool, 64));
    policy.reserve(UINT32_MAX);
    policy.installed();
    return ((uint64_t)policy.capacity() + group - 1) / group;
}
static uint32_t by_range(bool pool) {   // what the storage buffer range alone leaves
    const uint32_t stride = pool ? 48 : 8, group = pool ? 32 : 64;
    return (UINT32_MAX - 64 - 64) / stride / group * group;
}

TEST_CASE("actor turf sizes its lists to the dispatch or mesh draw limit that reads them (issue 2251)") {
    // the limit asked of the driver: the smaller of the x and the total, and only with the extension on
    CHECK(queried(true, 65535, 4194304) == 65535);   // (main: never asked)
    CHECK(asked == 1);
    CHECK(queried(true, 4194304, 1000000) == 1000000);
    CHECK((queried(false, 65535, 4194304) == UINT32_MAX && asked == 0));
    dev.mesh_shader = false, dev.max_mesh_groups = UINT32_MAX;
    // AMD: 65535 groups a mesh draw. The reported scene's demand asked for 70,195
    dev.max_mesh_groups = 65535;
    CHECK(mkwvk::sim_turf_group_limit(true) == 65535);
    CHECK(mkwvk::sim_turf_max_records(true, 64) == by_range(true));
    // the blade list is read by a dispatch: the compute limit, whatever the mesh draw's
    dev.max_mesh_groups = 4194304;
    CHECK(groups_at_most(false) == 65535);
    // the compute fallback dispatches the pool's groups: the compute limit, not the mesh draw's
    dev.fallback = true, dev.max_mesh_groups = UINT32_MAX;
    CHECK(mkwvk::sim_turf_group_limit(true) == 65535);
    // a device with room keeps the range's size (RADV's compute dispatch; NVIDIA's mesh draws: 4,194,304 groups)
    dev.props.limits.maxComputeWorkGroupCount[0] = UINT32_MAX;
    CHECK(mkwvk::sim_turf_max_records(true, 64) == by_range(true));
    CHECK(mkwvk::sim_turf_max_records(false, 64) == by_range(false));
    dev.fallback = false, dev.max_mesh_groups = 4194304;
    CHECK(mkwvk::sim_turf_max_records(true, 64) == by_range(true));
    // a small storage range is still the smaller of the two
    dev.max_mesh_groups = 65535, dev.props.limits.maxStorageBufferRange = 1u << 24;
    CHECK(mkwvk::sim_turf_max_records(true, 64) == ((1u << 24) - 128) / 48 / 32 * 32);
}
