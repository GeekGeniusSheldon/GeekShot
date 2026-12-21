// Texel buffer views (vk_texture.cpp texel_buffer_view and its registry, vk_memory.cpp's import destruction and
// reapers: cut) with real binding resolution: a view per format, offset and range of its import buffer, released before
// the buffer is destroyed (retired, evicted, dropped), failures (driver, allocation) retried a frame later.
#define VK_NO_PROTOTYPES
#include "gpu/vk/vk_loader.h"   // (select the platform before vulkan.h declares its function types)
#include "gpu/vk/texel_codec.h"   // (a cut of the renderer uses it)
#include "gpu/vk/null_dummies.h"
#include "gpu/vk/span_segments.h"
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include <new>
#include <tuple>
#undef assert
#define assert(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
namespace mkwvk {}   // (span_model.h no longer opens it)
namespace fixture {
using namespace mkwvk;
std::atomic<int> fail_after{-1};
template<class T> struct FaultAllocator : std::allocator<T> {
    using value_type = T;
    FaultAllocator() = default;
    template<class U> FaultAllocator(const FaultAllocator<U>&) {}
    template<class U> struct rebind { using other = FaultAllocator<U>; };
    T* allocate(size_t n) {
        const int left = fail_after.load();
        if (left == 0) { fail_after = -1; throw std::bad_alloc(); }
        if (left > 0) fail_after--;
        return std::allocator<T>{}.allocate(n);
    }
};
template<class K, class V> using FaultMap = std::map<K, V, std::less<K>, FaultAllocator<std::pair<const K, V>>>;
template<class T> T handle(uintptr_t n) { return reinterpret_cast<T>(n); }
struct nvn_tex { uint64_t gpu = 0x1000; struct { uint32_t width = 16; int format = 42; } d; };
struct nvn_view { int format = 42; };
struct BufferRef {
    VkBuffer buffer{}; uint64_t offset = 0, size = 64; VkDeviceAddress address = 0;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
struct { VkDevice device{}; VkPhysicalDeviceProperties props{}; bool null_descriptor = false; } dev;
uint64_t frame_no = 1, mem_rec_value = 1, mem_completed = 0, mapping = 0x1000, mirror_epoch = 7;
bool mapped = true;
bool identity = false;   // (TexelDesc cases: a guest address is its own; the original cases map every one to `mapping`)
bool strict = false;     // (TexelDesc cases: a range lies in one pool or in none)
std::atomic<unsigned> lookups{0};
unsigned creates = 0, destroyed_views = 0, destroyed_buffers = 0, writes = 0;
uint64_t written_gpu = 0, written_size = 0;
VkResult create_result = VK_SUCCESS;
bool fail_view_commit = false;
std::map<VkBufferView, VkBufferViewCreateInfo> live;
std::mutex driver_mu;
std::vector<char> destruction_order;
struct Pool {
    uint64_t lo = 0, hi = 0, last_value = 0, retired_value = 0;
    VkBuffer buffer{}; VkDeviceMemory memory{}; std::vector<VkDeviceMemory> pieces;
    VkDeviceAddress address = 0;
    uint64_t direct_write_value = 0;
    uint64_t direct_write_epoch = 0;
};
Pool first_pool{0x1000, 0x2000, 0, 0, handle<VkBuffer>(1), {}, {}, 0x100000};
Pool second_pool{0x2000, 0x3000, 0, 0, handle<VkBuffer>(2), {}, {}, 0x200000};
std::vector<Pool> seg_pools;   // (TexelDesc: a segmented domain's segments, or one large pool)
std::mutex pools_mu;
enum TailMiss { TAIL_POOL };
[[maybe_unused]] void memory_tail_in_place(TailMiss, uint64_t, uint64_t) {}   // (async DLSS: no frame's tail is recorded here)
void note_in_place_read(bool = false) {}   // (the readback's part wait: gpu/vk/tests/readback/readback_part.cpp)
Pool* pool_of(uint64_t guest, uint64_t size) {
    lookups++;
    if (strict) {
        for (Pool& p : seg_pools)
            if (guest >= p.lo && guest + size <= p.hi) return &p;
        return nullptr;
    }
    return guest < second_pool.lo ? &first_pool : &second_pool;
}
struct Host {
    const uint8_t* gpu_ptr(uint64_t, uint64_t* avail) {
        static uint8_t bytes[16]{};
        *avail = mapped ? (64ull << 20) : 0;
        return mapped ? bytes : nullptr;
    }
    uint64_t gpu_guest(uint64_t gpu) { return identity ? gpu : mapping; }
} host_value;
Host* host = &host_value;
int view_nvn_format(const nvn_tex* t, const nvn_view* v) { return v ? v->format : t->d.format; }
struct Format { VkFormat format; };
// (the NVN format stand-ins: 42 and 43 as before; any other is a VkFormat's own number, its bytes per texel here)
const std::map<int, int> kBpb = {
    {VK_FORMAT_R32G32B32_SFLOAT, 12}, {VK_FORMAT_R8G8B8_UNORM, 3}, {VK_FORMAT_R8G8B8_SNORM, 3}, {VK_FORMAT_R8G8B8_UINT, 3},
    {VK_FORMAT_R8G8B8_SINT, 3}, {VK_FORMAT_R5G6B5_UNORM_PACK16, 2}, {VK_FORMAT_B5G6R5_UNORM_PACK16, 2},
    {VK_FORMAT_A1R5G5B5_UNORM_PACK16, 2}, {VK_FORMAT_B5G5R5A1_UNORM_PACK16, 2}, {VK_FORMAT_A4B4G4R4_UNORM_PACK16, 2},
    {VK_FORMAT_D16_UNORM, 2}, {VK_FORMAT_D32_SFLOAT, 4}, {VK_FORMAT_S8_UINT, 1}, {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 8},
    {VK_FORMAT_R8G8B8A8_UNORM, 4}, {VK_FORMAT_R16_UINT, 2}, {VK_FORMAT_R32_UINT, 4},
};
Format vk_format(int nf) {
    if (nf == 42) return {VK_FORMAT_R32_UINT};
    if (nf == 43) return {VK_FORMAT_R32_SFLOAT};
    if (nf == 44) return {VK_FORMAT_R32G32B32_SFLOAT};
    return {kBpb.count(nf) ? (VkFormat)nf : VK_FORMAT_UNDEFINED};   // (44: R32G32B32_SFLOAT, one the device has no texel buffers of)
}
VkFormatProperties format_props(VkFormat f) {   // (format 44: the device has no texel buffers of it)
    VkFormatProperties fp{};
    if (f != VK_FORMAT_R32G32B32_SFLOAT)
        fp.bufferFeatures = VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT | VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT;
    return fp;
}
int nvn_block_size(int nf, int* w, int* h) {
    *w = *h = 1;
    return nf == 42 || nf == 43 ? 4 : kBpb.count(nf) ? kBpb.at(nf) : 4;
}
void texture_gpu_wrote(uint64_t gpu, uint64_t size) { writes++; written_gpu = gpu; written_size = size; }
using VmaAllocation = void*;
struct DeadMirror { uint64_t value; VkBuffer buffer; VmaAllocation alloc; };
std::deque<DeadMirror> dead_mirrors;
#pragma push_macro("__APPLE__")
#undef __APPLE__   // (the cut's other-OS owner: Apple's import sharing has its own lifetime test)
#include "cut/tbo_dead_import.inc"
;
std::deque<DeadImport> dead_imports;
uint64_t st_retired_imports_freed = 0, st_retired_import_bytes_freed = 0;
uint64_t dead_import_bytes = 0;   // Retired allocations still count until their GPU work completes.
uint64_t evicted_import_bytes = 0;
std::deque<std::map<uint64_t, Pool>::node_type> evicted_pools;
void logf(const char*, ...) {}
enum { log_error = 1 };
std::vector<std::string> errors;
void logf_at(int, const char* f, ...) {
    char b[1024];
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof b, f, a);
    va_end(a);
    errors.push_back(b);
}
const char* getenv(const char*) { return nullptr; }   // (unrelated diagnostic toggle in reap_mirrors)
bool env_on(const char* name) { const char* v = getenv(name); return v && !env_value_off(v); }   // (the switches through the stand-in)
VkDeviceAddress vkGetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo*) { return 0; }
void destroy_buffer(VkBuffer, VmaAllocation) {}
unsigned dummy_buffers = 0;
bool create_buffer(uint64_t size, VkBufferUsageFlags usage, bool, VkBuffer& buffer, VmaAllocation& alloc, void** mapped) {
    static uint8_t bytes[16];
    assert(size == 16 && (usage & VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT) && (usage & VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT));
    dummy_buffers++; buffer = handle<VkBuffer>(9); alloc = nullptr; *mapped = bytes;
    return true;
}
void vkDestroyBuffer(VkDevice, VkBuffer buffer, const VkAllocationCallbacks*) {
    std::lock_guard lk(driver_mu);
    for (const auto& [view, ci] : live) { (void)view; assert(ci.buffer != buffer); }
    destroyed_buffers++; destruction_order.push_back('B');
}
void vkFreeMemory(VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) {}
VkResult vkCreateBufferView(VkDevice, const VkBufferViewCreateInfo* ci, const VkAllocationCallbacks*, VkBufferView* out) {
    std::lock_guard lk(driver_mu);
    creates++;
    *out = handle<VkBufferView>(0xdead);
    if (create_result != VK_SUCCESS) return create_result;
    *out = handle<VkBufferView>(100 + creates);
    live.emplace(*out, *ci);
    // MSVC's map also allocates its sentinel. Arm the allocator only after the
    // Vulkan resource exists, so every STL fails the same cache commit operation.
    if (fail_view_commit) { fail_view_commit = false; fail_after = 0; }
    return VK_SUCCESS;
}
void vkDestroyBufferView(VkDevice, VkBufferView view, const VkAllocationCallbacks*) {
    std::lock_guard lk(driver_mu);
    assert(live.erase(view) == 1);   // (undefined error output and duplicate destruction both fail)
    destroyed_views++; destruction_order.push_back('V');
}
// ---- (TexelDesc) SegMem's consumer interface as the cut code calls it, over a model domain ----
#include "cut/tbo_span_piece.inc"
;
#include "cut/tbo_span_ref.inc"
;
#include "cut/tbo_span_layout.inc"
;
bool span_any = false, span_fail = false;
SpanLayout span_model;
bool gpu_span_any() { return span_any; }
bool gpu_span_layout(uint64_t gpu, uint64_t size, SpanLayout* out) {
    if (!span_any || gpu < span_model.lo || gpu + size > span_model.hi) return false;
    *out = span_model;
    return true;
}
unsigned span_calls = 0;
SpanRef gpu_span(uint64_t gpu, uint64_t size) {
    span_calls++;
    SpanRef r;
    r.guest = gpu, r.size = size;
    if (span_fail) return r;
    bool all = true;
    span_segments::pieces(span_model.lo, span_model.hi, span_model.cuts, gpu, gpu + size, [&](const span_segments::Piece& p) {
        Pool* pool = pool_of(p.lo, p.hi - p.lo);
        if (!pool) all = false;
        else r.push({pool->buffer, p.lo - pool->lo, p.hi - p.lo, 0, p.lo});
    });
    if (!all) r.clear();
    return r;
}
bool kApple = true;   // (vk_texture.cpp's constexpr: the cases set it)
// ---- the renderer's MoltenVK 1.4.2 features (tests/moltenvk_142_formats.txt, arm64: each format's bufferFeatures) for the plan ----
VkFormatFeatureFlags features(VkFormat f) {
    static const std::map<int, uint64_t> rows = [] {
        std::map<int, uint64_t> out;
        std::istringstream in(read_repo_file("tests/moltenvk_142_formats.txt"));
        std::string line, section;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') continue;
            if (line[0] == '[') { section = line; continue; }
            if (section != "[arm64]" || line.rfind("format.", 0) != 0) continue;
            const size_t v = line.find(" value="), b = line.find(" buffer=");
            if (v != std::string::npos && b != std::string::npos)
                out[std::atoi(line.c_str() + v + 7)] = std::strtoull(line.c_str() + b + 8, nullptr, 10);
        }
        assert(!out.empty());
        return out;
    }();
    const auto it = rows.find((int)f);
    return it == rows.end() ? 0 : (VkFormatFeatureFlags)it->second;
}
#include "cut/tbo_state.inc"
#include "cut/tbo_texture_fns.inc"
#include "cut/tbo_memory_fns.inc"
#include "cut/tbo_texel.inc"
#include "cut/tbo_view.inc"
#include "cut/tbo_reapers.inc"
#pragma pop_macro("__APPLE__")
}
texel_codec::Plan plan_of(int nf, bool storage, bool gate, Shader::ImageFormat declared = Shader::ImageFormat::Typeless) {
    return texel_codec::plan(vk_format(nf).format, declared, storage, gate, true, features);
}


