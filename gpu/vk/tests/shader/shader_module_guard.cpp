// A fault inside vkCreateShaderModule leaves that program out on Windows (vk_draw.cpp guarded_shader_module, cut): a stand-in
// driver raises an access violation after writing a handle (igvk64's read of 0x170); the guard returns -77 and no module.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "std_all.h"
struct Dev { uintptr_t device; } dev{0x1234};
using VkResult = int;
using VkShaderModule = uintptr_t;
constexpr VkResult VK_SUCCESS = 0;
constexpr uintptr_t VK_NULL_HANDLE = 0;
struct VkShaderModuleCreateInfo { int sType; const void* pNext; unsigned flags; size_t codeSize; const uint32_t* pCode; };
int mode = 0, calls = 0, logged = 0, faults_noted = 0;
void logf(const char*, ...) { ++logged; }
void note_driver_fault() { ++faults_noted; }
#define REQ(c) do { if (!(c)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #c); std::exit(7); } } while (0)
VkResult vkCreateShaderModule(uintptr_t device, const VkShaderModuleCreateInfo* ci, const void* allocator, VkShaderModule* m) {
    REQ(device == dev.device && ci && ci->codeSize == 16 && allocator == nullptr && m);
    ++calls;
    if (mode == 1) { *m = 0x170; RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr); }
    *m = 0xcafe;
    return VK_SUCCESS;
}
#include "cut/guarded_shader_module.inc"

int main() {   // (mode 0: the driver makes the module; 1: it faults after writing a handle: -77 and no module)
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    for (int m : {0, 1}) {
        mode = m, calls = logged = faults_noted = 0;
        VkShaderModuleCreateInfo ci{};
        ci.codeSize = 16;
        VkShaderModule out = 0;
        const VkResult r = guarded_shader_module(&ci, &out);
        REQ(calls == 1);
        if (m == 0) REQ(r == VK_SUCCESS && out == 0xcafe && logged == 0 && faults_noted == 0);
        if (m == 1) REQ(r == -77 && out == 0 && logged == 1 && faults_noted == 1);
    }
    return 0;
}
