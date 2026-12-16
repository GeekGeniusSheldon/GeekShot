// RX_VK_RECORDER_FAST: the compact POD packets, the exact-size ring reservation and its wrap, packets over the inline caps
// (legacy), fast and legacy packets mixed in flight (HOS_AB's flip), R published in batches, 12,500 random commands through
// a 16 KB ring: each against the direct calls on the fake driver.
#include "cut/rec_fast_work.inc"
#include "fake_vk.h"

static rec::DrainingMutex g_replay_mu;

static void emit_all_fast_ops(uint32_t seed, bool do_poison) {
    const VkCommandBuffer cb = H<VkCommandBuffer>(0x100 + (seed & 3));
    const VkPipelineLayout lay = H<VkPipelineLayout>(0x300);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, H<VkPipeline>(0x800 + seed));
    vkCmdDraw(cb, 3 + seed, 1, 0, seed);
    vkCmdDrawIndexed(cb, 36 + seed, 2, 1, -(int32_t)(seed & 15), 4);
    vkCmdDrawMeshTasksEXT(cb, 4, 2, 1);
    vkCmdBindIndexBuffer(cb, H<VkBuffer>(0xB100 + seed), 128 + seed * 4, VK_INDEX_TYPE_UINT32);
    vkCmdSetDepthTestEnable(cb, seed & 1);
    vkCmdSetDepthWriteEnable(cb, (seed >> 1) & 1);
    vkCmdSetCullMode(cb, VK_CULL_MODE_BACK_BIT);
    vkCmdSetFrontFace(cb, VK_FRONT_FACE_CLOCKWISE);
    vkCmdSetPrimitiveTopology(cb, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
    vkCmdSetPrimitiveRestartEnable(cb, (seed >> 2) & 1);
    vkCmdSetStencilTestEnable(cb, (seed >> 3) & 1);
    float blend[4] = {0.1f + seed, 0.2f, 0.3f, 0.4f};
    vkCmdSetBlendConstants(cb, blend);
    vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, 7 + seed);
    vkCmdSetDepthBias(cb, 1.25f, 0.0f, -0.5f);
    vkCmdSetDepthBiasEnable(cb, VK_TRUE);
    vkCmdSetDepthBoundsTestEnable(cb, VK_FALSE);
    vkCmdSetRasterizerDiscardEnable(cb, VK_FALSE);
    uint8_t pc[256];   // (0, small and the inline cap)
    for (int i = 0; i < 256; i++) pc[i] = (uint8_t)(i + seed);
    vkCmdPushConstants(cb, lay, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 0, pc);
    vkCmdPushConstants(cb, lay, VK_SHADER_STAGE_ALL_GRAPHICS, 16, 64, pc);
    vkCmdPushConstants(cb, lay, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 256, pc);
    VkBuffer vbs[16];
    VkDeviceSize offs[16], szs[16], strs[16];
    for (int i = 0; i < 16; i++) vbs[i] = H<VkBuffer>(0x9000 + i + seed), offs[i] = 64ull * i, szs[i] = 1024 + i, strs[i] = 16 + i;
    vkCmdBindVertexBuffers2(cb, 0, 16, vbs, offs, szs, strs);
    vkCmdBindVertexBuffers2(cb, 2, 3, vbs, offs, nullptr, nullptr);
    vkCmdBindVertexBuffers2(cb, 0, 0, nullptr, nullptr, nullptr, nullptr);
    VkViewport vps[16];
    VkRect2D scs[16];
    for (int i = 0; i < 16; i++) vps[i] = {(float)i, (float)seed, 1280.0f, 720.0f, 0.0f, 1.0f}, scs[i] = {{i, (int32_t)seed}, {640u, 360u}};
    vkCmdSetViewportWithCount(cb, 1, vps);
    vkCmdSetViewportWithCount(cb, 16, vps);
    vkCmdSetScissorWithCount(cb, 1, scs);
    vkCmdSetScissorWithCount(cb, 16, scs);
    VkBool32 en[8];
    VkColorComponentFlags wm[8];
    for (int i = 0; i < 8; i++) en[i] = (i + seed) & 1, wm[i] = 0xF >> (i & 3);
    vkCmdSetColorBlendEnableEXT(cb, 0, 8, en);
    vkCmdSetColorWriteMaskEXT(cb, 0, 8, wm);
    VkDescriptorBufferInfo dbuf[2] = {{H<VkBuffer>(0xA100 + seed), 64, 256}, {H<VkBuffer>(0xA200 + seed), 128, 512}};
    VkDescriptorImageInfo dimg[2] = {{H<VkSampler>(0xC100 + seed), H<VkImageView>(0xD100 + seed), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                     {VK_NULL_HANDLE, H<VkImageView>(0xD200 + seed), VK_IMAGE_LAYOUT_GENERAL}};
    VkBufferView dtex = H<VkBufferView>(0xE100 + seed);
    VkWriteDescriptorSet dws[4]{};
    dws[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE, 0, 0, 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, dbuf, nullptr};
    dws[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &dimg[0], nullptr, nullptr};
    dws[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &dimg[1], nullptr, nullptr};
    dws[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE, 3, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, nullptr, nullptr, &dtex};
    vkCmdPushDescriptorSetKHR(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, lay, 0, 4, dws);
    uint8_t tpl_bytes[32];
    for (int i = 0; i < 32; i++) tpl_bytes[i] = (uint8_t)(0x30 + i + seed);
    rec::g_template_bytes = sizeof tpl_bytes;
    vkCmdPushDescriptorSetWithTemplateKHR(cb, H<VkDescriptorUpdateTemplate>(0x5500 + (seed & 7)), lay, 0, tpl_bytes);
    rec::g_template_bytes = 0;
    if (do_poison) poison(blend, 4), poison(pc, 256), poison(vbs, 16), poison(offs, 16), poison(szs, 16), poison(strs, 16),
                   poison(vps, 16), poison(scs, 16), poison(en, 8), poison(wm, 8), poison(dbuf, 2), poison(dimg, 2),
                   poison(&dtex), poison(dws, 4), poison(tpl_bytes, sizeof tpl_bytes);
}
static void emit_over_cap_and_cold(uint32_t seed, bool do_poison) {   // (over the caps: legacy packets)
    const VkCommandBuffer cb = H<VkCommandBuffer>(0x100);
    uint8_t pc[320];
    for (size_t i = 0; i < sizeof pc; i++) pc[i] = (uint8_t)(i * 3 + seed);
    vkCmdPushConstants(cb, H<VkPipelineLayout>(0x300), VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof pc, pc);
    VkBuffer vbs[17];
    VkDeviceSize offs[17], szs[17], strs[17];
    for (int i = 0; i < 17; i++) vbs[i] = H<VkBuffer>(0x9500 + i), offs[i] = i * 8ull, szs[i] = 512, strs[i] = 32;
    vkCmdBindVertexBuffers2(cb, 0, 17, vbs, offs, szs, strs);
    VkViewport vps[17]{};
    VkRect2D scs[17]{};
    for (int i = 0; i < 17; i++) vps[i] = {(float)i, 0, 100, 100, 0, 1}, scs[i] = {{i, 0}, {100, 100}};
    vkCmdSetViewportWithCount(cb, 17, vps);
    vkCmdSetScissorWithCount(cb, 17, scs);
    VkBool32 en[9]{};
    VkColorComponentFlags wm[9]{};
    for (int i = 0; i < 9; i++) en[i] = i & 1, wm[i] = 0xF;
    vkCmdSetColorBlendEnableEXT(cb, 0, 9, en);
    vkCmdSetColorWriteMaskEXT(cb, 0, 9, wm);
    VkDescriptorBufferInfo big_bi[17]{};
    VkWriteDescriptorSet big_ws[17]{};
    for (int i = 0; i < 17; i++) {
        big_bi[i] = {H<VkBuffer>(0xA500 + i), (VkDeviceSize)i * 16, 64};
        big_ws[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE, (uint32_t)i, 0, 1,
                     VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &big_bi[i], nullptr};
    }
    vkCmdPushDescriptorSetKHR(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, H<VkPipelineLayout>(0x300), 0, 17, big_ws);
    vkCmdSetLineWidth(cb, 2.5f);
    vkCmdFillBuffer(cb, H<VkBuffer>(0xE001), 0, 64, 0x12345678u);
    VkViewport vp{0, 0, 800, 600, 0, 1};
    vkCmdSetViewport(cb, 0, 1, &vp);
    if (do_poison) poison(pc, sizeof pc), poison(vbs, 17), poison(offs, 17), poison(szs, 17), poison(strs, 17), poison(vps, 17),
                   poison(scs, 17), poison(en, 9), poison(wm, 9), poison(big_bi, 17), poison(big_ws, 17), poison(&vp);
}
/// what f(true) gives the driver on the recorder thread against what f(false) gives it directly
template <class F>
static void same_threaded(const char* what, F f) {
    rec::set_mode(rec::OFF);
    g_log.clear();
    f(false);
    const std::vector<Call> ref = g_log;
    rec::set_mode(rec::THREAD);
    g_log.clear();
    {
        std::lock_guard lk(g_replay_mu);
        f(true);
    }
    rec::set_mode(rec::OFF);
    compare(what, ref, g_log);
}

