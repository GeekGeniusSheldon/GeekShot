// The FSR 3.1 backends' constants (vk_fsr3.cpp upscale, vk_fsr3fi.cpp generate) stay owned by their recording: the GPU
// reads each evaluation's own bytes through the real draw stream, slot reuse, workers, growth and failed reservations,
// coherent or not; a failed reservation consumes no history. One process per case.
#define _CRT_SECURE_NO_WARNINGS
#include "self_run.h"
#include <vulkan/vulkan.h>
#include "part_adaptive_fast.h"
#include "std_all.h"
#include <array>
#include <cfloat>
#include <condition_variable>
#include <utility>
static void require(bool ok,const char* why) { if(!ok) { std::printf("FAIL: %s\n",why); std::exit(1); } }
struct Allocation { std::vector<uint8_t> cpu,visible; };
namespace part_adaptive_fast = mkwvk::part_adaptive_fast;
using VmaAllocation=Allocation*;
struct { VkDevice device{}; VkQueue queue{}; VkPhysicalDeviceProperties props{}; std::mutex present_mu; } dev;
std::map<VkBuffer,Allocation> buffers;
uintptr_t serial=100;
template<class T> T handle() { return reinterpret_cast<T>(++serial); }
bool coherent=false,fail_buffer=false;
unsigned flushed=0,queued=0;
namespace rec {   // (vk_recorder.h's RX_VK_RECORDER_OWN marks, as they are with the recorder off)
std::atomic<bool> g_fast{true};   // (RX_VK_RECORDER_FAST, read for the recording)
inline void slot_begin(uint64_t) {}
inline void slot_done() {}
inline uint64_t produced() { return 0; }
struct OwnSlot { OwnSlot() {} ~OwnSlot() {} };   // (a scope, as the real one)
template <class F> bool post_slot_begin(const F&) { return false; }   // (no recorder: the slot begun here)
enum Mode { OFF, THREAD, DEFER };
inline Mode mode() { return OFF; }   // (RX_VK_RECORDER: no recorder)
inline bool wait_part(uint64_t) { return true; }   // (RX_VK_RECORDER_PARTS: no recorder thread here, every part submitted by the replay)
[[noreturn]] inline void recorder_fatal(const char*) { std::abort(); }
struct Settled { Settled() {} ~Settled() {} };   // (a scope, as the real one)
}   // namespace rec
struct AbHost { int (*ab_value)(const char*, int); };
const AbHost* host = nullptr;   // (no HOS_AB here: the switches' own values)
uint64_t rec_end_pos[64];   // (vk_replay.cpp: each slot's end in the recorder's ring)
uint64_t rec_ticket[64];    // (vk_replay.cpp, RX_VK_RECORDER_PARTS: each slot's last part handed to the recorder: none here)
void logf(const char*,...) {}
// (vk_draw.cpp, adaptive simulated turf: a recording's demand samples read back at the slot's next begin; none taken here)
void invalidate_mapped(VmaAllocation,uint64_t) {}
struct RecordingRes;
void sim_turf_begin_recording(RecordingRes&) {}
bool create_buffer(uint64_t size,VkBufferUsageFlags,bool,VkBuffer& buffer,VmaAllocation& allocation,void** mapped,bool=false) {
    if(fail_buffer) return false;
    buffer=handle<VkBuffer>(); auto& a=buffers[buffer]; a.cpu.assign((size_t)size,0x9a); a.visible.assign((size_t)size,0xc3);
    allocation=&a; *mapped=a.cpu.data(); return true;
}
void destroy_buffer(VkBuffer buffer,VmaAllocation allocation) { require(&buffers.at(buffer)==allocation,"allocation owner"); buffers.erase(buffer); }
uint64_t flushed_offset=0,flushed_size=0;
void flush_mapped_range(VmaAllocation allocation,uint64_t offset,uint64_t size) {
    if(!size)return;
    require(allocation && offset<=allocation->cpu.size() && size<=allocation->cpu.size()-offset,"valid stream flush range");
    std::copy_n(allocation->cpu.begin()+offset,(size_t)size,allocation->visible.begin()+offset); flushed++;
    flushed_offset=offset;flushed_size=size;
}
template <class... A> [[maybe_unused]] void skip_flush(A...) {}
[[maybe_unused]] void flush_mapped(VmaAllocation allocation,uint64_t size) { flush_mapped_range(allocation,0,size); }
#include "cut/dsv_sim_turf_sample.inc"
;
#include "cut/dsv_recording_res.inc"
;
std::deque<RecordingRes> res;
thread_local RecordingRes* cur=nullptr;
const uint64_t kStream=1024;
constexpr VkBufferUsageFlags kStreamUse=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
VkBufferUsageFlags stream_usage(){return kStreamUse;}   // (DrawIdDirect: vk_draw.cpp adds the indirect usage on MoltenVK only; not this device)
std::atomic<uint64_t> stream_extra{0},stream_grown{0},stream_peak{0},pools_extra{0};
bool stream_grow_off() { return false; }
#include "cut/dw_buffer_ref.inc"
;
#include "cut/fsr_uo_uniform_upload.inc"
;

