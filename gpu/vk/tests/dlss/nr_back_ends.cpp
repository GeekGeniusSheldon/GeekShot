// DLSS 5's two back ends (vk_dlss.cpp nr_create_feature, nr_evaluate_feature, nr_release_feature, cut). With NVIDIA's
// file, NGX's own calls (a capability block, unsigned integers); with the FP16 file, the model's exports through the real
// forwarder (a block NGX allocates, signed integers, the model's own handle) and none of NGX's feature calls. Windows.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "check.h"
#include "std_all.h"
namespace mkwvk {
namespace dlss_nr { enum class Model { none, nvidia, fp16 }; enum class Issue { none }; }
namespace rec { enum { B_DIRECT }; inline void boundary(int) {} }
using VkCommandBuffer = void*;
struct NVSDK_NGX_Parameter { int id; };
struct NVSDK_NGX_Handle { int id; };
enum NVSDK_NGX_Result : unsigned { NVSDK_NGX_Result_Success = 0x1, NVSDK_NGX_Result_Fail = 0xBAD00000 };
enum NVSDK_NGX_Feature { NVSDK_NGX_Feature_Reserved18 = 18 };
std::string ngx;   // (what of NGX's was called, in order)
NVSDK_NGX_Parameter block_ngx{1}, block_alloc{2};
NVSDK_NGX_Handle handle_ngx{3};
NVSDK_NGX_Result NVSDK_NGX_VULKAN_GetCapabilityParameters(NVSDK_NGX_Parameter** p) { ngx += "caps "; *p = &block_ngx; return NVSDK_NGX_Result_Success; }
NVSDK_NGX_Result NVSDK_NGX_VULKAN_AllocateParameters(NVSDK_NGX_Parameter** p) { ngx += "alloc "; *p = &block_alloc; return NVSDK_NGX_Result_Success; }
void NVSDK_NGX_Parameter_SetUI(NVSDK_NGX_Parameter*, const char* k, unsigned v) { ngx += "UI:" + std::string(k) + "=" + std::to_string(v) + " "; }
void NVSDK_NGX_Parameter_SetI(NVSDK_NGX_Parameter*, const char* k, int v) { ngx += "I:" + std::string(k) + "=" + std::to_string(v) + " "; }
NVSDK_NGX_Result NVSDK_NGX_VULKAN_CreateFeature(VkCommandBuffer, NVSDK_NGX_Feature f, NVSDK_NGX_Parameter*, NVSDK_NGX_Handle** h) {
    ngx += "create" + std::to_string((int)f) + " "; *h = &handle_ngx; return NVSDK_NGX_Result_Success;
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_EvaluateFeature(VkCommandBuffer, const NVSDK_NGX_Handle*, const NVSDK_NGX_Parameter*, void*) {
    ngx += "evaluate "; return NVSDK_NGX_Result_Success;
}
NVSDK_NGX_Result NVSDK_NGX_VULKAN_ReleaseFeature(NVSDK_NGX_Handle*) { ngx += "release "; return NVSDK_NGX_Result_Success; }
struct State { dlss_nr::Model nr_model = dlss_nr::Model::none; };
State& st() { static State s; return s; }
// (the model's exports: what reached them, and from where)
std::string model;
int model_handle = 0;
extern "C" {
__attribute__((noinline)) int __cdecl fake_create(void* cmd, int f, void* p, void** h) {
    model += "create" + std::to_string(f) + (p == &block_alloc ? ":alloc" : ":?") + (cmd == (void*)0x9 ? "" : ":cmd?") + " ";
    *h = &model_handle; return 1;
}
__attribute__((noinline)) int __cdecl fake_evaluate(void*, void* h, void* p, void* cb) {
    model += std::string("evaluate") + (h == &model_handle && p == &block_alloc && !cb ? "" : ":?") + " "; return 1;
}
__attribute__((noinline)) int __cdecl fake_release(void* h) { model += std::string("release") + (h == &model_handle ? "" : ":?") + " "; return 1; }
}
#include "cut/nr_direct.inc"
#include "cut/nr_back_ends.inc"
} // namespace mkwvk
using namespace mkwvk;
TEST_CASE("DLSS 5's back ends: NGX's calls for NVIDIA's file, the model's through the forwarder for the FP16 one") {
    const char* argv[] = {nullptr, NR_FORWARDER};
    // NVIDIA's file: NGX's own calls, as before
    st().nr_model = dlss_nr::Model::nvidia;
    CHECK((!nr_direct()));
    NVSDK_NGX_Parameter* p = nullptr;
    NVSDK_NGX_Handle* h = nullptr;
    CHECK((nr_new_params(&p) == NVSDK_NGX_Result_Success && p == &block_ngx));
    nr_set_int(p, "DLSSNR.Width", 1712);
    CHECK((nr_create_feature((void*)0x9, p, &h) == NVSDK_NGX_Result_Success && h == &handle_ngx));
    CHECK((nr_evaluate_feature((void*)0x9, h, p) == NVSDK_NGX_Result_Success));
    nr_release_feature(h);
    CHECK((ngx == "caps UI:DLSSNR.Width=1712 create18 evaluate release " && model.empty()));
    // the FP16 file: the model's exports through the forwarder, and nothing of NGX's feature calls
    ngx.clear();
    st().nr_model = dlss_nr::Model::fp16;
    CHECK((nr_direct()));
    NrDirect& d = nrd();
    d.forwarder = LoadLibraryA(argv[1]);
    REQUIRE((d.forwarder));
    d.create = reinterpret_cast<NrDirect::Create>(reinterpret_cast<void*>(GetProcAddress(d.forwarder, "longshot_nr_create")));
    d.evaluate = reinterpret_cast<NrDirect::Evaluate>(reinterpret_cast<void*>(GetProcAddress(d.forwarder, "longshot_nr_evaluate")));
    d.release = reinterpret_cast<NrDirect::Release>(reinterpret_cast<void*>(GetProcAddress(d.forwarder, "longshot_nr_release")));
    REQUIRE((d.create && d.evaluate && d.release));
    d.model_create = (void*)fake_create, d.model_evaluate = (void*)fake_evaluate, d.model_release = (void*)fake_release;
    CHECK((nr_new_params(&p) == NVSDK_NGX_Result_Success && p == &block_alloc));
    nr_set_int(p, "DLSSNR.Width", 1712);
    CHECK((nr_create_feature((void*)0x9, p, &h) == NVSDK_NGX_Result_Success && (void*)h == &model_handle));
    CHECK((nr_evaluate_feature((void*)0x9, h, p) == NVSDK_NGX_Result_Success));
    nr_release_feature(h);
    CHECK((ngx == "alloc I:DLSSNR.Width=1712 "));
    CHECK((model == "create18:alloc evaluate release "));
    // (a model that says it made the feature but gives no handle: a failure, not a null feature)
    model_handle = 0;
    d.model_create = (void*)+[](void*, int, void*, void** out) -> int { *out = nullptr; return 1; };
    h = &handle_ngx;
    CHECK((nr_create_feature((void*)0x9, p, &h) == NVSDK_NGX_Result_Fail && h == nullptr));
}
