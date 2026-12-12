// vk_texture.cpp upload_all_zero reads only the guest memfd's pages that hold data: a read of a hole gives it a page (the
// 288 MB shadow map became guest memory at each Hyrule Field load). Over a real memfd window, a process a case: all holes,
// a page of zeros, data, a tail byte, a pointer outside the window, no memfd, a failing extent search.
#include "self_run.h"
#include "std_all.h"
#include <utility>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "guest_holes.h"
#include "cxx_escape.h"   /* (the check's helper threads: fork_join) */
/* (the renderer around upload_all_zero, stood in for) */
typedef uint32_t VkFlags;
enum VkImageType { VK_IMAGE_TYPE_2D = 1, VK_IMAGE_TYPE_3D = 2 };
enum VkFormat { VK_FORMAT_D16_UNORM = 124 };
enum VkImageLayout { VK_IMAGE_LAYOUT_GENERAL = 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL = 7 };
enum : VkFlags { VK_IMAGE_ASPECT_COLOR_BIT = 1, VK_IMAGE_ASPECT_DEPTH_BIT = 2, VK_IMAGE_ASPECT_STENCIL_BIT = 4 };
#define VK_REMAINING_MIP_LEVELS (~0U)
#define VK_REMAINING_ARRAY_LAYERS (~0U)
typedef struct VkImage_T* VkImage;
typedef struct VkCommandBuffer_T* VkCommandBuffer;
struct VkImageSubresourceRange { VkFlags aspectMask; uint32_t baseMipLevel, levelCount, baseArrayLayer, layerCount; };
struct VkClearDepthStencilValue { float depth; uint32_t stencil; };
union VkClearColorValue { float float32[4]; int32_t int32[4]; uint32_t uint32[4]; };
static int clears;
static void vkCmdClearDepthStencilImage(VkCommandBuffer, VkImage, VkImageLayout, const VkClearDepthStencilValue*, uint32_t,
                                        const VkImageSubresourceRange*) { clears++; }
static void vkCmdClearColorImage(VkCommandBuffer, VkImage, VkImageLayout, const VkClearColorValue*, uint32_t,
                                 const VkImageSubresourceRange*) { clears++; }
struct Texture {
    bool astc = false, bc = false, sparse = false;
    VkImage image = (VkImage)0x10;
    VkImageType type = VK_IMAGE_TYPE_2D;
    VkFormat format = VK_FORMAT_D16_UNORM;
    VkFlags aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    uint64_t gpu = 0;
    uint32_t width = 4096, height = 8192, nvn_format = 0x37;
};
using Ranges = std::vector<std::pair<uint64_t, uint64_t>>;
static bool is_bc(VkFormat) { return false; }
static bool is_astc(VkFormat) { return false; }
static bool memory_has_shadow(uint64_t, uint64_t) { return false; }
static void texture_resident_flush(Texture*) {}
static void helper_thread_start() {}   /* (a helper's start: on Linux, its thread's own nice value) */
static VkCommandBuffer upload_cmd() { return nullptr; }
struct Texture;
struct UploadLayoutGuard {   /* (vk_texture.cpp: the clear's layout around it, no layouts here) */
    UploadLayoutGuard(VkCommandBuffer, Texture*, VkImageLayout, bool) {}
};
static void checkpoint_mark(VkCommandBuffer, uint64_t, char) {}
static void logf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vprintf(fmt, ap);
    va_end(ap);
    std::printf("\n");
}
/* (the guest window: a memfd mapped shared, as host/hos_main.c has it; gpu addresses are offsets into it) */
static uint8_t* window;
static uint8_t* elsewhere;   /* (the same memfd mapped a second time: a pointer outside the window) */
static uint64_t window_size;
static int lookup_fd = -1;   /* (what hos_posix_guest_memfd gives) */
struct Host {
    uint8_t* (*guest_base)(void);
    uint64_t (*guest_size)(void);
    uint8_t* (*gpu_ptr)(uint64_t gpu, uint64_t* avail);
};
static uint8_t* host_base() { return window; }
static uint64_t host_size() { return window_size; }
static uint8_t* host_gpu_ptr(uint64_t gpu, uint64_t* avail) {
    *avail = window_size - gpu;
    return (elsewhere ? elsewhere : window) + gpu;
}
static Host host_v{host_base, host_size, host_gpu_ptr};
static Host* host = &host_v;
extern "C" __attribute__((visibility("default"))) int hos_posix_guest_memfd(void) { return lookup_fd; }

#include "cut/upload_all_zero.inc"

static uint64_t backed(int fd) {
    struct stat s{};
    fstat(fd, &s);
    return (uint64_t)s.st_blocks * 512;
}
#define NEED(x) do { if (!(x)) { std::printf("FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
static int run_case(const char* name) {
    const std::string mode = name;
    /* (tail: 840 pages, divided by any thread count from 2 to 8, times 10, and a byte: share a whole number of pages, one over) */
    const uint64_t MB = 1ull << 20, total = mode == "tail" ? 840 * 4096 * 10 + 1 : 64 * MB, at = 128 * MB;
    window_size = 512 * MB;
    const int fd = (int)syscall(SYS_memfd_create, "upload-all-zero-test", 1u /* MFD_CLOEXEC */);
    NEED(fd >= 0 && ftruncate(fd, (off_t)window_size) == 0);
    void* w = mmap(nullptr, window_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_NORESERVE, fd, 0);
    NEED(w != MAP_FAILED);
    window = (uint8_t*)w;
    lookup_fd = fd;
    if (mode == "outside") {
        void* e = mmap(nullptr, window_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_NORESERVE, fd, 0);
        NEED(e != MAP_FAILED);
        elsewhere = (uint8_t*)e;
    }
    int pipefd[2] = {-1, -1};
    if (mode == "nofd") lookup_fd = -1;
    if (mode == "pipe") {
        NEED(pipe(pipefd) == 0);
        lookup_fd = pipefd[0];
    }
    if (mode != "allholes") std::memset(window + at + 8 * MB, 0, 4096);   /* (a page that holds data, all zero) */
    if (mode == "data") window[at + 48 * MB + 123] = 1;
    if (mode == "tail") window[at + total - 1] = 1;
    Texture tex;
    tex.gpu = at;
    const uint64_t before = backed(fd);
    bool checked = false;   /* (whether it looked at the storage at all: always here, a live 32 MB and more) */
    const bool zero = upload_all_zero(tex, total, nullptr, false, checked);
    const uint64_t after = backed(fd);
    NEED(checked);
    std::printf("%s: %s, the memfd %llu KB backed before the check and %llu KB after\n", mode.c_str(),
                zero ? "all zero" : "not all zero", (unsigned long long)(before >> 10), (unsigned long long)(after >> 10));
    if (mode == "allholes" || mode == "holes" || mode == "data" || mode == "tail") {
        NEED(zero == (mode != "data" && mode != "tail") && clears == (zero ? 1 : 0));
        NEED(after == before);   /* (no hole read: the bug was every page of the storage backed here) */
    } else {
        NEED(zero && clears == 1);
        NEED(after >= before + total / 2);   /* (read whole: its holes given pages, as before) */
    }
    std::printf("PASS: %s\n", mode.c_str());
    return 0;
}

TEST_CASE("only the memfd's pages that hold data are read") {
    for (const char* mode : {"allholes", "holes", "data", "tail", "outside", "nofd", "pipe"}) {
        CAPTURE(mode);
        const SelfRun r = run_self(mode);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(run_case)