VkBufferView get(nvn_tex& tex, const nvn_view* v = nullptr, bool storage = false) {
    // (as build_descriptors asks with texel codecs off: the format's own view)
    return texel_buffer_view(&tex, v, storage, plan_of(view_nvn_format(&tex, v), storage, false));
}
void release_all() {
    release_texel_buffer_views(first_pool.buffer);
    release_texel_buffer_views(second_pool.buffer);
    for (const Pool& p : seg_pools) release_texel_buffer_views(p.buffer);
    if (texel_zero_buffer) release_texel_buffer_views(texel_zero_buffer);
    assert(live.empty());
}
const VkBufferViewCreateInfo& info(VkBufferView v) { return live.at(v); }
void expect(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAILED: %s\n", what); std::abort(); }
}
// (a segmented domain: segments of `step` bytes from lo, a pool (buffer handle first, first + 1, ...) each)
void domain(uint64_t lo, uint64_t step, uint32_t segments, uintptr_t first) {
    identity = strict = span_any = true;
    seg_pools.clear();
    span_model = SpanLayout{};
    span_model.lo = lo, span_model.hi = lo + step * segments, span_model.cut_gen = 1;
    for (uint32_t s = 0; s < segments; s++) {
        seg_pools.push_back(Pool{lo + s * step, lo + (s + 1) * step, 0, 0, handle<VkBuffer>(first + s), {}, {}, 0});
        if (s) span_model.cuts.push_back(lo + s * step);
    }
}
uint32_t segment_of(VkBuffer b) {
    for (uint32_t s = 0; s < seg_pools.size(); s++)
        if (seg_pools[s].buffer == b) return s;
    return UINT32_MAX;
}
void print_pieces(const char* name, uint32_t binding, bool storage, const nvn_tex& tex, const texel_codec::Plan& p,
                  const std::vector<VkBufferView>& out) {
    std::printf("JSON texel-pieces-view {\"name\":\"%s\",\"binding\":%u,\"storage\":%s,\"native_format\":%d,\"width\":%u,\"bpb\":%d,"
                "\"base\":%llu,\"view_format\":%d,\"pieces\":[",
                name, binding, storage ? "true" : "false", tex.d.format, tex.d.width, kBpb.at(tex.d.format),
                (unsigned long long)tex.gpu, (int)p.view);
    uint64_t first = 0;
    for (size_t i = 0; i < out.size(); i++) {
        const VkBufferViewCreateInfo& ci = info(out[i]);
        const uint64_t elements = ci.range / p.element_bytes;
        std::printf("%s{\"segment\":%u,\"offset\":%llu,\"range\":%llu,\"elements\":%llu,\"first_element\":%llu}", i ? "," : "",
                    segment_of(ci.buffer), (unsigned long long)ci.offset, (unsigned long long)ci.range, (unsigned long long)elements,
                    (unsigned long long)first);
        first += elements;
    }
    std::printf("]}\n");
}
void print_view(const char* name, const nvn_tex& tex, bool storage, const texel_codec::Plan& p, VkBufferView v) {
    const VkBufferViewCreateInfo& ci = info(v);
    const uint64_t elem = p.element_bytes ? p.element_bytes : (uint64_t)kBpb.at(tex.d.format);
    std::printf("JSON texel-views {\"name\":\"%s\",\"native_format\":%d,\"width\":%u,\"bpb\":%d,\"storage\":%s,\"plan\":{\"view\":%d,"
                "\"codec\":%d,\"elements\":%u,\"element_bytes\":%u,\"zero\":%s},\"view_format\":%d,\"offset\":%llu,\"range\":%llu,"
                "\"elements\":%llu}\n",
                name, tex.d.format, tex.d.width, kBpb.at(tex.d.format), storage ? "true" : "false", (int)p.view, (int)p.codec, p.elements,
                p.element_bytes, p.zero ? "true" : "false", (int)ci.format, (unsigned long long)ci.offset, (unsigned long long)ci.range,
                (unsigned long long)(ci.range / elem));
}

