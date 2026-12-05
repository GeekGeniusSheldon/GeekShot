"""Run the production fixed shares' upscale (vk_draw.cpp fixed_share_upscale) with Vulkan spies: one dispatch of
shaders/fixed_share_upscale.comp (AMD's FSR 1 EASU) at the output's size in an RX_VK_PASS_TIMING span of its name, both
bindings valid images, EASU's constants for the ratio, nothing recorded beyond 2x a side (33%), and RX_VK_FIXED_SHARE_EASU=0
giving the call back to the plain stretch. Also fixed_share_network: the four keys (67%, 58%, 50%, 33%) and nothing near
them. Each case is a process of its own, as the switch is read once.

    python -I -B tests/test_fixed_share_upscale.py --cxx g++ --headers <Vulkan headers' include folder>
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

RUN_ALL_ARGS = ['--cxx', '{cxx}', '--headers', '{vulkan_headers}']
ROOT = Path(__file__).resolve().parents[1]


def block(text, signature):
    start = text.rindex(signature)   # (the definition, after the forward declaration)
    end = text.index('{', start) + 1
    depth = 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


FIXTURE = r'''
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/shaders/fixed_share_upscale_comp_spv.h"
struct Texture { uint32_t width = 640, height = 360; VkFormat format = VK_FORMAT_B10G11R11_UFLOAT_PACK32; };
struct { bool push_descriptor = true; VkDevice device = nullptr; } dev;
template <class T> T handle(uintptr_t n) { return reinterpret_cast<T>(n); }
uintptr_t next_handle = 100;
uint64_t frame = 10;
unsigned dispatches = 0, disturbed = 0, logs = 0;
std::string fail;   // (which creation fails: set, layout or sampler)
std::vector<std::string> events, logged;
struct Push { int32_t size[2]; uint32_t pad[2]; uint32_t con[16]; } push{};
struct IntelDriverGate {};
struct BuiltinSpv { const uint32_t* code; size_t size; };
#define BUILTIN_SPV(words) BuiltinSpv{words, sizeof words}
VkResult vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo* i, const VkAllocationCallbacks*, VkDescriptorSetLayout* p) {
    assert(i->bindingCount == 2 && (i->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR));
    *p = handle<VkDescriptorSetLayout>(++next_handle); return fail == "set" ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
}
VkResult vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo* i, const VkAllocationCallbacks*, VkPipelineLayout* p) {
    assert(i->pushConstantRangeCount == 1 && i->pPushConstantRanges[0].size == sizeof(Push));
    assert(fail != "set"); *p = handle<VkPipelineLayout>(++next_handle); return fail == "layout" ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
}
VkResult guarded_shader_module(const VkShaderModuleCreateInfo* i, VkShaderModule* p) {
    assert(i->pCode == FIXED_SHARE_UPSCALE_COMP_SPV); *p = handle<VkShaderModule>(++next_handle); return VK_SUCCESS;
}
VkResult texture_compute_pipeline(const VkComputePipelineCreateInfo&, VkPipeline& p) {
    p = handle<VkPipeline>(++next_handle); return fail == "pipeline" ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
}
void vkDestroyShaderModule(VkDevice, VkShaderModule, const VkAllocationCallbacks*) {}
VkResult vkCreateSampler(VkDevice, const VkSamplerCreateInfo* i, const VkAllocationCallbacks*, VkSampler* p) {
    assert(i->magFilter == VK_FILTER_LINEAR && i->addressModeU == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    assert(fail != "set" && fail != "layout"); *p = handle<VkSampler>(++next_handle); return fail == "sampler" ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
}
void vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) { events.push_back("bind"); }
VkImageView bound[2]{};
void VKAPI_CALL push_set(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t count, const VkWriteDescriptorSet* w) {
    assert(count == 2);
    for (uint32_t i = 0; i < 2; i++) { assert(w[i].dstBinding == i && w[i].pImageInfo->imageView); bound[i] = w[i].pImageInfo->imageView; }
    assert(w[0].pImageInfo->sampler);
}
PFN_vkCmdPushDescriptorSetKHR vkCmdPushDescriptorSetKHR = push_set;
void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t, uint32_t bytes, const void* p) {
    assert(bytes == sizeof(Push)); memcpy(&push, p, sizeof push);
}
void vkCmdDispatch(VkCommandBuffer, uint32_t x, uint32_t y, uint32_t z) {
    ++dispatches; assert(z == 1);
    assert(x == ((uint32_t)push.size[0] + 7) / 8 && y == ((uint32_t)push.size[1] + 7) / 8);
    assert(bound[0] == handle<VkImageView>(31) && bound[1] == handle<VkImageView>(32));
    char e[96]; snprintf(e, sizeof e, "dispatch %dx%d", push.size[0], push.size[1]);
    events.push_back(e);
}
void descriptors_disturbed() { ++disturbed; }
template <class... T> void logf(const char* f, T...) { ++logs; logged.push_back(f); }
unsigned count_logged(const char* part) {
    return (unsigned)std::count_if(logged.begin(), logged.end(), [&](const std::string& s) { return s.find(part) != std::string::npos; });
}
// (vk_gprof.h's span, as RX_VK_PASS_TIMING opens and closes it: here each one is an event with its label)
struct GprofSpan {
    GprofSpan(VkCommandBuffer, const char* label) { events.push_back(std::string("span ") + label); }
    ~GprofSpan() { events.push_back("end"); }
};
/* PRODUCTION */
float f(uint32_t u) { float v; memcpy(&v, &u, 4); return v; }
int keys_case() {
    const uint64_t yes[] = {0x6676619641320ba7ull, 0xf10782f9e58b6a7cull, 0x72ba090c70fe2614ull, 0x0775215f8da720e6ull};
    // (one bit off each, the gameplay networks, and nothing)
    const uint64_t no[] = {0x6676619641320ba6ull, 0xf10782f9e58b6a7dull, 0x72ba090c70fe2615ull, 0x0775215f8da720e7ull,
                           0x72ba090c70fe2604ull, 0xfd029a317a9a4b94ull, 0x9dc98871eb7fc101ull, 0};
    for (uint64_t k : yes)
        if (!fixed_share_network(k)) { printf("RED: %016llx (a fixed share's network) not taken\n", (unsigned long long)k); return 7; }
    for (uint64_t k : no)
        if (fixed_share_network(k)) { printf("RED: %016llx taken as a fixed share's network\n", (unsigned long long)k); return 7; }
    puts("PASS: the four keys and nothing near them");
    return 0;
}
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string arg = argv[1];
    if (arg == "keys") return keys_case();
    Texture in, out;
    out.width = 1280, out.height = 720;
    auto run = [&] { return fixed_share_upscale(nullptr, handle<VkImageView>(31), handle<VkImageView>(32), &in, &out); };
    if (arg == "set" || arg == "layout" || arg == "sampler" || arg == "pipeline") {
        fail = arg;
        if (run() || run() || dispatches) { puts("RED: dispatched with an object that was not made"); return 7; }
        puts("PASS: a failed creation: the plain stretch draws it");
        return 0;
    }
    if (arg == "off") {
        if (run() || dispatches) { puts("RED: drawn with RX_VK_FIXED_SHARE_EASU=0"); return 7; }
        puts("PASS: switched off: the plain stretch draws it");
        return 0;
    }
    if (!run()) { puts("RED: the fixed shares' upscale did not draw"); return 7; }
    const std::vector<std::string> want = {"bind", "span fixed shares' upscale: FSR 1 EASU", "dispatch 1280x720", "end"};
    if (events != want) {
        printf("RED: recorded");
        for (auto& e : events) printf(" [%s]", e.c_str());
        puts("");
        return 7;
    }
    assert(disturbed == 1);
    // (EASU's constants at 2x: ffxFsrPopulateEasuConstants)
    assert(f(push.con[0]) == 0.5f && f(push.con[1]) == 0.5f && f(push.con[2]) == -0.25f && f(push.con[3]) == -0.25f);
    assert(f(push.con[4]) == 1.0f / 640 && f(push.con[7]) == -1.0f / 360 && f(push.con[13]) == 4.0f / 360 && push.con[14] == 0);
    // (33%: 683x384 -> 2048x1152 is 3x a side, beyond FSR 1's 2x: left to the plain stretch, said once)
    in.width = 683, in.height = 384, out.width = 2048, out.height = 1152;
    const unsigned before = dispatches;
    if (run() || run() || dispatches != before || count_logged("FSR 1's 2x") != 1) { puts("RED: 3x not left to the stretch"); return 7; }
    in.width = 640, in.height = 360, out.width = 1280, out.height = 720;
    assert(run());
    out.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    const unsigned packed_only = dispatches;
    assert(!run() && dispatches == packed_only);   // (only the packed output these networks write)
    puts("PASS: one EASU dispatch up to 2x");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cxx', default='g++')
    parser.add_argument('--headers', required=True)
    parser.add_argument('--source-root', type=Path, default=ROOT)
    args = parser.parse_args()
    draw = (args.source_root / 'gpu/vk/vk_draw.cpp').read_text(encoding='utf-8')
    signature = 'static bool fixed_share_upscale(VkCommandBuffer cmd, VkImageView input_view, VkImageView output_view, const Texture* in,'
    if signature not in draw or not (args.source_root / 'gpu/vk/shaders/fixed_share_upscale_comp_spv.h').is_file():
        raise SystemExit('RED: vk_draw.cpp has no fixed_share_upscale (the fixed shares get the plain stretch)')
    keys = block(draw, 'bool fixed_share_network(uint64_t key)')
    fixture = FIXTURE.replace('/* PRODUCTION */', 'static ' + keys + '\n' + block(draw, signature))
    with tempfile.TemporaryDirectory(prefix='fixed-share-upscale-') as folder:
        cpp, exe = Path(folder) / 'test.cpp', Path(folder) / 'test.exe'
        cpp.write_text(fixture, encoding='utf-8')
        subprocess.run([args.cxx, '-std=c++20', '-O1', '-I' + str(args.source_root), '-I' + args.headers, str(cpp), '-o', str(exe)],
                       check=True)
        for easu, case in ((None, 'on'), ('1', 'on'), ('0', 'off')):
            env = {k: v for k, v in os.environ.items() if k != 'RX_VK_FIXED_SHARE_EASU'}
            if easu is not None:
                env['RX_VK_FIXED_SHARE_EASU'] = easu
            subprocess.run([str(exe), case], env=env, check=True)
        for case in ('set', 'layout', 'sampler', 'pipeline', 'keys'):
            subprocess.run([str(exe), case], check=True)
    print("fixed shares' upscale: the dispatch, its limits and its switch pass")


if __name__ == '__main__':
    main()
