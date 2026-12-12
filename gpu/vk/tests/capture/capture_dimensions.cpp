// The screenshot capture's sizes (vk_replay.cpp's capture globals and setup, its gate and the present's tail, cut), each
// from RX_VK_SHOT_W/_H in a process of its own: a valid size made, an invalid one (past the device's limit, not a
// number, overflowing) refused before any allocation and said once, the window's present kept. And its PNG writer.
#define _CRT_SECURE_NO_WARNINGS
#include "self_run.h"
#include <vulkan/vulkan.h>
#include "std_all.h"
#include <array>
#include <cerrno>
#include <exception>
#include <filesystem>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
using VmaAllocation = void*;
struct { VkExtent2D swap_extent{1720,720}; VkPhysicalDeviceProperties props{}; VkDevice device{}; bool offscreen=false; } dev;
static unsigned calls=0, capture_entries=0, presented=0, errors=0;
static uintptr_t serial=0;
static uint64_t expected_bytes=0;
void logf(const char*, ...) { errors++; }
// (vk_ui.cpp's: headless, the UI is told the shots' size; nothing to lay out here)
void ui_shot_size(uint32_t, uint32_t) {}
void require(bool ok,const char* why) { if(!ok) { std::fprintf(stderr,"FAIL: %s\n",why); std::exit(1); } }
bool create_image(const VkImageCreateInfo& ci,VkImage& image,VmaAllocation& allocation) {
    calls++;
    if(!ci.extent.width || !ci.extent.height || ci.extent.width>dev.props.limits.maxImageDimension2D ||
       ci.extent.height>dev.props.limits.maxImageDimension2D) return false;
    image=reinterpret_cast<VkImage>(++serial); allocation=reinterpret_cast<void*>(serial); return true;
}
bool create_buffer(uint64_t size,VkBufferUsageFlags,bool,VkBuffer& buffer,VmaAllocation& allocation,void** map) {
    calls++; require(size!=0 && size==expected_bytes,"readback byte count must match the validated request");
    buffer=reinterpret_cast<VkBuffer>(++serial); allocation=reinterpret_cast<void*>(serial); *map=allocation; return true;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice,const VkImageViewCreateInfo* ci,const VkAllocationCallbacks*,VkImageView* view) {
    calls++; require(ci->image!=VK_NULL_HANDLE,"view without image"); *view=reinterpret_cast<VkImageView>(++serial); return VK_SUCCESS;
}
void destroy_image(VkImage,VmaAllocation) {}
void destroy_buffer(VkBuffer,VmaAllocation) {}
VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice,VkImageView,const VkAllocationCallbacks*) {}
#include "cut/capture_dims_setup.inc"
struct OutputTrialSource { uint64_t generation{}; };
enum class OutputPath { Unavailable };
static OutputTrialSource trial;
static std::atomic<uint64_t> output_kept_generation;
static bool framegen_on() { return false; }
static void make_output_trial_frame(OutputTrialSource, uint64_t, OutputPath) {}
void present_image_with_trial(VkImage,uint32_t,uint32_t,const int*,VkImageView,bool,bool,OutputTrialSource) { presented++; }
void tick() {
    VkImage src=reinterpret_cast<VkImage>(uintptr_t(0xff)); const char* shots="test";
    uint32_t sw=1720,sh=720; const int* crop=nullptr; VkImageView direct_view{}; bool interpolated=false;
    [[maybe_unused]] bool source_srgb=false, direct_scale=false;
    #include "cut/capture_dims_gate.inc"
 { capture_entries++; }
    #include "cut/capture_present_tail.inc"
}
#include "cut/capture_png.inc"
static int run_case(const char* name) {
    // ("limit:valid:headless", or "png:<path>")
    std::vector<std::string> argv(1);
    for (std::string rest = name;;) {
        const size_t at = rest.find(':');
        argv.push_back(rest.substr(0, at));
        if (at == std::string::npos) break;
        rest = rest.substr(at + 1);
    }
    if (argv[1] == "png") argv[2] = std::string(name).substr(4);
    if(argv[1]=="png") {
        std::vector<uint8_t> rgba(257*251*4,19);
        for(size_t i=0;i<257*251;i++) { rgba[i*4]=17; rgba[i*4+1]=73; rgba[i*4+2]=211; }
        write_png(argv[2].c_str(),rgba.data(),257,251); return 0;
    }
    dev.props.limits.maxImageDimension2D=(uint32_t)std::strtoull(argv[1].c_str(),nullptr,10);
    dev.swap_extent.width=std::min(1720u,dev.props.limits.maxImageDimension2D);
    dev.swap_extent.height=std::min(720u,dev.props.limits.maxImageDimension2D);
    const bool valid=std::atoi(argv[2].c_str())!=0; dev.offscreen=std::atoi(argv[3].c_str())!=0;
    if(valid) expected_bytes=(uint64_t)kShotW*kShotH*4;
    tick(); tick();
    require(capture_entries==(valid?2u:0u),"invalid dimensions reached the capture producer");
    require(valid?calls==5:calls==0,"dimension rejection must precede every Vulkan allocation");
    require(errors==(valid?0u:1u),"invalid capture must be reported exactly once");
    require(presented==(dev.offscreen?0u:2u),"capture rejection must preserve window/headless presentation policy");
    return 0;
}

