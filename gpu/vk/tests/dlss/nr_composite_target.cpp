// DLSS 5's composite (vk_dlss.cpp nr_composite, cut) with a recording Vulkan: its descriptor target is its own image,
// never the upscaler's picture; the push constants (sizes, the active subrect, the strengths clamped) as the shader reads.
#include "check.h"
#include "std_all.h"
using VkCommandBuffer=int; using VkDescriptorType=int;
enum { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
       VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
       VK_SUCCESS, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_LAYOUT_GENERAL, VK_NULL_HANDLE,
       VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, VK_PIPELINE_BIND_POINT_COMPUTE, VK_SHADER_STAGE_COMPUTE_BIT };
struct TemporalImage { int view=0; uint32_t width=20,height=10; };
struct Image : TemporalImage {};
struct State {
    int nr_comp=1,nr_set=1,nr_layout=1,point=1;
    bool nr_hdr_active=false,nr_scaled=false;
    uint32_t nr_original_w=20,nr_original_h=10;
    struct { int debug=1,detail=154,color=113,highlight=20; } nr_controls;
    TemporalImage color{3,10,5},depth{4,10,5},motion{5,10,5},nr_output{6,10,5},nr_hdr_original{2,30,15};
    Image nr_composed;
} state;
State& st() { return state; }
struct { int device=0; } dev;
struct VkSamplerCreateInfo { int sType=0,magFilter=0,minFilter=0,addressModeU=0,addressModeV=0,addressModeW=0; };
int vkCreateSampler(int,const VkSamplerCreateInfo*,void*,int*) { return VK_SUCCESS; }
bool make_image(int,Image& im,int,uint32_t w,uint32_t h) { im.view=99;im.width=w;im.height=h;return true; }
#define BUILTIN_SPV_ARGS(words) words,sizeof words
const int DLSS_NR_COMPOSITE_COMP_SPV[]={0};
bool make_pipeline(const int*,size_t,const int*,int,int,int&,int&,int&) { return true; }
struct VkDescriptorImageInfo { int sampler,view,layout; };
struct VkWriteDescriptorSet { int sType=0,dstBinding=0,descriptorCount=0,descriptorType=0; const VkDescriptorImageInfo* pImageInfo=nullptr; };
int written=0,original=0; int push[11]{};
float pushed(int i) { float f; std::memcpy(&f,&push[i],4); return f; }
void full_barrier(int) {}
void vkCmdBindPipeline(int,int,int) {}
void vkCmdPushDescriptorSetKHR(int,int,int,int,int n,VkWriteDescriptorSet* writes) {
    CHECK((n==6));written=writes[4].pImageInfo->view;original=writes[5].pImageInfo->view;
}
void vkCmdPushConstants(int,int,int,int,size_t n,const void* data) { CHECK((n==sizeof push));std::memcpy(push,data,n); }
void vkCmdDispatch(int,uint32_t,uint32_t,int) {}
#include "cut/nr_composite.inc"
TEST_CASE("DLSS 5's composite target and push constants") {
    TemporalImage output{2,30,15};
    for(bool hdr : {false,true}) {
        state={}; state.nr_hdr_active=hdr;state.nr_scaled=!hdr;state.nr_hdr_original=output;
        state.nr_original_w=30;state.nr_original_h=15;
        CHECK((nr_composite(0,10,5,true)));
        CHECK((written==state.nr_composed.view && written!=0 && written!=output.view));
        CHECK((state.nr_composed.width==30 && state.nr_composed.height==15 && original==2));
        CHECK((push[0]==30 && push[1]==15 && push[2]==10 && push[3]==5));
    }
    // (the strengths and the guard as the shader reads them: hundredths and tenths to floats, clamped)
    CHECK((pushed(6)==1.54f && pushed(7)==1.13f && pushed(8)==2.0f && push[9]==1));
    state.nr_controls.detail=-5;state.nr_controls.color=999;state.nr_controls.highlight=1;
    CHECK((nr_composite(0,10,5,true)));
    CHECK((pushed(6)==0.0f && pushed(7)==2.0f && pushed(8)==1.0f));
    state={};state.nr_scaled=true;state.nr_hdr_original={7,40,20};
    CHECK((nr_composite(0,10,5,true)));
    CHECK((written==state.nr_composed.view)); // (debug views too: never the upscaler's own picture)
    CHECK((push[4]==20 && push[5]==10)); // Active render subrect, not the larger allocation.
    state.nr_controls.debug=0;
    CHECK((nr_composite(0,10,5,true)));
    CHECK((written==state.nr_composed.view && state.nr_composed.width==40));
    // (the picture the model saw, full size and SDR: the composite works at its size)
    state={};state.nr_controls.debug=0;
    CHECK((nr_composite(0,10,5,true)));
    CHECK((state.nr_composed.width==10 && state.nr_composed.height==5 && push[10]==0 && original==3));
}
