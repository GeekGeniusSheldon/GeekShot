"""MoltenVK's 8-bit index widening (device_policy.h index8_size): a direct draw's 8-bit indices are bound with their own size.

MoltenVK 1.4.2 widens 8-bit indices to 16 bits before every indexed draw, into a temporary of twice the bound size (MVKCmdDraw.mm
convertUint8IndexBuffer), and without a size the bound size is the buffer from the bind's offset to its end (MVKCmdDraw.mm
MVKCmdBindIndexBuffer::setContent). The temporary is a region of the command pool's shared-storage allocator: over 256 KiB, a whole
MTLBuffer of the next power of two, made resident, kept (purgeable) until the pool is destroyed, one for every region one command
buffer held at once (MVKMTLBufferAllocation.mm). LS bound a guest pool's whole VkBuffer at the indices: with run #23's shape (pools of
64 MB, indices near their start, 48 recording pools, 2 such draws a recording at the title and 8 after the A) that model gives 96 and
384 regions of 128 MiB, where #23's footprint found 98 and 385.

This test, on made-up devices and the recorded parameters:
1. the fix: on for MoltenVK's driver alone (KosmicKrisp, NVIDIA, AMD, Intel, llvmpipe off), RX_VK_INDEX8_SIZE=0/1 over it;
2. index8_bind_size (vk_draw.cpp): a direct 8-bit draw's own count when on; VK_WHOLE_SIZE for 16- and 32-bit indices, indirect draws,
   no index to draw, and with the fix off (every other driver: bound as before);
3. bind_index with the real index_bind_same: what each draw sends to the driver (vkCmdBindIndexBuffer as before, or
   vkCmdBindIndexBuffer2KHR with the size), and that a bind of another size is not taken for the one already bound;
4. MoltenVK's allocator, as a model of the cited lines, over LS's recording ring with #23's parameters: 128 MiB regions with the
   binds to the end, none of 1 MiB or more with the fix;
5. the source: the extension asked for only under the fix, the loader, recorder and vk_work.h lists, draw()'s two binds (the direct
   one sized, the indirect one to its end) and the report beside the frame statistics.

    python -I -B tests/test_index8_bind.py --headers <Vulkan-Headers/include> [--cxx c++]
"""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def block(text, marker, start_at=0):
    at = text.index(marker, start_at)
    end = text.index("{", at) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[at:end]