#include "cut/fsr_uo_stream.inc"
VkCommandBuffer rec_cmd{};
uint64_t rec_value=0,targets_serial=0;
VkBuffer zero_buffer{}; VmaAllocation zero_alloc{};
VkDescriptorPool make_pool(uint32_t=0) { return handle<VkDescriptorPool>(); }
uint32_t pool_shift_first() { return 1; }   // (RX_VK_DESC_POOL_GROW: a slot's first pool half size)
std::atomic<uint64_t> pools_grown{0};
void tex_desc_memo_begin_recording() {}   // (vk_draw.cpp: the memos a recording begins afresh, none kept here)
void pipe_fast_begin_recording() {}
void pipelines_undrawn_tick() {}
void cmd_fast_begin_recording() {}
void clear_load_op_begin_recording() {}
void desc_span_fast_begin_recording() {}
void ubo_ssbo_fast_begin_recording() {}
void span_heat_plain_begin_recording() {}
void draw_overhead_lean_begin_recording() {}
void push_words_bulk_begin_recording() {}
void vrs_begin_recording() {}
void mesh_conv_begin_recording() {}   // (vk_draw.cpp: RX_VK_MESH_CONV read for the recording)
VKAPI_ATTR VkResult VKAPI_CALL vkResetDescriptorPool(VkDevice,VkDescriptorPool,VkDescriptorPoolResetFlags) { return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice,VkDescriptorPool,const VkAllocationCallbacks*) {}
struct Pass {}; Pass& pass() { static Pass p;return p; }
bool work_since_barrier=false;
struct CmdBound { void reset() {} };   // (vk_draw.cpp's: what the command buffer has bound, forgotten by a new recording)
CmdBound& bound() { static CmdBound b; return b; }
void descriptors_disturbed() {}
void mesh_batch_recording_begun(RecordingRes&) {}   // (MeshBatch: the slot's secondary command buffers back to their pool)
std::unordered_map<int,int>& handle_hits() { static std::unordered_map<int,int> h;return h; }
struct BankCache { uint64_t at=0; };
std::array<std::array<BankCache,2>,2>& bank_cache() { static std::array<std::array<BankCache,2>,2> b;return b; }
void make_dummies() {}
std::atomic<uint64_t> seg_arena_made{0};   // (SegBind's arena bytes and null_storage: the arena is never taken here)
void null_storage_make() {}
void make_stand_ins() {}
void make_depth_dummies() {}
#include "cut/dsv_begin.inc"
struct Use { BufferRef ref;std::vector<uint8_t> expected; };
std::vector<Use> pending;
// A slot is recycled through the actual wait/begin functions, not a CPU frame count.
void read_pending();
struct Recording { int slot=0; VkCommandBuffer cmd{},upload{}; std::vector<VkCommandBuffer> upload_bufs{}; size_t upload_idx=0; VkCommandPool pool{},upload_pool{};VkFence fence{};uint64_t value=0,batch=0,part=0;bool submitted=false; part_adaptive_fast::UploadSlotState upload_state{}; int adaptive_mode = 2; bool upload_eager = false; bool frame_tail = false, in_order = false; uint64_t dlss_job = 0; };
thread_local Recording* up_rec=nullptr;
struct {
    std::atomic<uint64_t> parts{0}, lazy_skips{0}, mismatches{0};
    std::atomic<bool> active{false};
} part_adaptive_check;   // (vk_replay.cpp: RX_VK_PART_ADAPTIVE=check)
int part_adaptive_mode() { return 2; }
bool gprof_on() { return false; }
bool fo_tracking() { return false; }   // (vk_replay.cpp: the GPU profiler, the frame overlap's timestamps)
constexpr int kRecordings=2;
Recording recordings[kRecordings];int recording_index=0;
uint64_t rec_part_next=0;   // (the readback's part numbers: gpu/vk/vk_replay.cpp's begin_recording)
VkSemaphore batch_tl{};uint64_t batch_flushed=0;int flush_reason=0;constexpr int FR_SLOT=1;
int64_t st_wait_ns=0;
#define PROF(x) ((void)0)
// (how far the batches are known flushed and done: nothing known here, so each held batch is flushed and waited for)
std::atomic<uint64_t> batch_flushed_seen{0},batch_done_seen{0};
void batch_done_note(uint64_t){}
bool batch_done_poll(uint64_t*){return false;}
// (RX_VK_ASYNC_DLSS off: no job due, no frame's tail held)
constexpr bool frame_tail_open=false;
bool dlss_async_on(){return false;}
uint64_t dlss_async_rec_sent(){return 0;}
void dlss_async_due(uint64_t){}
bool memory_tail_open(){return false;}
void memory_tail_begin(){}
void queue_flush_locked(){batch_flushed=1;}
void gpu_time_collect(Recording&){} void gprof_collect(int){} void gpu_time_begin(Recording&){}
void occ_collect(){}   // (vk_replay.cpp: the occlusion counts' harvest, RX_VK_OCC_QUERIES)
void gprof_begin_recording(int,VkCommandBuffer,VkCommandBuffer){}
void texture_complete_writes(uint64_t){}   // (vk_texture.cpp: the finished writes' bookkeeping)
namespace fps_stats { enum RenderPart { kRtWork, kRtGpu, kRtIdle }; }
struct FpsRtWait { explicit FpsRtWait(int) {} ~FpsRtWait() {} };   // (vk_fps.h: the FPS counter's render lane, a scope)
void perf_part_begin(int,VkCommandBuffer){}   // (PerfInstr T1: the recording's part on the GPU timeline; RX_VK_GPU_TIMELINE off here)
uint64_t completed(){return 0;}
void memory_recording_value(uint64_t,uint64_t){} void memory_recording_part(uint64_t){} void texture_begin_recording(VkCommandBuffer,uint64_t){}
VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice,uint32_t,const VkFence*,VkBool32,uint64_t){read_pending();pending.clear();return VK_SUCCESS;}
VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice,uint32_t,const VkFence*){return VK_SUCCESS;}
VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(VkDevice,const VkSemaphoreWaitInfo* info,uint64_t){require(info->semaphoreCount==1 && *info->pValues<=batch_flushed,"held batch must be submitted before its GPU wait");read_pending();pending.clear();return VK_SUCCESS;}
VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandPool(VkDevice,VkCommandPool,VkCommandPoolResetFlags){return VK_SUCCESS;}
VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer,const VkCommandBufferBeginInfo*){return VK_SUCCESS;}
[[noreturn]] void device_lost(const char* why) {
    std::fprintf(stderr, "FAIL: device_lost: %s\n", why);
    std::exit(1);
}
[[noreturn]] void fatal_end(const char* why) {
    std::fprintf(stderr, "FAIL: fatal_end: %s\n", why);
    std::exit(1);
}
#include "cut/fsr_uo_recording_wait.inc"
#include "cut/fsr_uo_slot_begin.inc"
;
#include "cut/fsr_uo_begin_recording.inc"
void vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo*) {}
struct Inputs {
    bool use_prepared_sizes = false;
    VkImageView output = VK_NULL_HANDLE;
    VkFormat output_format = VK_FORMAT_UNDEFINED;
    bool native_pq = false;
    float max_luminance = 1;
    VkImageView color = reinterpret_cast<VkImageView>(uintptr_t(1)), depth = color, motion = color;
    VkImage color_image = reinterpret_cast<VkImage>(uintptr_t(1));
    VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;
    uint32_t render_width = 1280, render_height = 720, upscale_width = 1920, upscale_height = 1080, width = 1920, height = 1080;
    struct { float device_to_view_depth[2] = {1, 1}; } camera;
};
void free_dead() {}
template <class... T> bool prepare(T...) { return true; }
[[maybe_unused]] uint32_t frames_wanted() { return 1; }
[[maybe_unused]] bool dynamic_render_size() { return true; }
template <class R, class T> static void expect(const R& r, const T& v) {
    pending.push_back({{r.buffer, r.offset, r.size, 0}, {reinterpret_cast<const uint8_t*>(&v), reinterpret_cast<const uint8_t*>(&v) + sizeof v}});
}
#ifdef FI
constexpr uint32_t kFsr3fiMaxMade = 7;
#include "cut/fsr3fi_uo_types.inc"
struct { VkDeviceSize slot_fi = 0, slot_pyramid = 0, slot_of = 0, slot_of_spd = 0, frame_stride = 0; bool lut_uploaded = true,
         first_evaluation = true, first_frame = true, prepared_dynamic = false; uint64_t sequence = 0; uint32_t parity = 0;
         uint32_t ready = 1, made_most = 7, of_width = 1920, of_height = 1080, of_levels = 7; Image made[1]; } g;