TEST_CASE("RX_VK_RECORDER_FAST=0 read from the environment") {
    std::string out;
    CHECK(in_child([] {
              ScopedEnv a("RX_VK_RECORDER", "thread"), b("RX_VK_RECORDER_FAST", "0");
              return rec::mode() == rec::THREAD && !rec::g_fast.load() ? 0 : 1;
          }, &out) == 0);
}

TEST_CASE("the fast packets") {
    rec::g_stats_log = false;
    SUBCASE("vk_work.h's call count only when on") {
        mkwvk::call_counts[mkwvk::CK_BindPipeline] = 0;
        for (const bool on : {false, true}) {
            mkwvk::g_call_count_on = on;
            vkCmdBindPipeline(H<VkCommandBuffer>(0x100), VK_PIPELINE_BIND_POINT_GRAPHICS, H<VkPipeline>(0x800));
        }
        mkwvk::g_call_count_on = false;
        CHECK(mkwvk::call_counts[mkwvk::CK_BindPipeline].load() == 1);
    }
    SUBCASE("fast and over the caps, packets poisoned once run") {
        rec::g_poison = true, rec::g_fast = true;
        same_threaded("fast_and_overcap", [](bool t) { emit_all_fast_ops(1, t), emit_over_cap_and_cold(1, t); });
        rec::g_poison = false;
    }
    SUBCASE("exact-size reservation and the ring's wrap") {
        rec::g_rec.stop();
        const size_t saved_bytes = rec::g_ring_bytes, saved_room = rec::g_ring_room;
        rec::g_ring_bytes = 4096, rec::g_ring_room = 1024;
        rec::g_fast = true;
        rec::set_mode(rec::THREAD);
        {
            std::lock_guard lk(g_replay_mu);
            vkCmdDraw(H<VkCommandBuffer>(0x100), 1, 1, 0, 0);   // (the recorder started)
        }
        const uint64_t cap = rec::g_rec.cap;
        const auto at_tail = [&](uint64_t tail) {   // (the ring's next write `tail` bytes before its end)
            const uint64_t pos = ((rec::g_rec.W.load() + cap - 1) & ~(cap - 1)) + cap - tail;
            rec::g_rec.stop();
            rec::g_rec.W.store(pos), rec::g_rec.R.store(pos);
            std::lock_guard lk(g_replay_mu);
            REQUIRE(rec::g_rec.start());
        };
        const auto draw = [](bool) { vkCmdDraw(H<VkCommandBuffer>(0x100), 10, 20, 30, 40); };
        rec::set_mode(rec::OFF);
        g_log.clear();
        draw(false);
        const std::vector<Call> ref1 = g_log;
        rec::set_mode(rec::THREAD);
        at_tail(128);   // (128 left, less than the room: a 64-byte draw fits without a wrap)
        g_log.clear();
        {
            std::lock_guard lk(g_replay_mu);
            const uint64_t w0 = rec::g_rec.w;
            draw(true);
            CHECK(rec::g_rec.w - w0 == 64);
        }
        compare("exact size, no wrap", ref1, g_log);
        const auto three = [](bool) {   // (48 bytes, 64, 48)
            vkCmdSetDepthTestEnable(H<VkCommandBuffer>(0x100), VK_TRUE);
            vkCmdDraw(H<VkCommandBuffer>(0x100), 11, 22, 33, 44);
            vkCmdSetDepthTestEnable(H<VkCommandBuffer>(0x100), VK_FALSE);
        };
        rec::set_mode(rec::OFF);
        g_log.clear();
        three(false);
        const std::vector<Call> ref_wrap = g_log;
        for (const uint64_t tail : {48u, 32u, 16u}) {   // (an exact fit; a wrap marker; too little for a marker)
            CAPTURE(tail);
            rec::set_mode(rec::THREAD);
            at_tail(tail);
            g_log.clear();
            {
                std::lock_guard lk(g_replay_mu);
                three(true);
            }
            compare("wrap boundary", ref_wrap, g_log);
        }
        rec::g_rec.stop();
        rec::g_ring_room = 128;   // (a packet bigger than the room: made directly)
        const uint64_t d0 = rec::g_rec.direct.load();
        {
            std::lock_guard lk(g_replay_mu);
            uint8_t pc[256]{};
            vkCmdPushConstants(H<VkCommandBuffer>(0x100), H<VkPipelineLayout>(0x300), VK_SHADER_STAGE_VERTEX_BIT, 0, 256, pc);
        }
        CHECK(rec::g_rec.direct.load() - d0 == 1);
        rec::g_rec.stop();
        rec::set_mode(rec::OFF);
        rec::g_ring_bytes = saved_bytes, rec::g_ring_room = saved_room;
    }
    SUBCASE("fast and legacy packets mixed in flight, R published in batches, by part") {
        rec::g_rec.stop();
        const size_t saved_bytes = rec::g_ring_bytes, saved_room = rec::g_ring_room;
        rec::g_ring_bytes = size_t(1) << 20, rec::g_ring_room = size_t(80) << 10;
        rec::g_parts = true;
        rec::set_mode(rec::OFF);
        g_log.clear();
        for (int b = 0; b < 8; b++) {
            for (int i = 0; i < 200; i++) emit_all_fast_ops((uint32_t)(b * 200 + i), false);
            emit_over_cap_and_cold((uint32_t)b, false);
        }
        const std::vector<Call> ref = g_log;
        rec::set_mode(rec::THREAD);
        g_log.clear();
        uint64_t last = 0;
        {
            std::lock_guard lk(g_replay_mu);
            for (int b = 0; b < 8; b++) {
                rec::g_fast.store((b & 1) == 0, std::memory_order_relaxed);   // (HOS_AB's flip at each recording)
                for (int i = 0; i < 200; i++) emit_all_fast_ops((uint32_t)(b * 200 + i), true);
                emit_over_cap_and_cold((uint32_t)b, true);
                last = rec::post_part([] {});
                REQUIRE(last);
            }
        }
        CHECK(rec::wait_part(last));
        {
            std::lock_guard lk(g_replay_mu);
            rec::boundary(rec::B_vkDeviceWaitIdle);
            CHECK(rec::g_rec.R.load(std::memory_order_acquire) == rec::g_rec.w);
        }
        compare("mixed fast and legacy, batched R", ref, g_log);
        rec::g_rec.stop();
        rec::g_parts = false, rec::g_fast = true;
        rec::set_mode(rec::OFF);
        rec::g_ring_bytes = saved_bytes, rec::g_ring_room = saved_room;
    }
    SUBCASE("12,500 random commands through a 16 KB ring, the encoding flipped mid-stream") {
        rec::g_rec.stop();
        const size_t saved_bytes = rec::g_ring_bytes, saved_room = rec::g_ring_room;
        rec::g_ring_bytes = 16384, rec::g_ring_room = 4096;
        same_threaded("random", [](bool threaded) {
            uint64_t rng = 0x9E3779B97F4A7C15ull;
            const auto next32 = [&]() -> uint32_t {
                rng ^= rng >> 12, rng ^= rng << 25, rng ^= rng >> 27;
                return (uint32_t)((rng * 0x2545F4914F6CDD1Dull) >> 32);
            };
            for (int step = 0; step < 12500; step++) {
                const uint32_t flip = step % 137 == 0 ? next32() : 0;
                if (threaded && step % 137 == 0) rec::g_fast.store((flip & 1) != 0, std::memory_order_relaxed);
                const VkCommandBuffer cb = H<VkCommandBuffer>(0x100 + (next32() & 3));
                const uint32_t kind = next32() % 26, s = next32();
                uint8_t pc[300];
                VkBuffer b[18];
                VkDeviceSize o[18], sz[18], st[18];
                VkViewport vp[17];
                VkRect2D sc[17];
                VkBool32 en[9];
                VkColorComponentFlags wm[9];
                float bl[4] = {(float)(s & 7), 0.5f, 0.25f, 1.0f};
                switch (kind) {
                case 0: vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, H<VkPipeline>(0x800 + (s & 31))); break;
                case 1: vkCmdDraw(cb, s & 255, (s >> 8) & 7, s >> 16, s & 15); break;
                case 2: vkCmdDrawIndexed(cb, s & 1023, 1, s & 7, (int32_t)(s & 31) - 16, s & 3); break;
                case 3: vkCmdDrawMeshTasksEXT(cb, (s & 7) + 1, 1, 1); break;
                case 4: vkCmdBindIndexBuffer(cb, H<VkBuffer>(0xB000 + (s & 7)), (s & 63) * 4, (s & 1) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32); break;
                case 5: vkCmdSetDepthTestEnable(cb, s & 1); break;
                case 6: vkCmdSetDepthWriteEnable(cb, s & 1); break;
                case 7: vkCmdSetCullMode(cb, s & 3); break;
                case 8: vkCmdSetFrontFace(cb, (VkFrontFace)(s & 1)); break;
                case 9: vkCmdSetPrimitiveTopology(cb, (VkPrimitiveTopology)(s % 5)); break;
                case 10: vkCmdSetPrimitiveRestartEnable(cb, s & 1); break;
                case 11: vkCmdSetStencilTestEnable(cb, s & 1); break;
                case 12: vkCmdSetBlendConstants(cb, bl); break;
                case 13: vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_BIT, s & 255); break;
                case 14: vkCmdSetDepthBias(cb, 1.0f, 0.0f, (float)(s & 15)); break;
                case 15: vkCmdSetDepthBiasEnable(cb, s & 1); break;
                case 16: vkCmdSetDepthBoundsTestEnable(cb, s & 1); break;
                case 17: vkCmdSetRasterizerDiscardEnable(cb, s & 1); break;
                case 18:   // (0..256 fast, 257..289 legacy)
                    for (uint32_t i = 0; i < s % 290; i++) pc[i] = (uint8_t)(i ^ s);
                    vkCmdPushConstants(cb, H<VkPipelineLayout>(0x300), VK_SHADER_STAGE_ALL_GRAPHICS, 0, s % 290, pc);
                    break;
                case 19:   // (0..16 fast, 17 legacy)
                    for (uint32_t i = 0; i < s % 18; i++) b[i] = H<VkBuffer>(0x9000 + i), o[i] = i * 8ull, sz[i] = 1024, st[i] = 16;
                    vkCmdBindVertexBuffers2(cb, 0, s % 18, b, o, (s & 32) ? sz : nullptr, (s & 64) ? st : nullptr);
                    break;
                case 20:
                    for (uint32_t i = 0; i < s % 17 + 1; i++) vp[i] = {(float)i, 0, 1280, 720, 0, 1};
                    vkCmdSetViewportWithCount(cb, s % 17 + 1, vp);
                    break;
                case 21:
                    for (uint32_t i = 0; i < s % 17 + 1; i++) sc[i] = {{(int32_t)i, 0}, {1280, 720}};
                    vkCmdSetScissorWithCount(cb, s % 17 + 1, sc);
                    break;
                case 22:
                    for (uint32_t i = 0; i < s % 9 + 1; i++) en[i] = (i + s) & 1;
                    vkCmdSetColorBlendEnableEXT(cb, 0, s % 9 + 1, en);
                    break;
                case 23:
                    for (uint32_t i = 0; i < s % 9 + 1; i++) wm[i] = 0xF;
                    vkCmdSetColorWriteMaskEXT(cb, 0, s % 9 + 1, wm);
                    break;
                case 24: vkCmdSetLineWidth(cb, 1.0f + (float)(s & 3)); break;
                default: vkCmdFillBuffer(cb, H<VkBuffer>(0xE001), 0, 16, s); break;
                }
                if (threaded) poison(pc, 300), poison(b, 18), poison(o, 18), poison(sz, 18), poison(st, 18), poison(vp, 17),
                              poison(sc, 17), poison(en, 9), poison(wm, 9), poison(bl, 4);
            }
        });
        rec::g_rec.stop();
        rec::g_fast = true;
        rec::g_ring_bytes = saved_bytes, rec::g_ring_room = saved_room;
    }
}
