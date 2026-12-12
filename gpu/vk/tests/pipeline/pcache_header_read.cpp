// vk_draw.cpp pcache_file_read (cut): a pipeline cache of this device and driver is read byte for byte; one of another (or a
// truncated or short file) is dropped by its 32-byte header, before the rest of the file is read.
#include "check.h"
#include <cstring>
#include <vulkan/vulkan_core.h>
#ifndef _WIN32
#define _fseeki64 fseeko
#define _ftelli64 ftello
#endif
struct { VkPhysicalDeviceProperties props; } dev;
static size_t bytes_read;
#ifdef _WIN32
#include <windows.h>
static BOOL counted_read(HANDLE h, void* p, DWORD n, DWORD* got, OVERLAPPED* o) {
    BOOL result = ReadFile(h, p, n, got, o);
    if (result) bytes_read += *got;
    return result;
}
#define ReadFile counted_read
#else
#include <unistd.h>
static ssize_t counted_read(int fd, void* p, size_t n, off_t offset) {
    ssize_t result = pread(fd, p, n, offset);
    if (result > 0) bytes_read += (size_t)result;
    return result;
}
#define pread counted_read
#endif
#include "gpu/vk/pipeline_cache_file.h"
using mkwvk::PipelineCacheFile;
#include "cut/pcache_file_read.inc"

static std::vector<uint8_t> cache(uint32_t vendor, uint32_t device, uint8_t uuid0, size_t body, uint32_t head_size = 32) {
    std::vector<uint8_t> d(32 + body);
    const uint32_t version = VK_PIPELINE_CACHE_HEADER_VERSION_ONE;
    std::memcpy(d.data(), &head_size, 4), std::memcpy(d.data() + 4, &version, 4);
    std::memcpy(d.data() + 8, &vendor, 4), std::memcpy(d.data() + 12, &device, 4);
    std::memcpy(d.data() + 16, dev.props.pipelineCacheUUID, VK_UUID_SIZE);
    d[16] = uuid0;
    for (size_t i = 32; i < d.size(); i++) d[i] = (uint8_t)(i * 37);
    return d;
}

TEST_CASE("a cache is read whole, or dropped by its header") {
    TempDir dir;
    const std::string path = dir / "cache.bin";
    auto roundtrip = [&](const std::vector<uint8_t>& d) {
        write_file(path, d.data(), d.size());
        bytes_read = 0;
        auto mapped = pcache_file_read(path);
        return mapped.empty() ? std::vector<uint8_t>{} : std::vector<uint8_t>(mapped.data(), mapped.data() + mapped.size());
    };
    dev.props.vendorID = 0x10de, dev.props.deviceID = 0x1c8d;
    for (uint32_t i = 0; i < VK_UUID_SIZE; i++) dev.props.pipelineCacheUUID[i] = (uint8_t)(0xa0 + i);
    const uint8_t u0 = dev.props.pipelineCacheUUID[0];
    const size_t big = 1 << 20;
    const std::vector<uint8_t> good = cache(0x10de, 0x1c8d, u0, big);
    CHECK(roundtrip(good) == good);
    for (const auto& other : {cache(0x1002, 0x1c8d, u0, big), cache(0x10de, 0x1c8e, u0, big), cache(0x10de, 0x1c8d, (uint8_t)(u0 + 1), big),
                              cache(0x10de, 0x1c8d, u0, big, 16)})
        CHECK((roundtrip(other).empty() && bytes_read == 32));
    CHECK(roundtrip(cache(0x10de, 0x1c8d, u0, 64, 32 + 65)).empty());
    CHECK(roundtrip(cache(0x10de, 0x1c8d, u0, 0)).empty());
    CHECK(roundtrip(std::vector<uint8_t>(good.begin(), good.begin() + 20)).empty());
    CHECK(roundtrip({}).empty());
    CHECK(pcache_file_read(path + ".missing").empty());
}