FIXTURE = r"""
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#define VK_NO_PROTOTYPES   // (the fakes below are the only vkCmdBindIndexBuffer*)
#include <vulkan/vulkan.h>
#include "device_policy.h"
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
namespace mkwvk {
@DRAWARGS@
struct Call { std::string what; uint64_t buffer, offset, size, type; };
std::vector<Call> calls;
void vkCmdBindIndexBuffer(VkCommandBuffer, VkBuffer b, VkDeviceSize o, VkIndexType t) {
    calls.push_back({"bind", (uint64_t)(uintptr_t)b, o, VK_WHOLE_SIZE, (uint64_t)t});
}
void vkCmdBindIndexBuffer2KHR(VkCommandBuffer, VkBuffer b, VkDeviceSize o, VkDeviceSize z, VkIndexType t) {
    calls.push_back({"bind2", (uint64_t)(uintptr_t)b, o, z, (uint64_t)t});
}
@INDEXBIND@;
IndexBind last_ib;
struct CmdBound { IndexBind& ib; };
CmdBound& bound() { static CmdBound b{last_ib}; return b; }
@SAME@
@BIND@
@SIZE@

// ---- MoltenVK 1.4.2's side, as the cited lines do it (a model: the GPU is MT-01's) ----
constexpr uint64_t kWhole = VK_WHOLE_SIZE, kMiB = 1ull << 20;
uint64_t pow2_at_least(uint64_t v) { uint64_t p = 1; while (p < v) p <<= 1; return p; }
// MVKCmdBindIndexBuffer::setContent (MVKCmdDraw.mm:76-87): the bound size; convertUint8IndexBuffer (:400-403): twice it, from the
// shared allocator; MVKMTLBufferAllocator::acquireMTLBufferRegion (MVKMTLBufferAllocation.mm:120-128): at least the alignment (16 on
// Apple GPUs), the next power of two
uint64_t mvk_u8_temp(uint64_t buffer_bytes, uint64_t offset, uint64_t bound) {
    const uint64_t size = bound == kWhole ? buffer_bytes - offset : bound;
    return pow2_at_least(std::max<uint64_t>(2 * size, 16));
}
// calcMTLBufferAllocationCount (:99-106): regions over 256 KiB are a MTLBuffer each; smaller ones share MTLBuffers of at most 512 KiB
bool own_mtlbuffer(uint64_t region) { return region > 256 * 1024; }
} // namespace mkwvk
using namespace mkwvk;

static std::map<std::string, std::string> env;
static const char* get(const char* name) {
    auto it = env.find(name);
    return it == env.end() ? nullptr : it->second.c_str();
}
static bool fix_for(VkDriverId driver, uint32_t vendor, const char* setting) {
    DeviceFacts f;
    f.vendor_id = vendor, f.driver_id = driver, f.device_type = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, f.driver_info = "";
    env.clear();
    if (setting) env["RX_VK_INDEX8_SIZE"] = setting;
    DevicePolicy x = device_policy(f);
    device_policy_fixes_env(x, get);
    return x.index8_size;
}

// LS's ring (vk_replay.cpp kRecordings): each recording's draws in its own command pool, the pool reset (flags 0) once its fence is
// done; MoltenVK's regions return at completion and are reused, so each pool keeps the most one recording held at once
struct Ring {
    uint32_t pools;
    std::vector<std::map<uint64_t, uint32_t>> peak;   // (per pool: region size -> MTLBuffers kept)
    explicit Ring(uint32_t n) : pools(n), peak(n) {}
    void record(uint32_t slot, const std::vector<uint64_t>& regions) {
        std::map<uint64_t, uint32_t> now;
        for (uint64_t r : regions)
            if (own_mtlbuffer(r)) now[r]++;
        for (const auto& [size, n] : now) peak[slot % pools][size] = std::max(peak[slot % pools][size], n);
    }
    uint32_t kept(uint64_t size) const {
        uint32_t n = 0;
        for (const auto& p : peak) n += p.count(size) ? p.at(size) : 0;
        return n;
    }
    uint32_t kept_from(uint64_t size) const {
        uint32_t n = 0;
        for (const auto& p : peak)
            for (const auto& [s, k] : p) n += s >= size ? k : 0;
        return n;
    }
};

int main() {
    // 1. the fix's devices
    CHECK(fix_for(VK_DRIVER_ID_MOLTENVK, 0x106B, nullptr));
    CHECK(!fix_for(VK_DRIVER_ID_MESA_KOSMICKRISP, 0x106B, nullptr));
    CHECK(!fix_for(VK_DRIVER_ID_NVIDIA_PROPRIETARY, 0x10DE, nullptr));
    CHECK(!fix_for(VK_DRIVER_ID_AMD_PROPRIETARY, 0x1002, nullptr));
    CHECK(!fix_for(VK_DRIVER_ID_MESA_RADV, 0x1002, nullptr));
    CHECK(!fix_for(VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, 0x8086, nullptr));
    CHECK(!fix_for(VK_DRIVER_ID_MESA_LLVMPIPE, 0x10005, nullptr));
    CHECK(!fix_for(VK_DRIVER_ID_MOLTENVK, 0x106B, "0"));
    CHECK(fix_for(VK_DRIVER_ID_NVIDIA_PROPRIETARY, 0x10DE, "1"));
    CHECK(fix_for(VK_DRIVER_ID_MOLTENVK, 0x106B, ""));

    // 2. the size a draw binds with
    DrawArgs u8;
    u8.indexed = true, u8.itype = 0, u8.count = 6, u8.ibuf = 0x102e645400ull;
    CHECK(index8_bind_size(true, u8) == 6);
    CHECK(index8_bind_size(false, u8) == kWhole);
    DrawArgs u16 = u8;
    u16.itype = 1;
    CHECK(index8_bind_size(true, u16) == kWhole);
    DrawArgs u32 = u8;
    u32.itype = 2;
    CHECK(index8_bind_size(true, u32) == kWhole);
    DrawArgs ind = u8;
    ind.indirect = 0x1030000000ull, ind.max = 1, ind.stride = 20;
    CHECK(index8_bind_size(true, ind) == kWhole);
    DrawArgs none = u8;
    none.count = 0;
    CHECK(index8_bind_size(true, none) == kWhole);
    none.count = -1;
    CHECK(index8_bind_size(true, none) == kWhole);
    DrawArgs plain = u8;
    plain.indexed = false;
    CHECK(index8_bind_size(true, plain) == kWhole);

    // 3. what bind_index sends
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    const VkBuffer pool = (VkBuffer)(uintptr_t)0x9F00;
    for (bool on : {false, true}) {
        calls.clear(), last_ib = {};
        bind_index(cmd, pool, 0x645400, VK_INDEX_TYPE_UINT8_EXT, index8_bind_size(on, u8));
        bind_index(cmd, pool, 0x645400, VK_INDEX_TYPE_UINT8_EXT, index8_bind_size(on, u8));   // (the same: kept)
        CHECK(calls.size() == 1);
        CHECK(calls[0].what == (on ? "bind2" : "bind") && calls[0].offset == 0x645400 && calls[0].size == (on ? 6 : kWhole));
        DrawArgs more = u8;
        more.count = 12;
        bind_index(cmd, pool, 0x645400, VK_INDEX_TYPE_UINT8_EXT, index8_bind_size(on, more));
        CHECK(calls.size() == (on ? 2u : 1u));
        bind_index(cmd, pool, 0x645400, VK_INDEX_TYPE_UINT8_EXT);   // (an indirect draw at the same place: to the end)
        CHECK(calls.size() == (on ? 3u : 1u) && calls.back().what == "bind" && calls.back().size == kWhole);
        bind_index(cmd, pool, 0x2000, VK_INDEX_TYPE_UINT16, index8_bind_size(on, u16));
        CHECK(calls.back().what == "bind" && calls.back().size == kWhole && calls.back().type == VK_INDEX_TYPE_UINT16);
        for (const Call& c : calls)
            if (!on) CHECK(c.what == "bind");   // (the fix off: every bind as before)
    }

    // 4. #23's shape through MoltenVK's allocator: pools of 64 MiB, six indices near their start, 48 recordings
    const uint64_t pool_bytes = 64 * kMiB;
    for (uint64_t off = 0; off < 32 * kMiB; off += 4096 * 97) {
        CHECK(mvk_u8_temp(pool_bytes, off, index8_bind_size(false, u8)) == 128 * kMiB);   // (before: 2 x 32..64 MiB -> 128 MiB)
        CHECK(mvk_u8_temp(pool_bytes, off, index8_bind_size(true, u8)) == 16);           // (after: 12 bytes -> 16)
    }
    CHECK(mvk_u8_temp(pool_bytes, 40 * kMiB, kWhole) == 64 * kMiB);
    CHECK(mvk_u8_temp(pool_bytes, 60 * kMiB, kWhole) == 8 * kMiB);
    for (bool on : {false, true}) {
        Ring ring(48);
        uint32_t slot = 0;
        auto frames = [&](uint32_t n, uint32_t u8_draws) {   // (a recording each: its 8-bit draws, at 1 MiB steps in one pool)
            for (uint32_t f = 0; f < n; ++f, ++slot) {
                std::vector<uint64_t> regions;
                for (uint32_t i = 0; i < u8_draws; ++i) regions.push_back(mvk_u8_temp(pool_bytes, i * kMiB, index8_bind_size(on, u8)));
                ring.record(slot, regions);
            }
        };
        frames(48 * 4, 2);   // (the title: 2 draws a frame)
        const uint32_t title = ring.kept(128 * kMiB);
        frames(48 * 4, 8);   // (the load after the A)
        const uint32_t after = ring.kept(128 * kMiB);
        std::printf("%s: 128 MiB regions kept: %u at the title, %u after the A; regions of 1 MiB and more: %u\n",
                    on ? "with the fix" : "bound to the end", title, after, ring.kept_from(kMiB));
        if (!on) CHECK(title == 96 && after == 384);   // (#23: 98 and 385)
        else CHECK(ring.kept_from(kMiB) == 0);
    }
    std::printf("PASS: a direct draw's 8-bit indices are bound with their size on MoltenVK alone\n");
    return 0;
}
"""