void texel_desc(const std::string& test) {
    dev.props.limits.minTexelBufferOffsetAlignment = 16;
    dev.props.limits.maxTexelBufferElements = 67108864;
    nvn_tex tex;
    if (test == "carrier-keys") {   // (a carrier's and the native view of one backing: two keys, both released)
        tex.d.format = VK_FORMAT_R32G32B32_SFLOAT;
        const auto carrier = plan_of(tex.d.format, false, true), native = plan_of(tex.d.format, false, false);
        expect(carrier.view == VK_FORMAT_R32_UINT && carrier.element_bytes == 4 && native.view == VK_FORMAT_R32G32B32_SFLOAT, "plans");
        const VkBufferView a = texel_buffer_view(&tex, nullptr, false, carrier), b = texel_buffer_view(&tex, nullptr, false, native);
        expect(a && b && a != b, "two views");
        expect(info(a).buffer == first_pool.buffer && info(b).buffer == first_pool.buffer, "one backing");
        expect(info(a).format == VK_FORMAT_R32_UINT && info(b).format == VK_FORMAT_R32G32B32_SFLOAT, "their formats");
        expect(info(a).range == 192 && info(b).range == 192 && info(a).offset == info(b).offset, "the same bytes");
        expect(texel_buffer_view(&tex, nullptr, false, carrier) == a && texel_buffer_view(&tex, nullptr, false, native) == b && creates == 2, "cached");
    } else if (test == "whole-texels") {   // (all ten carrier codecs and the three aliases: whole texels, the elements a texel)
        struct Want { int nf; VkFormat view; uint32_t elem; uint32_t per_texel; };
        const Want wants[] = {
            {VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32_UINT, 4, 3}, {VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8_UINT, 1, 3},
            {VK_FORMAT_R8G8B8_SNORM, VK_FORMAT_R8_UINT, 1, 3}, {VK_FORMAT_R8G8B8_UINT, VK_FORMAT_R8_UINT, 1, 3},
            {VK_FORMAT_R8G8B8_SINT, VK_FORMAT_R8_UINT, 1, 3}, {VK_FORMAT_R5G6B5_UNORM_PACK16, VK_FORMAT_R16_UINT, 2, 1},
            {VK_FORMAT_B5G6R5_UNORM_PACK16, VK_FORMAT_R16_UINT, 2, 1}, {VK_FORMAT_A1R5G5B5_UNORM_PACK16, VK_FORMAT_R16_UINT, 2, 1},
            {VK_FORMAT_B5G5R5A1_UNORM_PACK16, VK_FORMAT_R16_UINT, 2, 1}, {VK_FORMAT_A4B4G4R4_UNORM_PACK16, VK_FORMAT_R16_UINT, 2, 1},
            {VK_FORMAT_D16_UNORM, VK_FORMAT_R16_UNORM, 2, 1}, {VK_FORMAT_D32_SFLOAT, VK_FORMAT_R32_SFLOAT, 4, 1},
            {VK_FORMAT_S8_UINT, VK_FORMAT_R8_UINT, 1, 1},
        };
        for (const Want& w : wants)
            for (const uint32_t width : {1u, 7u, 1000u}) {
                for (const bool storage : {false, true}) {
                    tex.d.format = w.nf, tex.d.width = width;
                    const auto p = plan_of(w.nf, storage, true);
                    expect(p.view == w.view && !p.zero, "the codec's view");
                    const VkBufferView v = texel_buffer_view(&tex, nullptr, storage, p);
                    expect(v && info(v).format == w.view, "made");
                    expect(info(v).range == (uint64_t)width * kBpb.at(w.nf), "whole texels, all of them");
                    expect(info(v).range / w.elem == (uint64_t)width * w.per_texel, "the elements a texel");
                }
            }
    } else if (test == "carrier-clamp") {   // (maxTexelBufferElements x elem, rounded down to whole texels)
        dev.props.limits.minTexelBufferOffsetAlignment = 4;
        dev.props.limits.maxTexelBufferElements = 1000;
        struct Want { int nf; bool gate; uint64_t range; };
        const Want wants[] = {{VK_FORMAT_R8G8B8_UNORM, true, 999}, {VK_FORMAT_R32G32B32_SFLOAT, true, 3996},
                              {VK_FORMAT_R5G6B5_UNORM_PACK16, true, 2000}, {VK_FORMAT_D16_UNORM, true, 2000},
                              {VK_FORMAT_R8G8B8A8_UNORM, false, 4000}, {VK_FORMAT_R8G8B8A8_UNORM, true, 4000}};
        for (const Want& w : wants) {
            tex.d.format = w.nf, tex.d.width = 2000;
            const VkBufferView v = texel_buffer_view(&tex, nullptr, false, plan_of(w.nf, false, w.gate));
            expect(v && info(v).range == w.range, "clamped and whole");
        }
    } else if (test == "typed-view") {   // (rule 2: a typed storage access's view, its range in whole elements of its format)
        struct Want { int nf; uint32_t width; Shader::ImageFormat declared; VkFormat view; uint64_t range; };
        const Want wants[] = {{VK_FORMAT_R8G8B8A8_UNORM, 7, Shader::ImageFormat::R32G32B32A32_UINT, VK_FORMAT_R32G32B32A32_UINT, 16},
                              {VK_FORMAT_R32G32B32_SFLOAT, 5, Shader::ImageFormat::R32_UINT, VK_FORMAT_R32_UINT, 60},
                              {VK_FORMAT_R16_UINT, 5, Shader::ImageFormat::R8_UINT, VK_FORMAT_R8_UINT, 10},
                              {VK_FORMAT_R8G8B8A8_UNORM, 4, Shader::ImageFormat::R32G32_UINT, VK_FORMAT_R32G32_UINT, 16}};
        for (const Want& w : wants) {
            tex.d.format = w.nf, tex.d.width = w.width;
            const auto p = plan_of(w.nf, true, true, w.declared);
            const VkBufferView v = texel_buffer_view(&tex, nullptr, true, p);
            expect(p.view == w.view && v && info(v).format == w.view && info(v).range == w.range, "the declared view");
        }
    } else if (test == "zero-view" || test == "zero-off") {   // (plan.zero: a cached 16-byte view over zeros, no binding)
        if (test == "zero-view") texel_zero_buffer = handle<VkBuffer>(9);
        tex.d.format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        const auto p = plan_of(tex.d.format, false, true);
        expect(p.zero && p.view == VK_FORMAT_R32_SFLOAT, "a zero plan");
        const VkBufferView u = texel_buffer_view(&tex, nullptr, false, p), s = texel_buffer_view(&tex, nullptr, true, p);
        expect(lookups == 0 && writes == 0, "no binding, nothing written");
        if (test == "zero-off") {
            expect(!u && !s && creates == 0, "no stand-ins (nullDescriptor, or another system): as before");
        } else {
            expect(u && s && u != s, "never VK_NULL_HANDLE without nullDescriptor");
            expect(info(u).buffer == texel_zero_buffer && info(u).offset == 0 && info(u).range == 16 && info(u).format == VK_FORMAT_R32_SFLOAT, "uniform");
            expect(info(s).buffer == texel_zero_buffer && info(s).offset == 256 && info(s).range == 16, "storage, apart");
            expect(texel_buffer_view(&tex, nullptr, false, p) == u && creates == 2, "cached");
            for (const VkFormat f : null_dummies::kTexelZeroFormatList)
                for (const bool storage : {false, true}) {
                    const VkBufferView z = texel_zero_view(f, storage);
                    expect(z && info(z).format == f && info(z).range == 16 && texel_zero_view(f, storage) == z, "each format's");
                }
            expect(live.size() == 2 * null_dummies::kTexelZeroFormats, "one each, R32_SFLOAT's shared");
            expect(!texel_zero_view(VK_FORMAT_UNDEFINED, false), "UNDEFINED: none");
        }
    } else if (test == "release-kinds") {   // (carrier, piece and zero views each go with their own backing)
        texel_zero_buffer = handle<VkBuffer>(9);
        domain(0x10000, 0x10000, 2, 11);
        tex.gpu = 0x1FE00, tex.d.format = VK_FORMAT_R32G32B32_SFLOAT, tex.d.width = 64;
        const auto p = plan_of(tex.d.format, false, true);
        std::vector<VkBufferView> out(2);
        expect(texel_piece_views(&tex, nullptr, false, p, 2, out.data()), "pieces");
        tex.gpu = 0x10040;
        const VkBufferView carrier = texel_buffer_view(&tex, nullptr, false, p);
        const VkBufferView zero = texel_zero_view(VK_FORMAT_R8_UINT, false);
        expect(carrier && zero && live.size() == 4, "four views");
        release_texel_buffer_views(seg_pools[0].buffer);
        expect(!live.count(out[0]) && !live.count(carrier) && live.count(out[1]) && live.count(zero), "segment 0's alone");
        release_texel_buffer_views(seg_pools[1].buffer);
        expect(!live.count(out[1]) && live.count(zero), "segment 1's");
        release_texel_buffer_views(texel_zero_buffer);
        expect(live.empty(), "the zero views with their buffer");
    } else if (test == "pieces-cut" || test == "pieces-stale" || test == "pieces-span-fail" || test == "pieces-storage") {
        domain(0x10000, 0x10000, 2, 11);
        tex.gpu = 0x1FE00, tex.d.format = VK_FORMAT_R32G32B32_SFLOAT, tex.d.width = 64;   // ([0x1FE00, 0x20100): texel 42 across 0x20000)
        const auto p = plan_of(tex.d.format, false, true);
        expect(texel_view_pieces(&tex, nullptr, false, p) == 2, "two pieces");
        expect(!texel_buffer_view(&tex, nullptr, false, p), "not one view: across the cut");
        const unsigned before = creates;
        std::vector<VkBufferView> out(3);
        span_fail = test == "pieces-span-fail";
        const bool storage = test == "pieces-storage";
        const bool ok = texel_piece_views(&tex, nullptr, storage, p, test == "pieces-stale" ? 3 : 2, out.data());
        if (test == "pieces-stale" || test == "pieces-span-fail") {
            expect(!ok && creates == before && errors.size() == 1, "refused, loudly, nothing made");
        } else {
            expect(ok && creates == before + 2, "made");
            expect(info(out[0]).buffer == seg_pools[0].buffer && info(out[0]).offset == 0xFE00 && info(out[0]).range == 512, "piece 0");
            expect(info(out[1]).buffer == seg_pools[1].buffer && info(out[1]).offset == 0 && info(out[1]).range == 256, "piece 1");
            expect(info(out[0]).format == VK_FORMAT_R32_UINT && info(out[1]).format == VK_FORMAT_R32_UINT, "the carrier");
            expect(writes == (storage ? 1u : 0u) && (!storage || (written_gpu == tex.gpu && written_size == 768)), "a storage one marks it written");
            std::vector<VkBufferView> again(2);
            expect(texel_piece_views(&tex, nullptr, storage, p, 2, again.data()) && again == std::vector<VkBufferView>(out.begin(), out.begin() + 2) &&
                   creates == before + 2, "cached with each segment's buffer");
        }
    } else if (test == "pieces-seam" || test == "pieces-written-seam") {   // (a native 12- or 3-byte texel across a cut)
        domain(0x10000, 0x10000, 2, 11);
        tex.gpu = 0x1FE00;
        tex.d.format = test == "pieces-seam" ? VK_FORMAT_R32G32B32_SFLOAT : VK_FORMAT_R8G8B8_UNORM;
        tex.d.width = test == "pieces-seam" ? 64 : 1000;
        const bool storage = test == "pieces-written-seam";
        const auto p = plan_of(tex.d.format, storage, false);   // (texel codecs off: the native view)
        const uint32_t n = texel_view_pieces(&tex, nullptr, storage, p);
        expect(n == 3, "counted with the seam");
        std::vector<VkBufferView> out(n);
        expect(!texel_piece_views(&tex, nullptr, storage, p, n, out.data()) && creates == 0 && errors.size() == 1, "refused loudly");
        expect(errors[0].find(storage ? "WrittenSeam" : "seam") != std::string::npos, "saying why");
    } else if (test == "pieces-long" || test == "pieces-long-off-apple") {   // (no domain, more elements than one view holds)
        dev.props.limits.maxTexelBufferElements = 64;
        kApple = test == "pieces-long";
        tex.d.width = 200;   // (R32_UINT, 800 bytes)
        const auto p = plan_of(tex.d.format, false, false);
        const VkBufferView single = texel_buffer_view(&tex, nullptr, false, p);
        expect(single && info(single).range == 256, "a single view stays clamped, as before");
        if (!kApple) {
            std::vector<VkBufferView> out(4);
            expect(texel_view_pieces(&tex, nullptr, false, p) == 1 && !texel_piece_views(&tex, nullptr, false, p, 4, out.data()),
                   "off Apple: one view, clamped, no pieces");
        } else {
            expect(texel_view_pieces(&tex, nullptr, false, p) == 4, "four pieces");
            std::vector<VkBufferView> out(4);
            expect(texel_piece_views(&tex, nullptr, false, p, 4, out.data()), "made");
            const uint64_t offsets[4] = {0, 256, 512, 768}, ranges[4] = {256, 256, 256, 32};
            for (int i = 0; i < 4; i++)
                expect(info(out[i]).buffer == first_pool.buffer && info(out[i]).offset == offsets[i] && info(out[i]).range == ranges[i], "runs");
            expect(out[0] == single, "the first run is the clamped view's key");
            expect(span_calls == 0, "one memory: no span asked");
        }
    } else if (test == "probe-views") {   // (the GPU probe's TD1 views, from this code over MoltenVK 1.4.2's features)
        identity = strict = true;
        seg_pools = {Pool{0x100000, 0x200000, 0, 0, handle<VkBuffer>(21), {}, {}, 0}};
        tex.gpu = 0x100040, tex.d.format = VK_FORMAT_R32G32B32_SFLOAT, tex.d.width = 1000;
        const auto pt = plan_of(tex.d.format, false, true);
        const VkBufferView t = texel_buffer_view(&tex, nullptr, false, pt);
        expect(t && info(t).format == VK_FORMAT_R32_UINT && info(t).range == 12000 && info(t).offset == 0x40, "td1 texture buffer");
        print_view("td1_texbuf", tex, false, pt, t);
        nvn_tex img;
        img.gpu = 0x101040, img.d.format = VK_FORMAT_R8G8B8_UNORM, img.d.width = 1000;
        const auto pi = plan_of(img.d.format, true, true);
        const VkBufferView i = texel_buffer_view(&img, nullptr, true, pi);
        expect(i && info(i).format == VK_FORMAT_R8_UINT && info(i).range == 3000 && info(i).offset == 0x1040, "td1 image buffer");
        print_view("td1_imgbuf", img, true, pi, i);
    } else if (test == "probe-pieces") {   // (TD2: the 3-, 2- and 4-piece arrays of the pinned codec-in-pieces module)
        domain(0x100000, 0x10000, 4, 31);
        std::printf("JSON texel-pieces-domain {\"lo\":%llu,\"hi\":%llu,\"cuts\":[%llu,%llu,%llu]}\n", (unsigned long long)span_model.lo,
                    (unsigned long long)span_model.hi, (unsigned long long)span_model.cuts[0], (unsigned long long)span_model.cuts[1],
                    (unsigned long long)span_model.cuts[2]);
        struct Case { const char* name; uint32_t binding; bool storage; uint64_t gpu; uint32_t width; uint32_t pieces; };
        const Case cases[] = {{"td2_texbuf", 2, false, 0x10C000, 7000, 3}, {"td2_imgbuf_read", 3, true, 0x10E000, 1000, 2},
                              {"td2_imgbuf_written", 4, true, 0x104000, 16000, 4}};
        for (const Case& c : cases) {
            tex.gpu = c.gpu, tex.d.format = VK_FORMAT_R32G32B32_SFLOAT, tex.d.width = c.width;
            const auto p = plan_of(tex.d.format, c.storage, true);
            expect(texel_view_pieces(&tex, nullptr, c.storage, p) == c.pieces, "the module's piece count");
            std::vector<VkBufferView> out(c.pieces);
            expect(texel_piece_views(&tex, nullptr, c.storage, p, c.pieces, out.data()), "made");
            uint64_t total = 0;
            bool straddled = false;
            for (uint32_t k = 0; k < c.pieces; k++) {
                total += info(out[k]).range;
                if (k + 1 < c.pieces && total % 12) straddled = true;
            }
            expect(total == (uint64_t)c.width * 12 && straddled, "every byte, and a texel across a piece cut");
            print_pieces(c.name, c.binding, c.storage, tex, p, out);
        }
    } else {
        expect(false, "no such case");
    }
}