#include "cut/fsr3fi_uo_layout.inc"
#include "cut/fsr3fi_uo_admission.inc"
    if (!uniforms.binding) return false;
    return true;
}
BufferRef upload(unsigned seed) {
    const float* times = nullptr;
    uint32_t count = 0;
#include "cut/fsr3fi_uo_reserve.inc"
    return {};
    Constants k{};
    PyramidConstants game_pyramid{}, frame_pyramid{};
    OfConstants of{};
    OfSpdConstants of_spd{};
    std::memset(&k, seed, sizeof k);
    std::memset(&game_pyramid, seed + 1, sizeof game_pyramid);
    std::memset(&frame_pyramid, seed + 2, sizeof frame_pyramid);
    std::memset(&of, seed + 3, sizeof of);
    of.pyramid_level = 0;
    std::memset(&of_spd, seed + 4, sizeof of_spd);
#include "cut/fsr3fi_uo_upload.inc"
    expect(cb_game_pyramid, game_pyramid);
    expect(cb_frame_pyramid, frame_pyramid);
    expect(cb_of_spd, of_spd);
    for (uint32_t level = 0; level <= g.of_levels; level++) {
        OfConstants want = of;
        if (level) {
            want.input_luma_resolution[0] = (int32_t)g.of_width, want.input_luma_resolution[1] = (int32_t)g.of_height;
            want.pyramid_level_count = g.of_levels, want.pyramid_level = level - 1;
        }
        expect(cb_of(level), want);
    }
    return {cb_fi.buffer, cb_fi.offset, cb_fi.size, 0};
}
#else
#include "cut/fsr3_uo_types.inc"
#include "cut/fsr3_drs_image.inc"
;
struct { VkDeviceSize slot_fsr = 0, slot_spd = 0, frame_stride = 0; bool lut_uploaded = true, first_evaluation = true,
         first_frame = true, prepared_dynamic = false; uint64_t sequence = 0; uint32_t parity = 0; Image made[1]; } g;
