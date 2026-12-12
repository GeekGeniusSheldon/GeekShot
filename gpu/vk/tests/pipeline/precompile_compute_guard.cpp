// The precompile's compute arm under Windows structured exceptions (vk_draw.cpp guarded_compute and the arm, cut): a driver
// fault in vkCreateComputePipelines is caught, noted and counted as failed; a refusal is failed; an abandoned start lets go.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "self_run.h"
#include "std_all.h"
#include <cstddef>
using VkResult=int; using VkPipeline=uintptr_t; using VkPipelineCache=uintptr_t;
constexpr VkResult VK_SUCCESS=0; constexpr uintptr_t VK_NULL_HANDLE=0;
constexpr int VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO=10;
constexpr int VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO=11;
constexpr int VK_SHADER_STAGE_COMPUTE_BIT=12;
constexpr int VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT=0x100;
struct VkComputePipelineCreateInfo {
 int sType; struct {int sType=0,stage=0;uintptr_t module=0;const char*pName=nullptr;} stage;
 uintptr_t layout=0; int flags=0;
};
struct {uintptr_t device=0x1234;struct{bool pipelineCreationCacheControl=false;}vk13;}dev;
VkPipelineCache pcache=0x5678;
struct Program {struct Stage{uintptr_t module;};std::vector<Stage>stages{{0x2468}};unsigned workgroup[3]{32,1,1};uintptr_t layout=0x1357;VkPipeline compute_pipeline=0xbeef;std::atomic<bool> optimize_owed{false};};
bool serial_builds_on(){return false;} bool intel_quick_compute(){return false;}   // (not Intel's one-at-a-time builds)
struct Pre {std::mutex mu;bool abandoned=false;std::atomic<size_t> computes_cached{0},computes_compiled{0},computes_failed{0};};
constexpr int VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT=0x1;
bool env_on(const char*){return false;}   // (RX_VK_NOOPT: not set, and the precompile does not follow it)
int mode=0,calls=0,destroys=0,logged=0; bool completed=false;
void logf(const char*,...){++logged;}
int faults_noted=0; void note_driver_fault(){++faults_noted;}
#define EXPECT(c) do {if(!(c)){std::printf("FAIL line %d: %s\n",__LINE__,#c);std::fflush(stdout);std::_Exit(7);}}while(0)
const VkComputePipelineCreateInfo* expected_ci=nullptr; VkPipeline* expected_out=nullptr;
void pin_subgroup(decltype(VkComputePipelineCreateInfo::stage)&stage,unsigned x,unsigned long long n){EXPECT(x==32);EXPECT(n==32);EXPECT(stage.stage==12);}
void pin_compute(decltype(VkComputePipelineCreateInfo::stage)&stage,const Program&p){pin_subgroup(stage,p.workgroup[0],1ull*p.workgroup[0]*p.workgroup[1]*p.workgroup[2]);}
VkResult vkCreateComputePipelines(uintptr_t device,VkPipelineCache cache,unsigned count,const VkComputePipelineCreateInfo*ci,const void*allocator,VkPipeline*out){
 EXPECT(device==dev.device&&cache==pcache&&count==1&&allocator==nullptr&&out);
 EXPECT(ci&&ci->sType==10&&ci->stage.sType==11&&ci->stage.stage==12&&ci->stage.module==0x2468&&ci->layout==0x1357);
 EXPECT(ci->stage.pName&&std::string(ci->stage.pName)=="main");
 if(expected_ci)EXPECT(ci==expected_ci); if(expected_out)EXPECT(out==expected_out);
 ++calls;
 if(mode==1){*out=0xdead;RaiseException(EXCEPTION_ACCESS_VIOLATION,0,0,nullptr);}   // (a handle written, then the fault)
 if(mode==2){*out=VK_NULL_HANDLE;return -4;}
 *out=0xcafe;return VK_SUCCESS;
}
void vkDestroyPipeline(uintptr_t device,VkPipeline made,const void*allocator){EXPECT(device==dev.device&&made==0xcafe&&allocator==nullptr);++destroys;}
#include "cut/guard_wrapper.inc"
VkResult cached_compute(const VkComputePipelineCreateInfo*ci,VkPipeline*pl){return guarded_compute(pcache,ci,pl);}   // (before play)
#include "cut/computes_arm_helpers.inc"
void actual_arm(Program&program,Pre*pre){std::vector<Program*>computes{&program};size_t i=0;
#include "cut/guard_arm.inc"
completed=true;}
static int run_case(const char* name){   // (one case, 0-4, in a process of its own: a fault ends nothing else)
 SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
 int which=std::atoi(name);Program program;Pre pre;
 if(which==4){
  mode=1;VkComputePipelineCreateInfo ci{10};ci.stage={11,12,0x2468,"main"};ci.layout=0x1357;VkPipeline out=0;
  expected_ci=&ci;expected_out=&out;
  EXPECT(guarded_compute(pcache,&ci,&out)==-77);EXPECT(calls==1&&out==0&&logged==1&&faults_noted==1);return 0;
 }
 mode=which==1?1:which==2?2:0;pre.abandoned=which==3;
 std::thread worker([&]{actual_arm(program,&pre);});worker.join();
 EXPECT(completed&&calls==1);
 EXPECT(pre.computes_cached==0&&pre.computes_compiled==(which==0||which==3?1u:0u)&&pre.computes_failed==(which==1||which==2?1u:0u));
 if(which==0)EXPECT(program.compute_pipeline==0xcafe&&destroys==0);
 if(which==1||which==2)EXPECT(program.compute_pipeline==0&&destroys==0);
 if(which==3)EXPECT(program.compute_pipeline==0xbeef&&destroys==1);
 return 0;
}

TEST_CASE("the compute arm under a driver fault") {
    for (const char* c : {"0", "1", "2", "3", "4"}) {
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, c, ": ", r.out);
    }
}

LS_SELF_MAIN(run_case)
