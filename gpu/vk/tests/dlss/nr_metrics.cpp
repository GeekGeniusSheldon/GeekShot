// DLSS 5 (NR) on the overlay (vk_dlss.cpp, cut): its GPU time from timestamps at the Dev level only, read once the GPU is
// done (no wait), in bounded slots whose pool the deferred reads keep; its images' memory counted once, read without asking
// the allocator, given back with them; shown only while NR really runs.
#include "check.h"
#include "std_all.h"
#include "gpu/vk/nr_metrics.h"
#include "gpu/vk/dlss_nr_support.h"
#include "gpu/vk/upscaler_rows.h"
using namespace mkwvk;
using VkDevice=int; using VkQueryPool=int; using VkCommandBuffer=int;
constexpr int VK_NULL_HANDLE=0, VK_SUCCESS=0, VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO=1;
constexpr int VK_QUERY_TYPE_TIMESTAMP=1, VK_QUERY_RESULT_64_BIT=1;
constexpr int VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT=1, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT=2;
struct VkQueryPoolCreateInfo { int sType, queryType=0, queryCount=0; };
struct { int device=1; struct { struct { bool timestampComputeAndGraphics=true; double timestampPeriod=2; } limits; } props; } dev;
int creates=0, destroys=0, writes=0, reads=0, resets=0;
bool available=true;
bool create_ok=true;
int vkCreateQueryPool(int,const VkQueryPoolCreateInfo* info,void*,int* pool) {
    CHECK(info->queryCount==64); *pool=++creates; return create_ok ? VK_SUCCESS : 1;
}
void vkDestroyQueryPool(int,int,void*) { ++destroys; }
void vkCmdResetQueryPool(int,int,int,int count) { CHECK(count==2); ++resets; }
void vkCmdWriteTimestamp2(int,int,int,int) { ++writes; }
int vkGetQueryPoolResults(int,int,int,int count,size_t size,uint64_t* ticks,size_t stride,int flags) {
    CHECK((count==2 && size==16 && stride==8 && flags==VK_QUERY_RESULT_64_BIT));
    ++reads; ticks[0]=100; ticks[1]=150; return available ? VK_SUCCESS : 1;
}
namespace fps_stats { constexpr int kDev=4; }
std::atomic<int> fps_level_now{0};
dlss_nr::Metrics nr_metrics;
std::vector<std::function<void()>> retired;
void temporal_later(std::function<void()> fn) { retired.push_back(std::move(fn)); }
enum { NR_WAITING, NR_ACTIVE, NR_PENDING };
std::atomic<int> g_nr_status{NR_ACTIVE};
uint64_t current_frame=10;
uint64_t texture_frame_no() { return current_frame; }
int mode=1;
int temporal_mode() { return mode; }
dlss_nr::Issue issue=dlss_nr::Issue::none;
dlss_nr::Issue dlss_nr_issue() { return issue; }
using VmaAllocation=void*;
struct TemporalImage { int image=0, view=0; };
int image_frees=0, allocation_reads=0;
void vkDestroyImageView(int,int,void*) {}
void destroy_image(int,VmaAllocation) { ++image_frees; }
uint64_t allocation_size(VmaAllocation) { ++allocation_reads; return 64; }
#include "cut/nr_metrics_types.inc"
;
#include "cut/nr_metrics_timer.inc"
;
#include "cut/nr_metrics_span.inc"
;
struct State { std::shared_ptr<NrTimer> nr_timer; Image nr_output, nr_composed, nr_depth, nr_motion, nr_hdr_proxy; } state;
State& st() { return state; }
#include "cut/nr_metrics_fns.inc"
void account(Image& im) {
#include "cut/nr_metrics_account.inc"
}
void collect() { auto done=std::move(retired); retired.clear(); for (auto& fn:done) fn(); }
TEST_CASE("NR timestamps: Dev level only, read later, bounded slots, the pool kept by the commands that use it") {
    {   // A concurrent UI read either sees one complete sample count or defers.
        dlss_nr::Metrics counters;
        std::atomic<bool> done{false};
        std::thread writer([&] { for (int i=0;i<10000;i++) counters.sample(100); done=true; });
        do {
            uint64_t ns=0, count=0;
            if (counters.read_timing(ns,count)) CHECK((ns==100*count));
        } while (!done.load());
        writer.join();
        uint64_t ns=0, count=0;
        CHECK((counters.read_timing(ns,count) && count==10000 && ns==1000000));
    }
    CHECK((!dlss_nr_metrics().active)); // No successful NR evaluation, even if the menu asks for it.
    nr_metrics.requested=true; nr_metrics.evaluated_frame=current_frame;
    CHECK((dlss_nr_metrics().active));
    nr_metrics.requested=false; CHECK((!dlss_nr_metrics().active));
    nr_metrics.requested=true;
    nr_metrics.bypass=true; CHECK((!dlss_nr_metrics().active)); nr_metrics.bypass=false;
    g_nr_status=NR_WAITING; CHECK((!dlss_nr_metrics().active)); g_nr_status=NR_PENDING;
    CHECK((dlss_nr_metrics().active));
    current_frame+=3; CHECK((!dlss_nr_metrics().active)); current_frame-=3;
    mode=0; CHECK((!dlss_nr_metrics().active)); mode=1;
    issue=dlss_nr::Issue::unavailable; CHECK((!dlss_nr_metrics().active)); issue=dlss_nr::Issue::none;
    auto& im=state.nr_output; im.image=1; account(im);
    CHECK((nr_metrics.owned_bytes==64 && allocation_reads==1));
    for(int i=0;i<100;i++) CHECK((dlss_nr_metrics().owned_bytes==64));
    CHECK((allocation_reads==1)); // Reading the overlay performs no allocator query.
    drop_image(im); CHECK((!im.image && nr_metrics.owned_bytes==64 && image_frees==0));
    collect(); CHECK((nr_metrics.owned_bytes==0 && image_frees==1));
    auto& proxy=state.nr_hdr_proxy; proxy.image=3; account(proxy);
    CHECK((nr_metrics.owned_bytes==64 && allocation_reads==2));
    drop_image(proxy); collect(); CHECK((nr_metrics.owned_bytes==0));
    Image shared; shared.image=2; account(shared); CHECK((allocation_reads==2));
    drop_image(shared); collect(); CHECK((nr_metrics.owned_bytes==0)); // Shared SR inputs are not NR memory.
    CHECK((nr_time_begin(1).slot==-1 && creates==0 && writes==0));
    fps_level_now=fps_stats::kDev;
    dev.props.limits.timestampComputeAndGraphics=false;
    CHECK((nr_time_begin(1).slot==-1 && creates==0));
    dev.props.limits.timestampComputeAndGraphics=true;
    create_ok=false;
    CHECK((nr_time_begin(1).slot==-1));
    CHECK((nr_time_begin(1).slot==-1 && creates==1)); // Optional metric failure is not retried every frame.
    state.nr_timer.reset(); CHECK((destroys==0));
    create_ok=true; creates=0;
    for(int i=0;i<32;i++) { auto span=nr_time_begin(1); CHECK((span.slot==i)); nr_time_end(1,span,true); }
    CHECK((nr_time_begin(1).slot==-1 && creates==1 && writes==64 && reads==0));
    CHECK((nr_metrics.samples==0)); // No synchronous query read or CPU/GPU wait.
    collect(); CHECK((nr_metrics.samples==32 && nr_metrics.gpu_ns==3200 && reads==32));
    { auto span=nr_time_begin(1); CHECK((span.slot==0)); nr_time_end(1,span,false); }
    collect(); CHECK((nr_metrics.samples==32)); // Failed NR is not a timing sample.
    available=false;
    { auto span=nr_time_begin(1); nr_time_end(1,span,true); }
    collect(); CHECK((nr_metrics.samples==32));
    available=true;
    { auto span=nr_time_begin(1); nr_time_end(1,span,true); }
    state.nr_timer.reset(); CHECK((destroys==0)); // Deferred command still owns its pool.
    collect(); CHECK((destroys==1 && nr_metrics.samples==33));
}