#include "cut/fsr3_uo_layout.inc"
#include "cut/fsr3_uo_admission.inc"
    if (!uniforms.binding) return false;
    return true;
}
BufferRef upload(unsigned seed) {
#include "cut/fsr3_uo_reserve.inc"
    return {};
    Constants k{};
    SpdConstants spd{};
    std::memset(&k, seed, sizeof k);
    std::memset(&spd, seed + 1, sizeof spd);
#include "cut/fsr3_uo_upload.inc"
#include "cut/fsr3_uo_cbs.inc"
    expect(cb_spd, spd);
    return {cb_fsr.buffer, cb_fsr.offset, cb_fsr.size, 0};
}
#endif

void read_pending() {
    for(auto& u:pending) {
        auto& a=buffers.at(u.ref.buffer);auto& seen=coherent?a.cpu:a.visible;
        require(u.ref.offset+u.expected.size()<=seen.size(),"descriptor within allocation");
        require(std::equal(u.expected.begin(),u.expected.end(),seen.begin()+u.ref.offset),"GPU must see this evaluation's authored constants");
    }
}
static void evaluate(unsigned seed) {
    auto u=upload(seed);require(bool(u),"uniform upload succeeds");
    require(flushed_offset==u.offset && flushed_size==g.frame_stride,"flush only this evaluation slice");
    require(u.offset%std::max<uint64_t>(256,dev.props.limits.minUniformBufferOffsetAlignment)==0,"uniform offset aligned");
    pending.push_back({u,std::vector<uint8_t>(sizeof(Constants),uint8_t(seed))});
}
static int run_case(const char* name) {
    const std::string arg=name, mode=arg.substr(0,arg.find(':'));coherent=arg.substr(arg.find(':')+1)=="coherent";
    dev.props.limits.minUniformBufferOffsetAlignment=512;make_uniform_layout();
    if(mode=="no-recording") { require(!upload(1),"no recording returns empty");return 0; }
    draw_begin_recording(0,handle<VkCommandBuffer>(),1);
    if(mode=="initial-missing") { cur->mapped=nullptr;require(!upload(1),"missing mapping is not a slice");return 0; }
    if(mode=="empty") { auto before=cur->used;require(!uniform_upload(0).binding && cur->used==before,"empty upload does not consume space");return 0; }
    if(mode=="admission-failure") {
        cur->used=cur->size;fail_buffer=true;g.lut_uploaded=false;
        auto before=cur->used;Inputs in;g.made[0].image=handle<VkImage>();
        require(!admitted(VK_NULL_HANDLE,in),"failed reservation rejects evaluation");
        require(cur->used==before && g.first_evaluation && g.first_frame && !g.lut_uploaded && !g.sequence && !g.parity,"failure consumes no history, initial-layout/LUT or sequence state");
        fail_buffer=false;require(admitted(VK_NULL_HANDLE,in),"same input can retry reservation");return 0;
    }
    evaluate(1);
    if(mode=="failure") {
        cur->used=cur->size;auto before=cur->used;fail_buffer=true;
        require(!upload(2) && cur->used==before,"failed growth preserves current stream and returns empty");
        fail_buffer=false;evaluate(3);read_pending();return 0;
    }
    if(mode=="workers") {
        std::thread a([]{draw_begin_recording(1,handle<VkCommandBuffer>(),2);evaluate(2);});a.join();
        std::thread b([]{draw_begin_recording(2,handle<VkCommandBuffer>(),3);evaluate(3);});b.join();
        require(cur==&res[0],"main current recording is distinct from worker TLS");evaluate(4);read_pending();return 0;
    }
    for(unsigned i=2;i<=9;i++)evaluate(i);
    if(mode=="growth") { auto more=uniform_upload(3u<<20);require(bool(more.binding),"large upload grows stream");evaluate(10); }
    if(mode=="fence-reuse" || mode=="batch-reuse") {
        Recording& old=recordings[0];old.slot=0;old.value=1;old.submitted=true;old.batch=mode=="batch-reuse"?1:0;
        old.cmd=handle<VkCommandBuffer>();old.upload=handle<VkCommandBuffer>();old.fence=handle<VkFence>();
        begin_recording(2);evaluate(11);read_pending();return 0;
    }
    read_pending();
    if(mode=="reuse") {
        pending.clear(); // Only after the authored GPU reads have completed may this slot reset.
        draw_begin_recording(0,handle<VkCommandBuffer>(),2);evaluate(11);read_pending();
    }
    return 0;
}

TEST_CASE("each evaluation's constants are what the GPU reads") {
    for (const char* cache : {"coherent", "noncoherent"})
        for (const char* c : {"queued", "growth", "reuse", "workers", "failure", "empty", "no-recording", "initial-missing",
                              "admission-failure", "fence-reuse", "batch-reuse"}) {
            const std::string name = std::string(c) + ":" + cache;
            CAPTURE(name);
            const SelfRun r = run_self(name);
            CHECK_MESSAGE(r.status == 0, r.out);
        }
}

LS_SELF_MAIN(run_case)