void run(const std::string& test) {
    dev.props.limits.minTexelBufferOffsetAlignment = 4;
    dev.props.limits.maxTexelBufferElements = 1024;
    nvn_tex tex;
    static const std::vector<std::string> kTexelDesc = {
        "carrier-keys", "whole-texels", "carrier-clamp", "typed-view", "zero-view", "zero-off", "release-kinds", "pieces-cut",
        "pieces-stale", "pieces-span-fail", "pieces-storage", "pieces-seam", "pieces-written-seam", "pieces-long",
        "pieces-long-off-apple", "probe-views", "probe-pieces"};
    if (std::find(kTexelDesc.begin(), kTexelDesc.end(), test) != kTexelDesc.end()) {
        texel_desc(test);
    } else if (test == "late-map") {
        mapped = false; assert(!get(tex)); mapped = true; assert(get(tex));
    } else if (test == "host-oom" || test == "device-oom" || test == "other-error") {
        create_result = test == "host-oom" ? VK_ERROR_OUT_OF_HOST_MEMORY :
                        test == "device-oom" ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_ERROR_UNKNOWN;
        assert(!get(tex)); assert(!get(tex)); assert(creates == 1 && live.empty());
        create_result = VK_SUCCESS; frame_no++; assert(get(tex)); assert(creates == 2);
    } else if (test == "registry-commit" || test == "view-commit") {
        fail_after = test == "registry-commit" ? 0 : -1;
        fail_view_commit = test == "view-commit";
        assert(!get(tex)); assert(live.empty());
        assert(destroyed_views == (test == "view-commit" ? 1u : 0u));
        unsigned attempts = creates; assert(!get(tex)); assert(creates == attempts);
        frame_no++; assert(get(tex));
    } else if (test == "alignment") {
        mapping++; assert(!get(tex)); assert(creates == 0);
        mapping += 3; auto v = get(tex); assert(v && live.at(v).offset == 4);
    } else if (test == "zero-limit") {
        dev.props.limits.maxTexelBufferElements = 0; assert(!get(tex)); assert(creates == 0);
    } else if (test == "clamped-range") {
        dev.props.limits.maxTexelBufferElements = 8; auto v = get(tex); assert(v && live.at(v).range == 32);
        tex.d.width = 32; assert(get(tex) == v && creates == 1);
    } else if (test == "unsupported") {
        dev.null_descriptor = true;
        nvn_view v{44}; assert(!get(tex, &v)); assert(!get(tex, &v, true));
        assert(creates == 0 && lookups == 0 && writes == 0);
    } else if (test == "unsupported-carrier") {   // (the view's format is the one checked: RGB32F has no texel buffers here, its
        // R32_UINT carrier has, and the carrier's plan gets its view, uniform and storage, with or without nullDescriptor;
        // the view RGB32F itself, 12 bytes a texel as the carrier's 3 elements)
        nvn_view v{VK_FORMAT_R32G32B32_SFLOAT};
        for (const bool null_descriptor : {true, false})
            for (const bool storage : {false, true}) {
                dev.null_descriptor = null_descriptor;
                texel_codec::Plan p{};   // (the plan TexelDesc's rule 5 makes on such a device: the 4-byte carrier, 3 a texel)
                p.view = VK_FORMAT_R32_UINT, p.codec = texel_codec::carrier_codec(VK_FORMAT_R32G32B32_SFLOAT);
                p.elements = 3, p.element_bytes = 4;
                const VkBufferView a = texel_buffer_view(&tex, &v, storage, p);
                assert(a && live.at(a).format == VK_FORMAT_R32_UINT && live.at(a).buffer != handle<VkBuffer>(9));
            }
        assert(dummy_buffers == 0 && writes == 2);
    } else if (test == "unsupported-dummy") {   // (no nullDescriptor: a valid view, never VK_NULL_HANDLE, VUID 02995)
        nvn_view v{44}; const VkBufferView a = get(tex, &v), s = get(tex, &v, true);
        assert(a && a == s && live.at(a).format == VK_FORMAT_R32_SFLOAT && live.at(a).buffer == handle<VkBuffer>(9));
        assert(dummy_buffers == 1 && creates == 3 && lookups == 0 && writes == 0);
        live.clear();   // (the dummies live as long as the device)
    } else if (test == "invalid") {
        assert(!texel_buffer_view(nullptr, nullptr, false, plan_of(42, false, false)));
        tex.gpu = 0; assert(!get(tex)); tex.gpu = 0x1000;
        nvn_view v{0}; assert(!get(tex, &v)); assert(creates == 0 && lookups == 0);
    } else if (test == "concurrent") {
        // The pool stamp protects published backings. The worker drops only unpublished buffers;
        // exercise that concurrent registry access, and simultaneous lookups of one live backing.
        std::vector<std::thread> threads;
        for (int i = 0; i < 4; i++) threads.emplace_back([&] {
            for (int j = 0; j < 100; j++) assert(get(tex));
        });
        threads.emplace_back([] {
            for (int j = 0; j < 100; j++) destroy_import_buffer(second_pool.buffer);
        });
        for (auto& t : threads) t.join();
        assert(creates == 1 && lookups == 400 && live.size() == 1 && destroyed_buffers == 100);
    } else {
        auto first = get(tex); assert(first && live.at(first).buffer == first_pool.buffer);
        if (test == "remap") {
            mapping = second_pool.lo; auto second = get(tex);
            assert(second && second != first && live.at(second).buffer == second_pool.buffer);
        } else if (test == "offset") {
            mapping += 4; auto second = get(tex);
            assert(second && second != first && live.at(second).offset == 4);
        } else if (test == "format") {
            nvn_view view{43}; auto second = get(tex, &view);
            assert(second && second != first && live.at(second).format == VK_FORMAT_R32_SFLOAT);
        } else if (test == "range") {
            tex.d.width = 8; auto second = get(tex);
            assert(second && second != first && live.at(second).range == 32);
        } else if (test == "liveness") {
            mem_rec_value = 1001; assert(get(tex) == first);
            assert(first_pool.last_value == mem_rec_value && lookups == 2);
        } else if (test == "cached-after-failure") {
            tex.d.width++; create_result = VK_ERROR_OUT_OF_DEVICE_MEMORY; assert(!get(tex));
            tex.d.width--; assert(get(tex) == first); assert(live.size() == 1 && creates == 2);
        } else if (test == "independent") {
            tex.d.width++; create_result = VK_ERROR_OUT_OF_HOST_MEMORY; assert(!get(tex));
            create_result = VK_SUCCESS; mapping = second_pool.lo; assert(get(tex)); assert(creates == 3);
        } else if (test == "retirement" || test == "reuse-handle") {
            dead_imports.push_back({first_pool.buffer, {}, 4, 0, 64, {}});
            dead_import_bytes = 64;
            mem_completed = 3; reap_mirrors(); assert(live.count(first) && destroyed_buffers == 0);
            assert(dead_import_bytes == 64);
            mem_completed = 4; reap_mirrors();
            assert(live.empty() && destroyed_buffers == 1 && destroyed_views == 1);
            assert(dead_import_bytes == 0);
            assert(destruction_order == std::vector<char>({'V', 'B'}));
            if (test == "reuse-handle") { auto next = get(tex); assert(next && next != first && creates == 2); }
        } else if (test == "eviction") {
            std::map<uint64_t, Pool> pools; first_pool.retired_value = 5;
            pools.emplace(first_pool.lo, first_pool); evicted_pools.push_back(pools.extract(pools.begin()));
            mem_completed = 4; imports_give_back(); assert(live.count(first) && destroyed_buffers == 0);
            mem_completed = 5; imports_give_back();
            assert(live.empty() && destroyed_buffers == 1 && evicted_pools.empty());
            assert(destruction_order == std::vector<char>({'V', 'B'}));
        } else if (test == "storage") {
            assert(get(tex, nullptr, true) == first); assert(creates == 1 && writes == 1);
            assert(written_gpu == tex.gpu && written_size == 64 && lookups == 2);
            assert(first_pool.direct_write_value == mem_rec_value);   // (a store in place: no growth beside it, import_grow.h)
            // (and its part noted: no mirror made of the pool, nor of one that takes it in, in this part: BeanBot's L2 on #3412)
            assert(first_pool.direct_write_epoch == mirror_epoch);
        } else {
            assert(test == "healthy" && get(tex) == first && creates == 1 && lookups == 2);
            assert(first_pool.direct_write_value == 0 && first_pool.direct_write_epoch == 0);   // (a read writes nothing)
        }
    }
    release_all();
}
} // namespace fixture
static int run_case(const char* name) { return fixture::run(name), 0; }
TEST_CASE("texel buffer views: cached by binding, released with their import, failures not cached for good") {
  for (const char* c : {"healthy", "remap", "offset", "format", "range", "liveness", "late-map", "host-oom", "device-oom", "other-error",
                        "registry-commit", "view-commit", "cached-after-failure", "independent", "retirement", "eviction", "reuse-handle",
                        "storage", "alignment", "zero-limit", "clamped-range", "invalid", "unsupported", "unsupported-carrier", "unsupported-dummy",
                        "concurrent"}) {
    const SelfRun r = run_self(c);
    CHECK_MESSAGE(r.status == 0, c, ": ", r.out);
  }
  CHECK(src_count(read_repo_file("gpu/vk/vk_memory.cpp"), "vkDestroyBuffer(") == 1);   // (one owner-release point)
}
LS_SELF_MAIN(run_case)
