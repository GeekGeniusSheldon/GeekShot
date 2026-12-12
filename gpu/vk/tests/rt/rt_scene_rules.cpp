// Small rules of the ray tracing scene, cut out and run: where the traced sun shadow goes in the light mask
// (channels_default), the mesh draws' count slots given back (MeshSlots), the micromaps at multiples of 256 as the shaders
// reserve them (omm_*), and whether the Ray tracing rows are offered (rt_offered.h).
#include "check.h"
#include "std_all.h"
#include <utility>
#include "gpu/vk/rt_offered.h"

namespace mask {
enum { kAO = 1, kShadow = 2 };
static bool foliage = false;
static bool foliage_traced() { return foliage; }
#include "cut/rt_channels.inc"
}
#include "cut/rt_mesh_slots.inc"
#include "cut/rt_omm_helpers.inc"

TEST_CASE("the traced sun shadow in a where the combine writes a, in g where it does not") {
    enum { KEEP = 0, AO = 1, SHADOW = 3, MIN_SHADOW = 4, ONE = 7 };
    for (const bool f : {true, false}) {
        CAPTURE(f);
        mask::foliage = f;
        int c[4];
        mask::channels_default(3, c, true);   // (a static map: as before)
        CHECK((c[0] == AO && c[1] == (f ? ONE : KEEP) && c[3] == SHADOW));
        mask::channels_default(3, c, false);  // (Hyrule Field, the drawbridge: no static map, the combine writes r and g)
        CHECK((c[3] == KEEP && c[1] == (f ? SHADOW : MIN_SHADOW)));
        mask::channels_default(1, c, false);  // (AO alone)
        CHECK((c[0] == AO && c[1] == KEEP && c[2] == KEEP && c[3] == KEEP));
    }
}

TEST_CASE("the mesh draws' count slots are given back and taken again once quiet") {
    static_assert(kMeshSlotWords > 0);
    MeshSlots m;
    uint32_t last = 0, n = 0;
    while (uint32_t s = m.take(1)) last = s, n++;
    CHECK((n == kMeshSlots - 1 && last == kMeshSlots - 1));   // (every slot once)
    m.give(7, 100);
    CHECK(m.take(100 + MeshSlots::kMeshSlotQuiet - 1) == 0);   // (not too soon)
    CHECK(m.take(100 + MeshSlots::kMeshSlotQuiet) == 7);
    CHECK(m.take(1000) == 0);   // (not given twice)
    m.give(0, 1);
    CHECK(m.take(1000) == 0);   // (slot 0 is none)
    MeshSlots session;   // (fifty areas of 300 draws, each letting the last area's go when the next loads)
    std::vector<uint32_t> held;
    uint64_t frame = 0;
    for (int area = 0; area < 50; area++, frame += 600) {
        for (uint32_t s : held) session.give(s, frame);
        held.clear();
        frame += 30;
        for (int i = 0; i < 300; i++) held.push_back(session.take(frame));
        CHECK(std::count(held.begin(), held.end(), 0u) == 0);
    }
}

TEST_CASE("micromaps' data and triangle arrays at multiples of 256, the pooled layout the shader's reservation") {
    for (const uint32_t level : {3u, 4u, 5u})
        for (const uint64_t prims : {1, 2, 3, 7, 31, 32, 33, 63, 64, 65, 100, 255, 256, 257, 1000, 4097, 65536, 100003})
            for (const uint64_t used : {0, 16, 24, 100, 255, 256, 257, 4096, 70000, 1234567}) {
                const uint32_t words = (1u << (2 * level)) / 32;
                const uint64_t start = omm_align(used), data = 0x10000000ull + start, tri = omm_triangles_at(data, prims, words);
                const uint64_t end = start + omm_bytes(prims, words);
                if (data % 256 || tri % 256 || end % 256 || tri < data + prims * words * 4 || 0x10000000ull + end < tri + prims * 8 || start < used)
                    FAIL_CHECK("arena " << level << " " << prims << " " << used);
                // rt_scene_mesh.comp's reservation (uint sums), pc.cap = words * 4 + 8; rt_scene_omm.comp's array
                const uint32_t tris = (uint32_t)prims, base = (uint32_t)used, cap = words * 4 + 8, vbytes = tris * 36u;
                const uint32_t states = (base + vbytes + 255u) & ~255u, sbytes = (tris * (cap - 8u) + 255u) & ~255u;
                const uint32_t send = (states + sbytes + tris * 8u + 255u) & ~255u;
                const uint64_t gpu_tri = (uint64_t)states + ((tris * words * 4u + 255u) & ~255u);
                if (omm_triangles_at(states, tris, words) != gpu_tri || states % 256 || gpu_tri % 256 || (uint64_t)send < gpu_tri + (uint64_t)tris * 8 ||
                    states < base + vbytes)
                    FAIL_CHECK("pool " << level << " " << prims << " " << used);
            }
}

TEST_CASE("the Ray tracing rows: a device that traces and, from NVIDIA, an RTX card") {
    using mkwvk::rt_rows_offered;
    for (const char* rtx : {"NVIDIA GeForce RTX 3090", "Quadro RTX 5000", "NVIDIA RTX A4000", "NVIDIA TITAN RTX"}) CHECK(rt_rows_offered(true, 0x10de, rtx));
    for (const char* not_rtx : {"NVIDIA GeForce GTX 1660 SUPER", "NVIDIA GeForce GTX 1080 Ti", "NVIDIA TITAN Xp", "NVIDIA TITAN V", "Quadro P4000", "NVIDIA T1000"})
        CHECK_FALSE(rt_rows_offered(true, 0x10de, not_rtx));
    CHECK(rt_rows_offered(true, 0x1002, "AMD Radeon RX 6800 XT (RADV NAVI21)"));
    CHECK(rt_rows_offered(true, 0x1002, "AMD Custom GPU 0405 (RADV VANGOGH)"));
    CHECK(rt_rows_offered(true, 0x8086, "Intel(R) Arc(TM) A770 Graphics"));
    CHECK_FALSE(rt_rows_offered(false, 0x10de, "NVIDIA GeForce RTX 4090"));
    CHECK(rt_rows_offered(true, 0x10de, nullptr));
}
