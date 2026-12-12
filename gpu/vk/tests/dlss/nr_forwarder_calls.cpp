// DLSS 5's forwarder (gpu/vk/dlss_nr_forwarder.c), built as the builder builds it (-O2, a library of its own, named for
// the model's check): each of its four calls reaches a stand-in model with every argument, its result comes back, and the
// model sees a caller inside a module whose name holds "nvngx.dll". A call compiled as a tail jump fails here.
#include "check.h"
#include "std_all.h"
#include <cwchar>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define CALL __cdecl
#else
#include <dlfcn.h>
#define CALL
#endif
/// The module the return address is in: the model's question about its caller
std::string caller_module(void* at) {
#ifdef _WIN32
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)at, &m))
        return "";
    char path[4096];
    const DWORD n = GetModuleFileNameA(m, path, sizeof path);
    return std::string(path, n);
#else
    Dl_info info{};
    return dladdr(at, &info) && info.dli_fname ? info.dli_fname : "";
#endif
}
int seen = 0;
std::string last_caller;
#define SEEN() (++seen, last_caller = caller_module(__builtin_return_address(0)))
extern "C" {
__attribute__((noinline)) int CALL model_init(unsigned long long app, const wchar_t* data, void* instance, void* physical,
                                               void* device, const void* info, int sdk) {
    SEEN();
    CHECK((app == 0x1234567890ull && data && !std::wcscmp(data, L"C:\\data") && instance == (void*)0x11 &&
          physical == (void*)0x22 && device == (void*)0x33 && info == (void*)0x44 && sdk == 0x15));
    return 0x101;
}
__attribute__((noinline)) int CALL model_create(void* command, int feature, void* params, void** handle) {
    SEEN();
    CHECK((command == (void*)0x55 && feature == 18 && params == (void*)0x66 && handle));
    *handle = (void*)0x77;
    return 0x102;
}
__attribute__((noinline)) int CALL model_evaluate(void* command, void* handle, void* params, void* callback) {
    SEEN();
    CHECK((command == (void*)0x55 && handle == (void*)0x77 && params == (void*)0x66 && callback == nullptr));
    return 0x103;
}
__attribute__((noinline)) int CALL model_release(void* handle) {
    SEEN();
    CHECK((handle == (void*)0x77));
    return 0x104;
}
}
using Init = int(CALL*)(void*, unsigned long long, const wchar_t*, void*, void*, void*, const void*, int);
using Create = int(CALL*)(void*, void*, int, void*, void**);
using Evaluate = int(CALL*)(void*, void*, void*, void*, void*);
using Release = int(CALL*)(void*, void*);
TEST_CASE("the forwarder's four calls reach the model from a module named for its check") {
    const char* argv[] = {nullptr, NR_FORWARDER};
#ifdef _WIN32
    HMODULE lib = LoadLibraryA(argv[1]);
    const auto get = [&](const char* n) { return (void*)GetProcAddress(lib, n); };
#else
    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    const auto get = [&](const char* n) { return dlsym(lib, n); };
#endif
    REQUIRE((lib));
    const auto init = (Init)get("longshot_nr_init");
    const auto create = (Create)get("longshot_nr_create");
    const auto evaluate = (Evaluate)get("longshot_nr_evaluate");
    const auto release = (Release)get("longshot_nr_release");
    REQUIRE((init && create && evaluate && release));
    const auto from_forwarder = [] { return last_caller.find("nvngx.dll") != std::string::npos; };
    CHECK((init((void*)model_init, 0x1234567890ull, L"C:\\data", (void*)0x11, (void*)0x22, (void*)0x33, (void*)0x44, 0x15) == 0x101));
    CHECK((seen == 1 && from_forwarder()));
    void* handle = nullptr;
    CHECK((create((void*)model_create, (void*)0x55, 18, (void*)0x66, &handle) == 0x102 && handle == (void*)0x77));
    CHECK((seen == 2 && from_forwarder()));
    CHECK((evaluate((void*)model_evaluate, (void*)0x55, handle, (void*)0x66, nullptr) == 0x103));
    CHECK((seen == 3 && from_forwarder()));
    CHECK((release((void*)model_release, handle) == 0x104));
    CHECK((seen == 4 && from_forwarder()));
    // (and a call straight from here is not from the forwarder: the check above can fail)
    model_release(handle);
    CHECK((!from_forwarder()));
}