def check_source():
    bad = []
    vendor = (VK / "device_policy.h").read_text(encoding="utf-8")
    for text in ("bool index8_size = false;", "p.index8_size = f.driver_id == VK_DRIVER_ID_MOLTENVK;",
                 'over(Sw::index8_size, "RX_VK_INDEX8_SIZE", p.index8_size);'):
        if text not in vendor:
            bad.append("device_policy.h: no %s" % text)
    main = (VK / "vk_main.cpp").read_text(encoding="utf-8")
    asks = [m.start() for m in re.finditer(re.escape("want.push_back(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);"), main)]
    gate = main.find("if (dev.policy.index8_size && dev.index_uint8 && has_extension(exts, VK_KHR_MAINTENANCE_5_EXTENSION_NAME)) {")
    if len(asks) != 1 or gate < 0 or asks[0] not in range(gate, gate + len(block(main, "if (dev.policy.index8_size && dev.index_uint8", gate))):
        bad.append("vk_main.cpp: VK_KHR_maintenance5 is not asked for once, inside the index8_size fix's test")
    if gate >= 0 and not (main.index("device_policy_fixes_env(dev.policy,") < gate < main.index("vkCreateDevice(dev.physical, &ci")):
        bad.append("vk_main.cpp: the extension is not chosen between the fixes and the device")
    if "*tail = &m5, tail = &m5.pNext;" not in main or "dev.index8_size = true;" not in main:
        bad.append("vk_main.cpp: maintenance5's feature not chained, or dev.index8_size not set")
    if not re.search(r"#define VKX_DEVICE3\(X\)(?:.*\\\n)*.*X\(vkCmdBindIndexBuffer2KHR\)", (VK / "vk_loader.h").read_text(encoding="utf-8")):
        bad.append("vk_loader.h: vkCmdBindIndexBuffer2KHR not among the extension functions (VKX_DEVICE3)")
    if "V(vkCmdBindIndexBuffer2KHR)" not in (VK / "vk_recorder.h").read_text(encoding="utf-8"):
        bad.append("vk_recorder.h: vkCmdBindIndexBuffer2KHR not carried")
    if "#define vkCmdBindIndexBuffer2KHR(...) (::mkwvk::rec::rx_vkCmdBindIndexBuffer2KHR(__VA_ARGS__))" not in \
            (VK / "vk_work.h").read_text(encoding="utf-8"):
        bad.append("vk_work.h: no macro for vkCmdBindIndexBuffer2KHR")
    draw_cpp = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    draw = block(draw_cpp, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    # (anchored at a line's start: IndirectQuads' rewrite gate and the mesh paths hold deeper "if (d.indirect) {" and
    # "} else if (d.indexed) {" lines before draw()'s own branches)
    direct = draw[draw.index("\n    } else if (d.indexed) {"):]
    if "bind_index(cmd, ib.buffer, ib.offset, itype, index8_bind_size(dev.index8_size, d));" not in direct:
        bad.append("draw(): the direct indexed bind is not sized by index8_bind_size")
    indirect = draw[draw.index("\n    if (d.indirect) {\n"):draw.index("\n    } else if (d.indexed) {")]
    if "bind_index(cmd, ib.buffer, ib.offset, itype);" not in indirect:
        bad.append("draw(): the indirect indexed bind is not bound to its pool's end")
    if draw.count("index8_bind_size(") != 1:
        bad.append("draw(): index8_bind_size used other than at the direct bind")
    if "index8_note(d);" not in draw[:draw.index("    if (d.prim == NVN_DRAW_PRIMITIVE_QUADS) {   // (quads")]:
        bad.append("draw(): the 8-bit draws are not counted before the quads")
    if draw_cpp.count("vkCmdBindIndexBuffer2KHR(") != 1 or "vkCmdBindIndexBuffer2KHR(" not in block(draw_cpp, "void bind_index("):
        bad.append("vk_draw.cpp: vkCmdBindIndexBuffer2KHR called other than from bind_index")
    replay = (VK / "vk_replay.cpp").read_text(encoding="utf-8")
    if not re.search(r"draw_mode_census_report\(when\);\n\s*draw_index8_report\(when\);", replay):
        bad.append("vk_replay.cpp: draw_index8_report not with the frame statistics")
    if "void draw_index8_report(const char* when);" not in (VK / "vk_draw.h").read_text(encoding="utf-8"):
        bad.append("vk_draw.h: draw_index8_report not declared")
    if bad:
        raise SystemExit("FAIL:\n" + "\n".join(bad))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--cxx", default="c++")
    p.add_argument("--headers", required=True)
    a = p.parse_args()
    check_source()
    draw_cpp = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    draw_h = (VK / "vk_draw.h").read_text(encoding="utf-8")
    parts = {
        "@DRAWARGS@": block(draw_h, "struct DrawArgs {") + ";",
        "@INDEXBIND@": block(draw_cpp, "struct IndexBind {"),
        "@SAME@": block((VK / "draw_key.h").read_text(encoding="utf-8"), "bool index_bind_same("),
        "@BIND@": block(draw_cpp, "void bind_index("),
        "@SIZE@": block(draw_cpp, "uint64_t index8_bind_size("),
    }
    text = FIXTURE
    for key, value in parts.items():
        text = text.replace(key, value)
    with tempfile.TemporaryDirectory(prefix="index8-bind-") as tmp:
        cpp = Path(tmp) / "fixture.cpp"
        exe = Path(tmp) / "fixture"
        cpp.write_text(text, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", a.headers, "-I", str(VK), str(cpp), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: tests/test_index8_bind.py")


if __name__ == "__main__":
    main()