// ---- the parent: each size a process of its own (kShotW and kShotH are read once, from RX_VK_SHOT_W and _H)
static uint32_t be32(const std::string& d, size_t at) {
    return uint32_t(uint8_t(d[at])) << 24 | uint32_t(uint8_t(d[at + 1])) << 16 | uint32_t(uint8_t(d[at + 2])) << 8 | uint8_t(d[at + 3]);
}
static uint32_t crc(const std::string& d) {   // (PNG's CRC-32, of its own here)
    uint32_t c = 0xffffffffu;
    for (unsigned char b : d) {
        c ^= b;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
    return c ^ 0xffffffffu;
}

TEST_CASE("capture sizes: valid ones made, the rest refused before any allocation, said once") {
    struct Case { const char *w, *h; const char* limit; bool valid; };
    const Case cases[] = {
        {nullptr, nullptr, "16384", true}, {"3440", "1440", "16384", true}, {"5120", "1440", "16384", true},
        {"1439", "701", "16384", true}, {"1", "1", "16384", true}, {"16384", "1440", "16384", true},
        {"256", "256", "256", true}, {"257", "256", "256", false}, {"16385", "1440", "16384", false},
        {"0", "720", "16384", false}, {"abc", "720", "16384", false}, {"", "720", "16384", false},
        {"3440tail", "1440", "16384", false}, {" 3440", "1440", "16384", false}, {"+3440", "1440", "16384", false},
        {"-1", "-1", "4294967295", false}, {"4294967296", "1", "4294967295", false},
        {"999999999999999999999999999999", "1", "4294967295", false},
        {"1", "4294967295", "4294967295", false}, {"32768", "32768", "32768", false},
        {"715700000", "1", "4294967295", true}, {"715800000", "1", "4294967295", false},
        {"2863303432", "2147489722", "4294967295", false}, {"0003440", "1440", "16384", true},
    };
    for (const Case& c : cases)
        for (const char* headless : {"0", "1"}) {
            CAPTURE((c.w ? c.w : "(unset)"));
            CAPTURE((c.h ? c.h : "(unset)"));
            CAPTURE(headless);
            ScopedEnv w("RX_VK_SHOT_W", c.w), h("RX_VK_SHOT_H", c.h);
            const SelfRun r = run_self(std::string(c.limit) + ":" + (c.valid ? "1" : "0") + ":" + headless);
            CAPTURE(r.out);
            CHECK(r.status == 0);
        }
}

TEST_CASE("a capture's PNG: chunks with their CRCs, the header, stored deflate blocks of the pixels") {
    TempDir dir;
    const std::string path = dir / "normal.png";
    REQUIRE(run_self("png:" + path).status == 0);
    const std::string data = read_file(path);
    REQUIRE(data.size() > 8);
    CHECK(data.substr(0, 8) == std::string("\x89PNG\r\n\x1a\n", 8));
    std::string payload;
    bool header = false;
    for (size_t at = 8; at + 12 <= data.size();) {
        const uint32_t size = be32(data, at);
        REQUIRE(at + 12 + size <= data.size());
        const std::string kind = data.substr(at + 4, 4), body = data.substr(at + 8, size);
        CAPTURE(kind);
        CHECK(crc(kind + body) == be32(data, at + 8 + size));
        if (kind == "IHDR") {
            header = true;
            REQUIRE(size == 13u);
            CHECK(be32(body, 0) == 257u);
            CHECK(be32(body, 4) == 251u);
            CHECK(body.substr(8) == std::string("\x08\x02\x00\x00\x00", 5));
        }
        if (kind == "IDAT") payload += body;
        at += size + 12;
    }
    CHECK(header);
    // (zlib's stored blocks: a 2-byte header, then [final bit, length, its complement, bytes] each, then Adler-32)
    std::string raw;
    size_t at = 2, blocks = 0;
    REQUIRE(payload.size() > 6);
    for (bool last = false; !last && at + 5 <= payload.size(); blocks++) {
        last = payload[at] & 1;
        CHECK((uint8_t(payload[at]) >> 1) == 0);   // (stored, not compressed)
        const uint32_t len = uint8_t(payload[at + 1]) | uint8_t(payload[at + 2]) << 8;
        const uint32_t nlen = uint8_t(payload[at + 3]) | uint8_t(payload[at + 4]) << 8;
        CHECK((len ^ 0xffffu) == nlen);
        raw += payload.substr(at + 5, len);
        at += 5 + len;
    }
    std::string want;
    for (int y = 0; y < 251; y++) {
        want += '\0';
        for (int x = 0; x < 257; x++) want += std::string("\x11\x49\xd3", 3);
    }
    CHECK(blocks > 0u);
    CHECK(raw == want);
    CHECK(payload.size() == 2 + raw.size() + 5 * ((raw.size() + 65534) / 65535) + 4);
    CHECK(at + 4 == payload.size());
}
LS_SELF_MAIN(run_case)
