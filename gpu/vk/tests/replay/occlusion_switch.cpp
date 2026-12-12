// occ_queries_on (vk_replay.cpp, cut with its gate), read once into a static: each environment its own process. The query
// list is ready only after the pool's setup succeeded.
#include "self_run.h"
#include "std_all.h"
#define EXPECT(x) do { if (!(x)) std::exit(3); } while (0)
typedef struct VkQueryPool_T* VkQueryPool;
typedef struct VkCommandBuffer_T* VkCommandBuffer;
typedef int VkResult;
typedef struct VkDevice_T* VkDevice;
typedef struct VkBuffer_T* VkBuffer;
typedef struct VmaAllocation_T* VmaAllocation;
#define VK_NULL_HANDLE nullptr
#define VK_SUCCESS 0
#define VK_NOT_READY 1
#define VK_QUERY_RESULT_64_BIT 1
#define VK_QUERY_RESULT_WITH_AVAILABILITY_BIT 4
#define VK_QUERY_CONTROL_PRECISE_BIT 1
#define VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS 5
#define VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU 2
void logf(const char*, ...) {}
#include "cut/occ_gate.inc"
struct { VkDevice device = nullptr; bool host_query_reset = true, occlusion_precise = true; } dev;
#define VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO 11
#define VK_QUERY_TYPE_OCCLUSION 0
struct VkQueryPoolCreateInfo { int sType; const void* pNext = nullptr; int flags = 0; int queryType = 0; uint32_t queryCount = 0; int stats = 0; };
VkResult vkCreateQueryPool(VkDevice, const VkQueryPoolCreateInfo*, const void*, VkQueryPool* p) {
    EXPECT(!occ_can_list());
    if (std::getenv("FAKE_OCC_POOL_FAILURE")) return -1;
    *p = (VkQueryPool)1;
    return VK_SUCCESS;
}
void vkResetQueryPool(VkDevice, VkQueryPool, uint32_t, uint32_t) { EXPECT(!occ_can_list()); }
constexpr uint64_t kOccPool = 1 << 16;
VkQueryPool occ_pool = VK_NULL_HANDLE;
#define VK_BUFFER_USAGE_TRANSFER_DST_BIT 2
bool occ_copy_wanted() { return false; }   // (occlusion_copy: the ring's test has the copies)
VkBuffer occ_host_buf = VK_NULL_HANDLE;
VmaAllocation occ_host_alloc = nullptr;
volatile uint64_t* occ_host = nullptr;
void occ_host_clear(uint64_t, uint64_t) {}
bool create_buffer_cached(uint64_t, uint32_t, VkBuffer&, VmaAllocation&, void**, bool) { return false; }
bool host_coherent(VmaAllocation) { return false; }
void destroy_buffer(VkBuffer, VmaAllocation) {}
#include "cut/occ_switch.inc"
static int run_case(const std::string&) {
    dev.host_query_reset = !std::getenv("FAKE_OCC_NO_HOST_RESET");
    if (occ_can_list()) return 3;
    const bool on = occ_queries_on();
    if (occ_can_list() != on) return 3;
    return on ? 1 : 0;
}

TEST_CASE("RX_VK_OCC_FIXED wins over RX_VK_OCC_QUERIES; on with RX_VK_ASYNC; off without host reset or a pool") {
    struct Case { const char *occ, *fixed, *other; int want; };
    const Case cases[] = {{nullptr, nullptr, nullptr, 1}, {"0", nullptr, nullptr, 0}, {"off", nullptr, nullptr, 0}, {"1", nullptr, nullptr, 1},
                          {"2", nullptr, nullptr, 1}, {nullptr, "4096", nullptr, 0}, {"1", "4096", nullptr, 0}, {"0", "1", nullptr, 0},
                          {"2", "-1", nullptr, 0}, {nullptr, nullptr, "RX_VK_ASYNC", 1}, {nullptr, nullptr, "FAKE_OCC_NO_HOST_RESET", 0},
                          {nullptr, nullptr, "FAKE_OCC_POOL_FAILURE", 0}};
    for (size_t i = 0; i < std::size(cases); i++) {
        const Case& c = cases[i];
        CAPTURE(i);
        ScopedEnv a("RX_VK_OCC_QUERIES", c.occ), b("RX_VK_OCC_FIXED", c.fixed), d("RX_VK_ASYNC", nullptr), e("FAKE_OCC_NO_HOST_RESET", nullptr),
            f("FAKE_OCC_POOL_FAILURE", nullptr);
        std::unique_ptr<ScopedEnv> other(c.other ? new ScopedEnv(c.other, "1") : nullptr);
        CHECK(run_self("on").status == c.want);
    }
}
LS_SELF_MAIN(run_case)
