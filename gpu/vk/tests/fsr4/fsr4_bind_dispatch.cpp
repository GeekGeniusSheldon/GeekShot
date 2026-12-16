// AMD FSR 4's hooks (vk_fsr4.cpp tune) over recording driver calls: a dispatch goes by what its bind bound even when a job
// publishes the unrolled pipeline between; subgroup sizes kept (wave64 layers, 32-lane postpass); two-tier headroom; the
// worker's own calls; a stale job on a reused handle cancelled; the direct-unroll (Lite) path; make_context's tuning.
#define VK_NO_PROTOTYPES
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include <vulkan/vulkan.h>
#include "std_all.h"
#include <condition_variable>
#include "check.h"
#include "fsr4_tune.h"
#include "spirv_unroll.h"
#include "spirv_unroll_legacy.h"
#define NEED(...) CHECK((__VA_ARGS__))
static struct {
    VkDevice device = VK_NULL_HANDLE;
    uint32_t subgroup_max = 64;
    struct { VkBool32 pipelineCreationCacheControl = VK_TRUE; } vk13;
} dev;
static void logf(const char*, ...) {}
template <class T> static T handle(uintptr_t v) { return reinterpret_cast<T>(v); }
static void VKAPI_CALL vkDestroyPipelineLayout(VkDevice, VkPipelineLayout, const VkAllocationCallbacks*) {}
static void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout, const VkAllocationCallbacks*) {}
using Words = std::vector<uint32_t>;
static Words load_spv(const char* name, const char* entry = nullptr) {   // a fixture, its GLCompute entry point renamed
    const std::string b = read_repo_file(std::string("gpu/vk/tests/fsr4/fsr4_tune/") + name);
    Words w(b.size() / 4), out;
    std::memcpy(w.data(), b.data(), w.size() * 4);
    if (!entry) return w;
    out.assign(w.begin(), w.begin() + 5);
    for (size_t i = 5; i < w.size();) {
        const uint32_t n = w[i] >> 16;
        if ((w[i] & 0xFFFF) == 15 && n > 3 && w[i + 1] == 5) {
            size_t end = i + 3;
            while (end < i + n && std::memchr(&w[end++], 0, 4) == nullptr) {}
            Words name_words((std::strlen(entry) + 4) / 4, 0);
            std::memcpy(name_words.data(), entry, std::strlen(entry));
            Words ins{0, w[i + 1], w[i + 2]};
            ins.insert(ins.end(), name_words.begin(), name_words.end());
            ins.insert(ins.end(), w.begin() + end, w.begin() + i + n);
            ins[0] = (uint32_t)(ins.size() << 16) | 15;
            out.insert(out.end(), ins.begin(), ins.end());
        } else {
            out.insert(out.end(), w.begin() + i, w.begin() + i + n);
        }
        i += n;
    }
    return out;
}
// (read when first used: a read before doctest runs would report into no test)
#define kPostpassSpv ([]() -> const Words& { static const Words w = load_spv("postpass.spv"); return w; }())
#define kWrittenSpv ([]() -> const Words& { static const Words w = load_spv("written.spv"); return w; }())
#define kPass1Spv ([]() -> const Words& { static const Words w = load_spv("layer.spv", "fsr4_model_test_pass1"); return w; }())
#define kPass2Spv ([]() -> const Words& { static const Words w = load_spv("layer.spv", "fsr4_model_test_pass2"); return w; }())
enum Fsr4Model { FSR4_MODEL_AUTO = 0, FSR4_MODEL_LITE = 1 };
namespace fsr4_models {
enum Model : int { MODEL_FP8 = 0, MODEL_INT8, MODEL_INT8_NAVI2, MODEL_LITE, MODEL_UNKNOWN };
enum Selection : int { SELECT_AUTO = 0, SELECT_LITE = 1 };
static Model mock_native = MODEL_UNKNOWN;
static Selection last_selected = SELECT_AUTO;
static Model native_model() { return mock_native; }
static void set_model(Selection s) { last_selected = s; }
}  // namespace fsr4_models
static std::atomic<bool> g_standin{false};
namespace tune {
bool expanded_unroll = true;
bool compact_builds = true;
bool arrays_to_buffer_on = true;
bool postpass_wave64 = false;
static bool mock_tune_on = true;
std::atomic<bool> lite_context{false};
static const VkPipeline kOwn = handle<VkPipeline>(0x77);   // (AMD's own, as make_plain makes it)
static int plains_made;
std::mutex mu;
constexpr uint64_t kTail = 64 << 10;
#include "cut/fsr4_bd_worker.inc"
 worker_fn;
#include "cut/fsr4_bd_big.inc"
;
#include "cut/fsr4_bd_set_layout_info.inc"
;
#include "cut/fsr4_bd_layout_info.inc"
;
#include "cut/fsr4_bd_layout_copy.inc"
;
#include "cut/fsr4_bd_module.inc"
;
#include "cut/fsr4_bd_plain.inc"
;
#include "cut/fsr4_bd_tailpipe.inc"
;
std::unordered_map<uint64_t, Big> bigs;
std::unordered_map<VkBuffer, uint64_t> big_of;
uint64_t cur = 0, next_gen = 1;
std::unordered_set<uint64_t> told;
std::unordered_map<VkDescriptorSetLayout, SetLayoutInfo> set_layouts;
std::unordered_map<VkPipelineLayout, LayoutInfo> layouts;
std::unordered_map<VkShaderModule, Module> modules;
std::unordered_map<VkPipeline, TailPipe> tail_pipes;
std::atomic<int> tail_count{0};
#include "cut/fsr4_bd_bound.inc"
int layers64 = 0;
std::unordered_map<VkPipeline, VkPipeline> better;
std::unordered_map<VkPipeline, uint64_t> pending_token;
uint64_t next_job_token = 1;
std::atomic<int> better_count{0};
#include "cut/fsr4_bd_jobs.inc"
;
#include "cut/fsr4_bd_jobs_fn.inc"
std::atomic<bool> closing{false};
std::atomic<bool> suppressed{false};
#include "cut/fsr4_bd_consts.inc"
constexpr const char* kOwnCacheFile = "longshot_fsr4_pipelines.bin";
static bool on() { return mock_tune_on; }
static void suppress(bool v) { suppressed.store(v, std::memory_order_relaxed); }
static void set_lite(bool v) { lite_context.store(v, std::memory_order_relaxed); }
#include "cut/fsr4_bd_begin_context.inc"
static VkPipeline make_plain(const Plain&) { return plains_made++, kOwn; }
// (the driver's calls, recorded)
static std::mutex rec_mu;
static int updates, barriers, dispatches;
static VkPipeline last_bound;
static int worker_csm_calls, worker_dsm_calls, worker_dp_calls;
static int real_csm_calls, real_dsm_calls, real_dp_calls;
static uint64_t next_pipe_id = 0x1000, next_own_pipe_id = 0x2000, next_buf_id = 0x3000;
static uint64_t mock_avail = 16ull << 30;
static VkDeviceSize last_cb_size = 0;
static VkBufferUsageFlags last_cb_usage = 0;
static std::vector<uint64_t> headroom_wants;
struct RecordedPipe {
    std::string entry;
    bool has_req = false;
    uint32_t req_lanes = 0;
    VkPipelineShaderStageCreateFlags stage_flags = 0;
    VkPipelineCreateFlags flags = 0;
};
static std::vector<RecordedPipe> sync_pipes, own_pipes;
static RecordedPipe capture_ci(const VkComputePipelineCreateInfo& ci) {
    RecordedPipe rp;
    rp.entry = ci.stage.pName ? ci.stage.pName : "";
    rp.stage_flags = ci.stage.flags;
    rp.flags = ci.flags;
    for (const VkBaseInStructure* s = (const VkBaseInStructure*)ci.stage.pNext; s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO) {
            rp.has_req = true;
            rp.req_lanes = ((const VkPipelineShaderStageRequiredSubgroupSizeCreateInfo*)s)->requiredSubgroupSize;
        }
    }
    return rp;
}
static VkResult VKAPI_CALL rec_csm_real(VkDevice, const VkShaderModuleCreateInfo*, const VkAllocationCallbacks*, VkShaderModule* m) {
    std::lock_guard lk(rec_mu);
    real_csm_calls++;
    *m = handle<VkShaderModule>(0x900 + real_csm_calls);
    return VK_SUCCESS;
}
static void VKAPI_CALL rec_dsm_real(VkDevice, VkShaderModule, const VkAllocationCallbacks*) {
    std::lock_guard lk(rec_mu);
    real_dsm_calls++;
}
static VkResult VKAPI_CALL rec_csm_worker(VkDevice, const VkShaderModuleCreateInfo*, const VkAllocationCallbacks*, VkShaderModule* m) {
    std::lock_guard lk(rec_mu);
    worker_csm_calls++;
    *m = handle<VkShaderModule>(0xa00 + worker_csm_calls);
    return VK_SUCCESS;
}
static void VKAPI_CALL rec_dsm_worker(VkDevice, VkShaderModule, const VkAllocationCallbacks*) {
    std::lock_guard lk(rec_mu);
    worker_dsm_calls++;
}
static void VKAPI_CALL rec_dp_worker(VkDevice, VkPipeline, const VkAllocationCallbacks*) {
    std::lock_guard lk(rec_mu);
    worker_dp_calls++;
}
static void VKAPI_CALL rec_dp_real(VkDevice, VkPipeline, const VkAllocationCallbacks*) {
    std::lock_guard lk(rec_mu);
    real_dp_calls++;
}
static VkResult VKAPI_CALL rec_cdsl(VkDevice, const VkDescriptorSetLayoutCreateInfo*, const VkAllocationCallbacks*, VkDescriptorSetLayout* out) {
    *out = handle<VkDescriptorSetLayout>(0x501);
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL rec_cpl(VkDevice, const VkPipelineLayoutCreateInfo*, const VkAllocationCallbacks*, VkPipelineLayout* out) {
    *out = handle<VkPipelineLayout>(0x601);
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL rec_ccp(VkDevice, VkPipelineCache, uint32_t n, const VkComputePipelineCreateInfo* ci,
                                   const VkAllocationCallbacks*, VkPipeline* p) {
    std::lock_guard lk(rec_mu);
    for (uint32_t i = 0; i < n; i++) {
        sync_pipes.push_back(capture_ci(ci[i]));
        p[i] = handle<VkPipeline>(next_pipe_id++);
    }
    return VK_SUCCESS;
}
static void VKAPI_CALL rec_bind(VkCommandBuffer, VkPipelineBindPoint, VkPipeline p) { last_bound = p; }
static void VKAPI_CALL rec_dispatch(VkCommandBuffer, uint32_t, uint32_t, uint32_t) { dispatches++; }
static void VKAPI_CALL rec_update(VkCommandBuffer, VkBuffer, VkDeviceSize, VkDeviceSize, const void*) { updates++; }
static void VKAPI_CALL rec_barrier(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags, uint32_t,
                                   const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*, uint32_t,
                                   const VkImageMemoryBarrier*) { barriers++; }
static VkResult VKAPI_CALL rec_cb(VkDevice, const VkBufferCreateInfo* ci, const VkAllocationCallbacks*, VkBuffer* b) {
    std::lock_guard lk(rec_mu);
    last_cb_size = ci->size;
    last_cb_usage = ci->usage;
    *b = handle<VkBuffer>(next_buf_id++);
    return VK_SUCCESS;
}
static void VKAPI_CALL rec_db(VkDevice, VkBuffer, const VkAllocationCallbacks*) {}
PFN_vkCreateBuffer real_cb = rec_cb;
PFN_vkDestroyBuffer real_db = rec_db;
PFN_vkCreateShaderModule real_csm = rec_csm_real;
PFN_vkDestroyShaderModule real_dsm = rec_dsm_real;
PFN_vkCreateComputePipelines real_ccp = rec_ccp;
PFN_vkCreateDescriptorSetLayout real_cdsl = rec_cdsl;
PFN_vkCreatePipelineLayout real_cpl = rec_cpl;
PFN_vkCmdBindPipeline real_bind = rec_bind;
PFN_vkCmdDispatch real_dispatch = rec_dispatch;
PFN_vkCmdUpdateBuffer real_update = rec_update;
PFN_vkCmdPipelineBarrier real_barrier = rec_barrier;
PFN_vkDestroyPipeline real_dp = rec_dp_real;
size_t own_cache_saved = 0;
static VkPipelineCache own_cache() { return handle<VkPipelineCache>(0x88); }
static bool own_pipeline_cache_save(VkPipelineCache, const char*, size_t*, int, const char**) { return true; }
static bool save_own_cache() { return own_pipeline_cache_save(own_cache(), kOwnCacheFile, &own_cache_saved, -1, nullptr); }
static VkResult own_cache_sdk_pipelines(PFN_vkCreateComputePipelines create, VkDevice device, VkPipelineCache cache, uint32_t count,
                                        const VkComputePipelineCreateInfo* infos, const VkAllocationCallbacks* allocator, VkPipeline* pipelines) {
    return create(device, cache, count, infos, allocator, pipelines);
}
static void device_lost(const char*) {}
static VkResult own_cache_compute_pipeline(VkPipelineCache, const VkComputePipelineCreateInfo* ci, VkPipeline* out) {
    if (ci->flags & VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT) return VK_PIPELINE_COMPILE_REQUIRED;
    std::lock_guard lk(rec_mu);
    own_pipes.push_back(capture_ci(*ci));
    *out = handle<VkPipeline>(next_own_pipe_id++);
    return VK_SUCCESS;
}
static bool build_headroom(uint64_t* avail, uint64_t want = kBuildHeadroom) {
    std::lock_guard lk(rec_mu);
    headroom_wants.push_back(want);
    *avail = mock_avail;
    return *avail >= want;
}
#include "cut/fsr4_bd_hooks.inc"
}  // namespace tune
using namespace tune;
struct MockContext {
    Fsr4Model effective = FSR4_MODEL_AUTO;
    bool tuned = false;
};
static MockContext eval_make_context_tune(bool tune_enabled, bool standin_flag, Fsr4Model effective, fsr4_models::Model native) {
    mock_tune_on = tune_enabled;
    g_standin.store(standin_flag, std::memory_order_relaxed);
    fsr4_models::mock_native = native;
    fsr4_models::last_selected = fsr4_models::SELECT_AUTO;
    suppressed.store(false, std::memory_order_relaxed);
    lite_context.store(false, std::memory_order_relaxed);
    MockContext ctx;
    MockContext* c = &ctx;
#include "cut/fsr4_bd_make_context.inc"
    return ctx;
}

// (one library pipeline that reads the tail of generation 1, its Big as `bound_state` says, and its unrolled one)
static const VkPipeline kLib = handle<VkPipeline>(0x10), kUnrolled = handle<VkPipeline>(0x11);
static void reset(int bound_state) {
    bigs.clear(), told.clear(), tail_pipes.clear(), better.clear(), bound.clear(), pending_token.clear();
    Big& big = bigs[1];
    big.buffer = handle<VkBuffer>(0x20), big.size = 1 << 20, big.tail.assign(1000, 7), big.due = true, big.bound = bound_state;
    tail_pipes[kLib].gen = 1;
    tail_pipes[kLib].plain = std::make_shared<Plain>();
    tail_count = 1, better_count = 0;
    updates = barriers = dispatches = plains_made = 0, last_bound = VK_NULL_HANDLE;
}
static void publish() { better[kLib] = kUnrolled, better_count = 1; }   // (build_unrolled, on its own thread)
static void wait_jobs() {
    Jobs& j = jobs();
    std::unique_lock lk(j.mu);
    j.cv.wait(lk, [&j] { return j.running == 0; });
}

TEST_CASE("FSR 4's create, unroll, destroy, bind and dispatch hooks") {
    dev.device = handle<VkDevice>(0x1);
    worker_fn = {rec_csm_worker, rec_dsm_worker, rec_dp_worker};
    const VkCommandBuffer cb = handle<VkCommandBuffer>(0x30);
    // 1. bound before the unrolled one arrived, dispatched after: the library's pipeline runs, so its tail first
    reset(1);
    cmd_bind_pipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, kLib);
    NEED(last_bound == kLib);
    publish();
    cmd_dispatch(cb, 1, 1, 1);
    NEED(updates > 0 && barriers == 1 && !bigs[1].due && dispatches == 1);
    NEED(last_bound == kLib);
    // 2. the unrolled one bound: it reads no tail, so none is written and the next reader still has it due
    reset(1);
    publish();
    cmd_bind_pipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, kLib);
    NEED(last_bound == kUnrolled);
    cmd_dispatch(cb, 1, 1, 1);
    NEED(updates == 0 && bigs[1].due && dispatches == 1 && last_bound == kUnrolled);
    // 3. the tail cannot be read (its buffer bound without it), the unrolled one arrives between: AMD's own in its place
    reset(-1);
    cmd_bind_pipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, kLib);
    publish();
    cmd_dispatch(cb, 1, 1, 1);
    NEED(plains_made == 1 && last_bound == kOwn && updates == 0 && dispatches == 1);
    // 4. create_compute_pipelines -> build_unrolled: wave64 layer gets 64 lanes, postpass gets queued with its
    //    requested 32 lanes, and a pass with no subgroup-size requirement keeps pNext == nullptr and ALLOW_VARYING
    reset(1);
    auto spv = std::make_shared<const std::vector<uint32_t>>(kPostpassSpv);
    const VkDescriptorSetLayout dsl = handle<VkDescriptorSetLayout>(0x401);
    const VkPipelineLayout pl_lay = handle<VkPipelineLayout>(0x402);
    set_layouts[dsl] = SetLayoutInfo{};
    layouts[pl_lay] = LayoutInfo{{dsl}, {}};
    const VkShaderModule m_layer = handle<VkShaderModule>(0x701);
    const VkShaderModule m_post32 = handle<VkShaderModule>(0x702);
    const VkShaderModule m_post0 = handle<VkShaderModule>(0x703);
    modules[m_layer] = Module{3, 1, spv, "fsr4_model_test_pass1"};
    modules[m_post32] = Module{2, 1, spv, "fsr4_model_test_postpass"};
    modules[m_post0] = Module{2, 1, spv, "fsr4_model_test_postpass_nosg"};
    VkPipelineShaderStageRequiredSubgroupSizeCreateInfo sg32_a{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO};
    sg32_a.requiredSubgroupSize = 32;
    VkPipelineShaderStageRequiredSubgroupSizeCreateInfo sg32_b{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO};
    sg32_b.requiredSubgroupSize = 32;
    VkComputePipelineCreateInfo cis[3]{};
    for (int i = 0; i < 3; i++) {
        cis[i].sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cis[i].stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cis[i].stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cis[i].stage.flags = VK_PIPELINE_SHADER_STAGE_CREATE_ALLOW_VARYING_SUBGROUP_SIZE_BIT;
        cis[i].layout = pl_lay;
    }
    cis[0].stage.module = m_layer;  cis[0].stage.pName = "fsr4_model_test_pass1";        cis[0].stage.pNext = &sg32_a;
    cis[1].stage.module = m_post32; cis[1].stage.pName = "fsr4_model_test_postpass";     cis[1].stage.pNext = &sg32_b;
    cis[2].stage.module = m_post0;  cis[2].stage.pName = "fsr4_model_test_postpass_nosg"; cis[2].stage.pNext = nullptr;
    // Another FSR 4 version keeps the postpass on the original path.
    expanded_unroll = false;
    VkPipeline fallback{};
    NEED(create_compute_pipelines(dev.device, VK_NULL_HANDLE, 1, &cis[1], nullptr, &fallback) == VK_SUCCESS);
    wait_jobs();
    NEED(worker_csm_calls == 0 && pending_token.count(fallback) == 0);
    destroy_pipeline(dev.device, fallback, nullptr);
    sync_pipes.clear();
    real_dp_calls = 0;
    expanded_unroll = true;
    // A suppressed context passes through without queueing unroll jobs.
    suppressed = true;
    VkPipeline untuned{};
    NEED(create_compute_pipelines(dev.device, VK_NULL_HANDLE, 1, &cis[0], nullptr, &untuned) == VK_SUCCESS);
    wait_jobs();
    NEED(worker_csm_calls == 0 && pending_token.count(untuned) == 0 && sync_pipes.size() == 1 && sync_pipes[0].req_lanes == 32);
    sync_pipes.clear();
    suppressed = false;
    VkPipeline created[3]{};
    NEED(create_compute_pipelines(dev.device, VK_NULL_HANDLE, 3, cis, nullptr, created) == VK_SUCCESS);
    wait_jobs();
    NEED(sync_pipes.size() == 3);
    NEED(sync_pipes[0].has_req && sync_pipes[0].req_lanes == 64);
    NEED((sync_pipes[0].stage_flags & VK_PIPELINE_SHADER_STAGE_CREATE_ALLOW_VARYING_SUBGROUP_SIZE_BIT) == 0);
    NEED(sync_pipes[1].has_req && sync_pipes[1].req_lanes == 32);
    NEED(!sync_pipes[2].has_req);
    NEED(own_pipes.size() == 3);
    auto find_own = [](const char* name) -> const RecordedPipe* {
        for (const auto& r : own_pipes) if (r.entry == name) return &r;
        return nullptr;
    };
    const RecordedPipe* rp_layer = find_own("fsr4_model_test_pass1");
    const RecordedPipe* rp_post32 = find_own("fsr4_model_test_postpass");
    const RecordedPipe* rp_post0 = find_own("fsr4_model_test_postpass_nosg");
    NEED(rp_layer && rp_layer->has_req && rp_layer->req_lanes == 64);
    NEED(rp_layer && (rp_layer->stage_flags & VK_PIPELINE_SHADER_STAGE_CREATE_ALLOW_VARYING_SUBGROUP_SIZE_BIT) == 0);
    NEED(rp_post32 && rp_post32->has_req && rp_post32->req_lanes == 32);
    NEED(rp_post32 && (rp_post32->stage_flags & VK_PIPELINE_SHADER_STAGE_CREATE_ALLOW_VARYING_SUBGROUP_SIZE_BIT) == 0);
    NEED(rp_post0 && !rp_post0->has_req);
    NEED(rp_post0 && (rp_post0->stage_flags & VK_PIPELINE_SHADER_STAGE_CREATE_ALLOW_VARYING_SUBGROUP_SIZE_BIT) != 0);
    // 5. worker dispatch isolation (L14) & two-tier headroom (L11)
    NEED(worker_csm_calls == 3 && worker_dsm_calls == 3);
    NEED(real_csm_calls == 0 && real_dsm_calls == 0 && real_dp_calls == 0);
    NEED(kBuildHeadroom == (8ull << 30) && kCompactHeadroom == (256ull << 20) && kCompactUnrollWords == 60000);
    NEED(headroom_wants.size() == 3);
    for (uint64_t w : headroom_wants) NEED(w == kCompactHeadroom);
    // (256 MiB only for a compact build by the expanded unroller on the compilers that were measured)
    NEED(build_want(true, kCompactUnrollWords) == kCompactHeadroom);
    NEED(build_want(true, kCompactUnrollWords + 1) == kBuildHeadroom);
    NEED(build_want(false, kCompactUnrollWords) == kBuildHeadroom);
    compact_builds = false;
    NEED(build_want(true, kCompactUnrollWords) == kBuildHeadroom);
    compact_builds = true;
    // 6. handle reuse & stale token cancellation (L13)
    const VkPipeline kReuse = handle<VkPipeline>(0x9999);
    {
        std::lock_guard lk(mu);
        pending_token[kReuse] = 500;
    }
    destroy_pipeline(dev.device, kReuse, nullptr);
    {
        std::lock_guard lk(mu);
        NEED(pending_token.count(kReuse) == 0);
        // (driver reuses the same handle for a brand-new context with token 501)
        pending_token[kReuse] = 501;
    }
    const int dp_before = worker_dp_calls;
    VkComputePipelineCreateInfo job_ci = cis[1];
    job_ci.pNext = nullptr, job_ci.stage.pNext = nullptr;
    { std::lock_guard lk(jobs().mu); jobs().running++; }
    build_unrolled(kReuse, 500, spv, "fsr4_model_test_postpass", job_ci, 32, handle<VkPipelineLayout>(0x601), {}, true);
    {
        std::lock_guard lk(mu);
        NEED(worker_dp_calls == dp_before + 1);
        NEED(better.count(kReuse) == 0);
        NEED(pending_token.count(kReuse) == 1 && pending_token[kReuse] == 501);
    }
    { std::lock_guard lk(jobs().mu); jobs().running++; }
    build_unrolled(kReuse, 501, spv, "fsr4_model_test_postpass", job_ci, 32, handle<VkPipelineLayout>(0x601), {}, true);
    {
        std::lock_guard lk(mu);
        NEED(better.count(kReuse) == 1);
        NEED(pending_token.count(kReuse) == 0);
    }
    // 7. direct-unroll path when fsr4_arrays_to_buffer == false (AMD LLPC INT8 Lite):
    //    no Big tail growth/upload, selective wave64 (pass1/postpass 64, pass2 32), direct unroll via kind&4,
    //    better[original] swap, and compact <= 60k-word headroom builds at 256 MiB available commit memory.
    bigs.clear(), big_of.clear(), cur = 0, modules.clear(), tail_pipes.clear(), better.clear(), bound.clear(), pending_token.clear();
    tail_count = 0, better_count = 0;
    updates = barriers = dispatches = plains_made = 0, last_bound = VK_NULL_HANDLE;
    sync_pipes.clear(), own_pipes.clear(), headroom_wants.clear();
    arrays_to_buffer_on = false;
    postpass_wave64 = true;
    set_lite(true);
    expanded_unroll = true;
    compact_builds = true;
    suppressed = false;
    mock_avail = 256ull << 20;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    bci.size = 128ull << 20;
    VkBuffer buf_big = VK_NULL_HANDLE, buf_lite = VK_NULL_HANDLE;
    NEED(create_buffer(dev.device, &bci, nullptr, &buf_big) == VK_SUCCESS);
    NEED(last_cb_size == (128ull << 20) && (last_cb_usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT) == 0);
    bci.size = 24ull << 20;
    NEED(create_buffer(dev.device, &bci, nullptr, &buf_lite) == VK_SUCCESS);
    NEED(last_cb_size == (24ull << 20) && (last_cb_usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT) == 0);
    NEED(bigs.empty() && big_of.empty());
    auto make_mod = [&](const Words& words) {
        VkShaderModuleCreateInfo mci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mci.codeSize = words.size() * 4, mci.pCode = words.data();
        VkShaderModule out = VK_NULL_HANDLE;
        NEED(create_shader_module(dev.device, &mci, nullptr, &out) == VK_SUCCESS);
        return out;
    };
    const VkShaderModule dm_p1 = make_mod(kPass1Spv);
    const VkShaderModule dm_p2 = make_mod(kPass2Spv);
    const VkShaderModule dm_post = make_mod(kPostpassSpv);
    const VkShaderModule dm_written = make_mod(kWrittenSpv);
    NEED(modules.count(dm_p1) == 1 && (modules[dm_p1].kind & 2) == 0 && (modules[dm_p1].kind & 1) != 0 && (modules[dm_p1].kind & 4) != 0);
    NEED(modules.count(dm_p2) == 1 && (modules[dm_p2].kind & 2) == 0 && (modules[dm_p2].kind & 1) == 0 && (modules[dm_p2].kind & 4) != 0);
    NEED(modules.count(dm_post) == 1 && (modules[dm_post].kind & 2) == 0 && (modules[dm_post].kind & 1) != 0 && (modules[dm_post].kind & 4) != 0);
    NEED(modules.count(dm_written) == 0 || (modules[dm_written].kind & (2 | 4)) == 0);
    VkPipelineShaderStageRequiredSubgroupSizeCreateInfo dsg[3]{};
    VkComputePipelineCreateInfo dcis[3]{};
    const VkShaderModule dmods[3] = {dm_p1, dm_p2, dm_post};
    const char* dnames[3] = {"fsr4_model_test_pass1", "fsr4_model_test_pass2", "fsr4_model_test_postpass"};
    for (int i = 0; i < 3; i++) {
        dsg[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO;
        dsg[i].requiredSubgroupSize = 32;
        dcis[i].sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        dcis[i].stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        dcis[i].stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        dcis[i].stage.module = dmods[i];
        dcis[i].stage.pName = dnames[i];
        dcis[i].stage.pNext = &dsg[i];
        dcis[i].layout = pl_lay;
    }
    VkPipeline dpipes[3]{};
    NEED(create_compute_pipelines(dev.device, VK_NULL_HANDLE, 3, dcis, nullptr, dpipes) == VK_SUCCESS);
    wait_jobs();
    NEED(tail_pipes.empty() && tail_count.load() == 0);
    NEED(sync_pipes.size() == 3);
    NEED(sync_pipes[0].req_lanes == 64 && sync_pipes[1].req_lanes == 32 && sync_pipes[2].req_lanes == 64);
    NEED(own_pipes.size() == 3 && better_count.load() == 3);
    const RecordedPipe* dp1 = find_own("fsr4_model_test_pass1");
    const RecordedPipe* dp2 = find_own("fsr4_model_test_pass2");
    const RecordedPipe* dpost = find_own("fsr4_model_test_postpass");
    NEED(dp1 && dp1->has_req && dp1->req_lanes == 64);
    NEED(dp2 && dp2->has_req && dp2->req_lanes == 32);
    NEED(dpost && dpost->has_req && dpost->req_lanes == 64);
    NEED(headroom_wants.size() == 3);
    for (uint64_t w : headroom_wants) NEED(w == (256ull << 20));
    // Swapping better[original] cleanly on bind with zero tail upload on dispatch
    for (int i = 0; i < 3; i++) {
        NEED(better.count(dpipes[i]) == 1);
        cmd_bind_pipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, dpipes[i]);
        NEED(last_bound == better[dpipes[i]]);
        cmd_dispatch(cb, 1, 1, 1);
    }
    NEED(updates == 0 && barriers == 0 && plains_made == 0 && dispatches == 3);
    // Below 256 MiB available commit memory, compact build is skipped safely
    mock_avail = (256ull << 20) - 1;
    own_pipes.clear();
    VkPipeline low_mem_pipe = VK_NULL_HANDLE;
    NEED(create_compute_pipelines(dev.device, VK_NULL_HANDLE, 1, &dcis[1], nullptr, &low_mem_pipe) == VK_SUCCESS);
    wait_jobs();
    NEED(own_pipes.empty() && better.count(low_mem_pipe) == 0);
    mock_avail = 16ull << 30;
    // 8. make_context suppress lifting: AMD INT8 Lite (stand-in, forced, native) is tuned; non-AMD / RX_VK_FSR4_TUNE=0 untouched
    {
        const MockContext standin_amd = eval_make_context_tune(true, true, FSR4_MODEL_AUTO, fsr4_models::MODEL_UNKNOWN);
        NEED(!suppressed.load() && standin_amd.tuned && fsr4_models::last_selected == fsr4_models::SELECT_LITE);
        const MockContext forced_amd = eval_make_context_tune(true, false, FSR4_MODEL_LITE, fsr4_models::MODEL_INT8);
        NEED(!suppressed.load() && forced_amd.tuned && fsr4_models::last_selected == fsr4_models::SELECT_LITE);
        const MockContext native_lite = eval_make_context_tune(true, false, FSR4_MODEL_AUTO, fsr4_models::MODEL_LITE);
        NEED(!suppressed.load() && native_lite.tuned && fsr4_models::last_selected == fsr4_models::SELECT_AUTO);
        const MockContext non_amd_or_off = eval_make_context_tune(false, true, FSR4_MODEL_AUTO, fsr4_models::MODEL_UNKNOWN);
        NEED(suppressed.load() && !non_amd_or_off.tuned);
        const MockContext auto_off = eval_make_context_tune(false, false, FSR4_MODEL_AUTO, fsr4_models::MODEL_INT8);
        NEED(suppressed.load() && !auto_off.tuned);
    }
    // 9. Auto -> Lite model switch on RDNA 1/2 (arrays_to_buffer_on=true): begin_context() clears cur so Lite's smaller
    //    (<= 64 MiB) buffer never binds Lite's shaders against the prior live Auto context's > 64 MiB Big tail.
    {
        bigs.clear(), big_of.clear(), cur = 0, next_gen = 1, modules.clear();
        arrays_to_buffer_on = true;
        postpass_wave64 = false;
        suppressed = false;
        set_lite(false);
        VkBufferCreateInfo abci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        abci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        abci.size = 128ull << 20;
        VkBuffer auto_big = VK_NULL_HANDLE;
        NEED(create_buffer(dev.device, &abci, nullptr, &auto_big) == VK_SUCCESS);
        NEED(cur == 1 && bigs.count(1) == 1 && bigs[1].tail.empty());
        const size_t tail_before = bigs[1].tail.size();
        // Switch Auto -> Lite before Context 1 is destroyed (as prepare() does before release()/temporal_later):
        const MockContext lite_ctx = eval_make_context_tune(true, false, FSR4_MODEL_LITE, fsr4_models::MODEL_INT8);
        NEED(!suppressed.load() && lite_ctx.tuned && cur == 0 && bigs.count(1) == 1);
        abci.size = 24ull << 20;
        VkBuffer lite_buf = VK_NULL_HANDLE;
        NEED(create_buffer(dev.device, &abci, nullptr, &lite_buf) == VK_SUCCESS);
        NEED(cur == 0 && bigs.count(1) == 1);
        const VkShaderModule lm_p2 = make_mod(kPass2Spv);
        const VkShaderModule lm_post = make_mod(kPostpassSpv);
        NEED(modules.count(lm_p2) == 1 && (modules[lm_p2].kind & 2) == 0 && (modules[lm_p2].kind & 4) != 0);
        NEED(modules.count(lm_post) == 1 && (modules[lm_post].kind & 2) == 0 && (modules[lm_post].kind & 4) != 0);
        NEED(bigs[1].tail.size() == tail_before);
    }
    // 10. Non-4.1.2 (expanded_unroll=false) with postpass_wave64=true: postpass gets Wave64 (kind=1|4) but must NOT be
    //     sent to spirv_unroll_legacy (legacy unroller is for network layers only).
    {
        bigs.clear(), big_of.clear(), cur = 0, modules.clear(), tail_pipes.clear(), better.clear(), pending_token.clear();
        tail_count = 0, better_count = 0;
        own_pipes.clear(), sync_pipes.clear();
        arrays_to_buffer_on = false;
        postpass_wave64 = true;
        set_lite(true);
        expanded_unroll = false;
        compact_builds = true;
        suppressed = false;
        const VkShaderModule np_post = make_mod(kPostpassSpv);
        NEED(modules.count(np_post) == 1 && (modules[np_post].kind & 1) != 0 && (modules[np_post].kind & 4) != 0);
        VkPipelineShaderStageRequiredSubgroupSizeCreateInfo nsg{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO};
        nsg.requiredSubgroupSize = 32;
        VkComputePipelineCreateInfo nci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        nci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        nci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        nci.stage.module = np_post;
        nci.stage.pName = "fsr4_model_test_postpass";
        nci.stage.pNext = &nsg;
        nci.layout = pl_lay;
        const int wc_before = worker_csm_calls;
        VkPipeline np_pipe = VK_NULL_HANDLE;
        NEED(create_compute_pipelines(dev.device, VK_NULL_HANDLE, 1, &nci, nullptr, &np_pipe) == VK_SUCCESS);
        wait_jobs();
        NEED(worker_csm_calls == wc_before && own_pipes.empty() && pending_token.count(np_pipe) == 0 && better.count(np_pipe) == 0);
        NEED(sync_pipes.size() == 1 && sync_pipes[0].req_lanes == 64);
    }
}
