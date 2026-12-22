// RX_VK_RECORDER's packets (vk_recorder.h through vk_work.h) against the fake driver: a frame of the renderer's calls made
// direct, packed (sync), held (defer) and run by the recorder thread, the caller's memory poisoned after each call, must
// reach the driver as the same bytes; the defer lifecycle, budgets and allocation failures; the recorder thread's waits,
// backpressure, teardown and status reads, held at each point the producer must wait for it (a gate, not a timer).
#include "cut/rec_sync_work.inc"
#include "fake_vk.h"
namespace mkwvk::rt {
#include "cut/rec_sync_xfb_capture.inc"
} // namespace mkwvk::rt

// ---- the arena's aligned blocks: counted (a block lost is a leak), the Nth made to fail
static std::atomic<long> g_aligned_live{0}, g_aligned_calls{0}, g_fail_nth{0};
static bool aligned_fails() { return g_fail_nth && ++g_aligned_calls == g_fail_nth; }
static void* aligned_get(size_t n, std::align_val_t al) {
    void* p = nullptr;
    if (posix_memalign(&p, (size_t)al, n)) p = nullptr;
    if (p) g_aligned_live++;
    return p;
}
static void aligned_put(void* p) {
    if (p) g_aligned_live--, free(p);
}
void* operator new(size_t n, std::align_val_t al) {
    void* p = aligned_fails() ? nullptr : aligned_get(n, al);
    if (!p) throw std::bad_alloc();
    return p;
}
void* operator new[](size_t n, std::align_val_t al) { return operator new(n, al); }
void* operator new(size_t n, std::align_val_t al, const std::nothrow_t&) noexcept { return aligned_fails() ? nullptr : aligned_get(n, al); }
void* operator new[](size_t n, std::align_val_t al, const std::nothrow_t&) noexcept { return aligned_fails() ? nullptr : aligned_get(n, al); }
void operator delete(void* p, std::align_val_t) noexcept { aligned_put(p); }
void operator delete[](void* p, std::align_val_t) noexcept { aligned_put(p); }
void operator delete(void* p, size_t, std::align_val_t) noexcept { aligned_put(p); }
void operator delete[](void* p, size_t, std::align_val_t) noexcept { aligned_put(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { aligned_put(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { aligned_put(p); }

// ---- the renderer's shapes of argument storage; with g_mutate the caller poisons them right after each call
static bool g_mutate = false;
template <class T>
static void poison(std::vector<T>& v) {
    if (!v.empty()) poison(v.data(), v.size());
    v.clear();
}
constexpr uint32_t kPushSize = 96;
struct DescriptorWrites {   // (vk_draw.cpp's thread-local dw: the writes point into the info vectors)
    std::vector<VkWriteDescriptorSet> writes;
    std::vector<VkDescriptorBufferInfo> bufs;
    std::vector<VkDescriptorImageInfo> imgs;
    std::vector<VkBufferView> views;
    void reset() {
        writes.clear(), bufs.clear(), imgs.clear(), views.clear();
        bufs.reserve(64), imgs.reserve(64), views.reserve(64);
    }
    void after_call() {
        if (g_mutate) poison(writes), poison(bufs), poison(imgs), poison(views);
    }
};
static thread_local DescriptorWrites dw;
static VkWriteDescriptorSet write(uint32_t binding, VkDescriptorType t, uint32_t count) {
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstBinding = binding, w.descriptorType = t, w.descriptorCount = count;
    return w;
}
static void build_graphics(int d) {
    dw.reset();
    for (uint32_t i = 0; i < 3; i++) {
        dw.bufs.push_back({H<VkBuffer>(0xB000 + d * 16 + i), 256ull * i + d, 64ull + i});
        VkWriteDescriptorSet w = write(i, i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1);
        w.pBufferInfo = &dw.bufs.back();
        if (i == 1) w.pImageInfo = (const VkDescriptorImageInfo*)(uintptr_t)0xCDCDCDCDCDCDCDCDull;   // (ignored for a buffer)
        dw.writes.push_back(w);
    }
    for (uint32_t i = 0; i < 4; i++) {
        dw.imgs.push_back({H<VkSampler>(0x5000 + i), H<VkImageView>(0x6000 + d * 16 + i), VK_IMAGE_LAYOUT_GENERAL});
        VkWriteDescriptorSet w = write(3 + i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1);
        w.pImageInfo = &dw.imgs.back();
        dw.writes.push_back(w);
    }
    const size_t at = dw.imgs.size();
    dw.imgs.push_back({VK_NULL_HANDLE, H<VkImageView>(0x6100 + d), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
    dw.imgs.push_back({VK_NULL_HANDLE, H<VkImageView>(0x6200 + d), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
    VkWriteDescriptorSet arr = write(7, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2);
    arr.pImageInfo = &dw.imgs[at];
    dw.writes.push_back(arr);
    dw.views.push_back(H<VkBufferView>(0x7000 + d));
    VkWriteDescriptorSet tb = write(8, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1);
    tb.pTexelBufferView = &dw.views.back();
    dw.writes.push_back(tb);
}
static void push_constants(VkCommandBuffer cmd, VkPipelineLayout layout, int d) {
    uint8_t data[kPushSize]{};
    for (uint32_t i = 0; i < kPushSize; i++) data[i] = (uint8_t)(i * 7 + d);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_ALL_GRAPHICS, 0, kPushSize, data);
    if (g_mutate) poison(data, kPushSize);
    uint64_t f = 0x1000ull + d;
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_ALL_GRAPHICS, 80, 8, &f);
    if (g_mutate) poison(&f);
}
struct DynState {
    VkViewport vp;
    VkRect2D sc;
    float blend[4];
    VkBool32 en[8];
    VkColorBlendEquationEXT eq[8];
    VkColorComponentFlags wm[8];
};
static void dynamic_state(VkCommandBuffer cmd, int d) {
    DynState s{};
    s.vp = {0, (float)d, 1280, 720, 0, 1};
    s.sc = {{0, d}, {1280, 720}};
    for (int i = 0; i < 4; i++) s.blend[i] = 0.25f * i + d;
    for (uint32_t i = 0; i < 8; i++) {
        s.en[i] = (i + d) & 1;
        s.eq[i] = {VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, (VkBlendOp)(i % 3)};
        s.wm[i] = 0xF >> (i & 3);
    }
    vkCmdSetViewportWithCount(cmd, 1, &s.vp);
    vkCmdSetScissorWithCount(cmd, 1, &s.sc);
    vkCmdSetBlendConstants(cmd, s.blend);
    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_BIT, 1 + d);
    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_BACK_BIT, 2 + d);
    vkCmdSetStencilCompareMask(cmd, VK_STENCIL_FACE_FRONT_BIT, 0xFF);
    vkCmdSetStencilWriteMask(cmd, VK_STENCIL_FACE_BACK_BIT, 0x0F);
    vkCmdSetStencilOp(cmd, VK_STENCIL_FACE_FRONT_BIT, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_INCREMENT_AND_CLAMP, VK_COMPARE_OP_LESS_OR_EQUAL);
    vkCmdSetDepthBias(cmd, 1.5f, 0.0f, -2.0f + d);
    vkCmdSetDepthBiasEnable(cmd, VK_TRUE);
    if (d == 0) vkCmdSetLineWidth(cmd, 1.0f), vkCmdSetDepthBoundsTestEnable(cmd, VK_FALSE);
    vkCmdSetCullMode(cmd, VK_CULL_MODE_BACK_BIT);
    vkCmdSetFrontFace(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    vkCmdSetPrimitiveTopology(cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    vkCmdSetPrimitiveRestartEnable(cmd, VK_FALSE);
    vkCmdSetDepthTestEnable(cmd, VK_TRUE);
    vkCmdSetDepthWriteEnable(cmd, d & 1);
    vkCmdSetDepthCompareOp(cmd, VK_COMPARE_OP_GREATER);
    vkCmdSetStencilTestEnable(cmd, VK_FALSE);
    vkCmdSetRasterizerDiscardEnable(cmd, VK_FALSE);
    vkCmdSetPolygonModeEXT(cmd, VK_POLYGON_MODE_FILL);
    vkCmdSetDepthClampEnableEXT(cmd, VK_FALSE);
    vkCmdSetAlphaToCoverageEnableEXT(cmd, d == 2);
    vkCmdSetColorBlendEnableEXT(cmd, 0, 3, s.en);
    vkCmdSetColorBlendEquationEXT(cmd, 0, 3, s.eq);
    vkCmdSetColorWriteMaskEXT(cmd, 0, 3, s.wm);
    if (g_mutate) poison(&s);
}
static void vertex_streams(VkCommandBuffer cmd, int d) {
    VkBuffer vbufs[16];
    VkDeviceSize voffs[16], vsizes[16], vstrides[16];
    for (uint32_t i = 0; i < 16; i++) vbufs[i] = H<VkBuffer>(0x9000 + i), voffs[i] = 64ull * i + d, vsizes[i] = 4096 - i, vstrides[i] = 12 + 4 * (i % 3);
    vkCmdBindVertexBuffers2(cmd, 0, 16, vbufs, voffs, vsizes, vstrides);
    if (g_mutate) poison(vbufs, 16), poison(voffs, 16), poison(vsizes, 16), poison(vstrides, 16);
    VkBuffer one = H<VkBuffer>(0x9100 + d);
    VkDeviceSize off = 32;
    vkCmdBindVertexBuffers2(cmd, 3, 1, &one, &off, nullptr, nullptr);   // (null stays null)
    if (g_mutate) poison(&one), poison(&off);
}
static void transform_feedback(VkCommandBuffer cmd) {   // (with counter buffers, which the renderer's captures leave out)
    VkBuffer bufs[2] = {H<VkBuffer>(0x9800), H<VkBuffer>(0x9801)}, counter = H<VkBuffer>(0x9802);
    VkDeviceSize offs[2] = {32, 4096}, sizes[2] = {1600, 640}, at = 16;
    vkCmdBindTransformFeedbackBuffersEXT(cmd, 0, 2, bufs, offs, sizes);
    vkCmdBeginTransformFeedbackEXT(cmd, 0, 1, &counter, &at);
    if (g_mutate) poison(bufs, 2), poison(offs, 2), poison(sizes, 2), poison(&counter), poison(&at);
    vkCmdDraw(cmd, 100, 1, 0, 0);
    counter = H<VkBuffer>(0x9803), at = 24;
    vkCmdEndTransformFeedbackEXT(cmd, 0, 1, &counter, &at);
    if (g_mutate) poison(&counter), poison(&at);
}
static void begin_pass(VkCommandBuffer cmd, int pass) {
    VkRenderingAttachmentInfo ca[8]{}, da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    for (uint32_t i = 0; i < 8; i++) {
        ca[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        ca[i].imageView = H<VkImageView>(0xA000 + pass * 16 + i);
        ca[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        ca[i].loadOp = i ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
        ca[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        ca[i].clearValue.color.float32[0] = 0.5f + i, ca[i].clearValue.color.float32[3] = 1.0f;
    }
    da.imageView = H<VkImageView>(0xA0FF + pass), da.imageLayout = VK_IMAGE_LAYOUT_GENERAL, da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    da.storeOp = VK_ATTACHMENT_STORE_OP_STORE, da.clearValue.depthStencil = {0.0f, 7};
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {1280u + pass, 720}};
    ri.layerCount = 1, ri.colorAttachmentCount = 3, ri.pColorAttachments = ca, ri.pDepthAttachment = &da;
    ri.pStencilAttachment = pass ? &da : nullptr;
    vkCmdBeginRendering(cmd, &ri);
    if (g_mutate) poison(ca, 8), poison(&da), poison(&ri);
}
static void barrier(VkCommandBuffer cmd, int k) {
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    mb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, mb.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, mb.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | k;
    VkBufferMemoryBarrier2 bb[2]{{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2}, {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2}};
    for (int i = 0; i < 2; i++)
        bb[i].buffer = H<VkBuffer>(0xC000 + i), bb[i].offset = 16ull * k, bb[i].size = VK_WHOLE_SIZE,
        bb[i].srcQueueFamilyIndex = bb[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    VkImageMemoryBarrier2 ib[3]{};
    for (int i = 0; i < 3; i++) {
        ib[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        ib[i].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, ib[i].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        ib[i].image = H<VkImage>(0xD000 + i + k);
        ib[i].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1 + (uint32_t)i, 0, VK_REMAINING_ARRAY_LAYERS};
    }
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1, di.pMemoryBarriers = &mb, di.bufferMemoryBarrierCount = 2, di.pBufferMemoryBarriers = bb;
    di.imageMemoryBarrierCount = k ? 3 : 0, di.pImageMemoryBarriers = ib;   // (a count of 0 with a pointer: not read)
    vkCmdPipelineBarrier2(cmd, &di);
    if (g_mutate) poison(&mb), poison(bb, 2), poison(ib, 3), poison(&di);
}
static thread_local std::vector<VkBufferCopy> copies;   // (vk_memory.cpp's mirror copies: a reused vector)
static void copy_runs(VkCommandBuffer up, int k) {
    copies.clear();
    for (int i = 0; i < 5 - k; i++) copies.push_back({4096ull * i, 8192ull * i + k, 256ull + i});
    vkCmdCopyBuffer(up, H<VkBuffer>(0xE000), H<VkBuffer>(0xE001 + k), (uint32_t)copies.size(), copies.data());
    if (g_mutate) poison(copies);
}
static void frame() {   // (every packed call at least once)
    const VkCommandBuffer cmd = H<VkCommandBuffer>(0x100), up = H<VkCommandBuffer>(0x200);
    const VkPipelineLayout layout = H<VkPipelineLayout>(0x300);
    vkCmdResetQueryPool(up, H<VkQueryPool>(0x400), 0, 64);
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, H<VkQueryPool>(0x400), 0);
    copy_runs(up, 0);
    copy_runs(up, 2);
    {
        uint8_t data[64];
        for (int i = 0; i < 64; i++) data[i] = (uint8_t)(255 - i);
        vkCmdUpdateBuffer(up, H<VkBuffer>(0xE100), 128, sizeof data, data);
        if (g_mutate) poison(data, 64);
    }
    vkCmdFillBuffer(cmd, H<VkBuffer>(0xE200), 0, VK_WHOLE_SIZE, 0);
    barrier(cmd, 0);
    for (int pass = 0; pass < 2; pass++) {
        begin_pass(cmd, pass);
        for (int d = 0; d < 3; d++) {
            const int at = pass * 3 + d;
            vkCmdWriteBufferMarkerAMD(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, H<VkBuffer>(0xF000), 8ull * at, 100 + at);
            vkCmdSetCheckpointNV(cmd, (void*)(uintptr_t)(at + 1));
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, H<VkPipeline>(0x800 + at));
            build_graphics(at);
            vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, (uint32_t)dw.writes.size(), dw.writes.data());
            {   // (bind_descriptors' delta: the changed writes in another thread-local vector)
                static thread_local std::vector<VkWriteDescriptorSet> changed;
                changed.clear();
                changed.push_back(dw.writes[0]), changed.push_back(dw.writes[4]), changed.push_back(dw.writes[8]);
                vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, (uint32_t)changed.size(), changed.data());
                if (g_mutate) poison(changed);
            }
            dw.after_call();
            push_constants(cmd, layout, at);
            dynamic_state(cmd, at);
            vertex_streams(cmd, at);
            vkCmdBindIndexBuffer(cmd, H<VkBuffer>(0x9F00), 4ull * at, d ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
            vkCmdBeginQuery(cmd, H<VkQueryPool>(0x401), at, 0);
            switch (at) {
            case 0: vkCmdDrawIndexed(cmd, 36, 1, 0, -4, 0); vkCmdDraw(cmd, 3, 1, 0, 0); break;
            case 1: vkCmdDrawIndirect(cmd, H<VkBuffer>(0x9E00), 16, 4, 16); vkCmdDrawIndexedIndirect(cmd, H<VkBuffer>(0x9E00), 64, 2, 20); break;
            case 2: vkCmdDrawIndirectCount(cmd, H<VkBuffer>(0x9E00), 0, H<VkBuffer>(0x9E01), 4, 8, 16);
                    vkCmdDrawIndexedIndirectCount(cmd, H<VkBuffer>(0x9E00), 0, H<VkBuffer>(0x9E01), 8, 8, 20); break;
            case 3: vkCmdDrawMeshTasksEXT(cmd, 4, 1, 1); break;
            case 4: vkCmdDrawMeshTasksIndirectEXT(cmd, H<VkBuffer>(0x9E02), 12, 3, 12); break;
            default: vkCmdDrawMeshTasksIndirectCountEXT(cmd, H<VkBuffer>(0x9E02), 0, H<VkBuffer>(0x9E01), 12, 5, 12); break;
            }
            vkCmdEndQuery(cmd, H<VkQueryPool>(0x401), at);
            if (!d) transform_feedback(cmd);
        }
        VkClearAttachment ca{VK_IMAGE_ASPECT_COLOR_BIT, 1, {}};
        ca.clearValue.color.uint32[2] = 0xABCD + pass;
        VkClearRect cr{{{0, 0}, {64, 32}}, 0, 1};
        vkCmdClearAttachments(cmd, 1, &ca, 1, &cr);
        VkViewport v{0, 0, 64, 32, 0, 1};
        VkRect2D rect{{0, 0}, {64, 32}};
        vkCmdSetViewport(cmd, 0, 1, &v);
        vkCmdSetScissor(cmd, 0, 1, &rect);
        VkExtent2D fsr_sz{2, 2};
        VkFragmentShadingRateCombinerOpKHR fsr_ops[2] = {
            VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR,
            VK_FRAGMENT_SHADING_RATE_COMBINER_OP_REPLACE_KHR,
        };
        vkCmdSetFragmentShadingRateKHR(cmd, &fsr_sz, fsr_ops);
        if (g_mutate) poison(&ca), poison(&cr), poison(&v), poison(&rect), poison(&fsr_sz), poison(fsr_ops, 2);
        vkCmdEndRendering(cmd);
        barrier(cmd, 1 + pass);
    }
    {   // (a dispatch: storage image, buffer and texel buffer, a template, push constants, sets with dynamic offsets)
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, H<VkPipeline>(0x900));
        VkDescriptorImageInfo ii{VK_NULL_HANDLE, H<VkImageView>(0x6500), VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorBufferInfo bi{H<VkBuffer>(0xB500), 0, VK_WHOLE_SIZE};
        VkBufferView tv = H<VkBufferView>(0x7500);
        VkWriteDescriptorSet w[3] = {write(0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1), write(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1),
                                     write(2, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1)};
        w[0].pImageInfo = &ii, w[1].pBufferInfo = &bi, w[2].pTexelBufferView = &tv;
        vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 3, w);
        if (g_mutate) poison(&ii), poison(&bi), poison(&tv), poison(w, 3);
        uint8_t tdata[32];
        for (int i = 0; i < 32; i++) tdata[i] = (uint8_t)(0x40 + i);
        rec::g_template_bytes = sizeof tdata;
        vkCmdPushDescriptorSetWithTemplateKHR(cmd, H<VkDescriptorUpdateTemplate>(0x5500), layout, 0, tdata);
        rec::g_template_bytes = 0;
        if (g_mutate) poison(tdata, sizeof tdata);
        uint32_t size[3] = {640, 480, 1};
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 12, size);
        if (g_mutate) poison(size, 3);
        vkCmdDispatch(cmd, 80, 60, 1);
        vkCmdDispatchIndirect(cmd, H<VkBuffer>(0x9D00), 48);
        VkDescriptorSet sets[2] = {H<VkDescriptorSet>(0x1100), H<VkDescriptorSet>(0x1101)};
        uint32_t dyn[3] = {256, 512, 768};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 2, sets, 3, dyn);
        if (g_mutate) poison(dyn, 3);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 2, 1, &sets[1], 0, dyn);   // (no dynamic offsets)
        if (g_mutate) poison(sets, 2);
    }
    {   // (texture work: regions and values on the stack)
        VkBufferImageCopy bic[2]{};
        for (int i = 0; i < 2; i++) bic[i] = {1024ull * i, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)i, 0, 1}, {i, 0, 0}, {64u >> i, 64u >> i, 1}};
        vkCmdCopyBufferToImage(up, H<VkBuffer>(0xE300), H<VkImage>(0xD100), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, bic);
        vkCmdCopyImageToBuffer(cmd, H<VkImage>(0xD101), VK_IMAGE_LAYOUT_GENERAL, H<VkBuffer>(0xE301), 1, &bic[1]);
        VkImageCopy ic{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {1, 2, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {3, 4, 0}, {16, 16, 1}};
        vkCmdCopyImage(cmd, H<VkImage>(0xD102), VK_IMAGE_LAYOUT_GENERAL, H<VkImage>(0xD103), VK_IMAGE_LAYOUT_GENERAL, 1, &ic);
        VkImageBlit bl{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {128, 64, 1}}, {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1}, {{0, 0, 0}, {64, 32, 1}}};
        vkCmdBlitImage(cmd, H<VkImage>(0xD104), VK_IMAGE_LAYOUT_GENERAL, H<VkImage>(0xD105), VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_LINEAR);
        VkImageResolve rs{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {1280, 720, 1}};
        vkCmdResolveImage(cmd, H<VkImage>(0xD106), VK_IMAGE_LAYOUT_GENERAL, H<VkImage>(0xD107), VK_IMAGE_LAYOUT_GENERAL, 1, &rs);
        VkClearColorValue col{};
        col.float32[0] = 0.1f, col.float32[1] = 0.2f, col.float32[2] = 0.3f, col.float32[3] = 1.0f;
        VkImageSubresourceRange ranges[2] = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}, {VK_IMAGE_ASPECT_COLOR_BIT, 1, 2, 0, 6}};
        vkCmdClearColorImage(cmd, H<VkImage>(0xD108), VK_IMAGE_LAYOUT_GENERAL, &col, 2, ranges);
        VkClearDepthStencilValue ds{1.0f, 0x55};
        VkImageSubresourceRange dr{VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
        vkCmdClearDepthStencilImage(cmd, H<VkImage>(0xD109), VK_IMAGE_LAYOUT_GENERAL, &ds, 1, &dr);
        if (g_mutate) poison(bic, 2), poison(&ic), poison(&bl), poison(&rs), poison(&col), poison(&ds), poison(&dr), poison(ranges, 2);
    }
    vkCmdCopyQueryPoolResults(cmd, H<VkQueryPool>(0x401), 3, 97, H<VkBuffer>(0xE200), 48, 16, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, H<VkQueryPool>(0x400), 1);
    {   // (longshot, MeshBatch: its segments' secondary command buffers, the array on the stack)
        VkCommandBuffer segs[2] = {H<VkCommandBuffer>(0x700), H<VkCommandBuffer>(0x701)};
        vkCmdExecuteCommands(cmd, 2, segs);
        vkCmdBindIndexBuffer2KHR(cmd, H<VkBuffer>(0x9F01), 256, 4096, VK_INDEX_TYPE_UINT16);   // (longshot: a bound index range)
        if (g_mutate) poison(segs, 2);
    }
}
static void fallbacks() {   // (calls the packer does not take: held packets first, then the direct call)
    const VkCommandBuffer cmd = H<VkCommandBuffer>(0x100);
    vkCmdDraw(cmd, 1, 2, 3, 4);
    VkMemoryBarrier2 next{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.pNext = &next;
    vkCmdPipelineBarrier2(cmd, &di);
    vkCmdDraw(cmd, 5, 6, 7, 8);
    VkWriteDescriptorSet w = write(0, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK, 16);
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, H<VkPipelineLayout>(0x300), 0, 1, &w);
    vkCmdDispatch(cmd, 1, 1, 1);
}

// ---- the lifecycle: a recording's two command buffers (its own and the upload one), as vk_replay.cpp begins and submits them
static const VkDevice kDev = H<VkDevice>(0x50);
static const VkCommandPool kPool = H<VkCommandPool>(0x10), kUpPool = H<VkCommandPool>(0x20), kPoolB = H<VkCommandPool>(0x60);
static const VkCommandBuffer kCmd = H<VkCommandBuffer>(0x100), kUp = H<VkCommandBuffer>(0x200), kCmdB = H<VkCommandBuffer>(0x300);
static rec::DrainingMutex g_replay_mu;
static void lifecycle_reset() {
    g_state.clear(), g_violations = 0, g_violation.clear();
    gpu_reset();
    g_pool_of = {{0x100, 0x10}, {0x200, 0x20}, {0x300, 0x60}};
}
static void begin_cb(VkCommandBuffer cb, VkCommandBufferUsageFlags f = 0) {
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = f;
    vkBeginCommandBuffer(cb, &bi);
}
static void recording_begin() {
    vkResetCommandPool(kDev, kPool, 0);
    vkResetCommandPool(kDev, kUpPool, 0);
    begin_cb(kCmd, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
    begin_cb(kUp, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
}
static void submit(const VkCommandBuffer* cbs, uint32_t n, VkFence fence) {
    VkCommandBufferSubmitInfo cbi[2]{{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}};
    for (uint32_t i = 0; i < n; i++) cbi[i].commandBuffer = cbs[i];
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.commandBufferInfoCount = n, si.pCommandBufferInfos = cbi;
    vkQueueSubmit2(H<VkQueue>(0x40), 1, &si, fence);
    if (g_mutate) poison(cbi, 2), poison(&si);
    vkWaitForFences(kDev, 1, &fence, VK_TRUE, UINT64_MAX);
}
static void recording_end(int k) {
    hold();   // (the recording's commands in flight at its end)
    vkEndCommandBuffer(kUp);
    vkEndCommandBuffer(kCmd);
    const VkCommandBuffer both[2] = {kUp, kCmd};
    submit(both, 2, H<VkFence>(0x30 + k));
}
static void lifecycle() {
    for (int k = 0; k < 2; k++) {
        recording_begin();
        frame();
        fallbacks();
        frame();
        recording_end(k);
    }
    uint64_t q[2];
    vkGetQueryPoolResults(kDev, H<VkQueryPool>(0x400), 0, 2, sizeof q, q, 8, VK_QUERY_RESULT_64_BIT);
    vkDestroyBuffer(kDev, H<VkBuffer>(0xE000), nullptr);
}
static void big() {   // (past 1 MB of packets held)
    recording_begin();
    for (int i = 0; i < 40; i++) frame();
    recording_end(7);
}
/// A recording begun on one thread under the replay lock and ended on another: with the lock (handoff) or without it
template <bool kLocked>
static void across_threads() {
    std::atomic<int> step{0};
    std::thread other([&] {
        {
            std::lock_guard lk(g_replay_mu);
            recording_begin();
            hold();   // (its commands in flight when it lets the lock go)
            frame();
        }
        step = 1;
        while (step.load() != 2) std::this_thread::yield();
    });
    while (step.load() != 1) std::this_thread::yield();
    if (kLocked) {
        std::lock_guard lk(g_replay_mu);
        frame();
        recording_end(9);
    } else {
        recording_end(11);
    }
    step = 2;
    other.join();
}
static void draws_into(VkCommandBuffer cb, int n, int k) {
    for (int i = 0; i < n; i++) {
        uint32_t pc[4] = {(uint32_t)i, (uint32_t)k, 0xABCD, 7};
        vkCmdPushConstants(cb, H<VkPipelineLayout>(0x300), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof pc, pc);
        if (g_mutate) poison(pc, 4);
        vkCmdDraw(cb, 3, 1, (uint32_t)i, (uint32_t)k);
    }
}
static void two_recordings() {   // (A submitted while B, still recording, has commands in flight)
    recording_begin();
    vkResetCommandPool(kDev, kPoolB, 0);
    begin_cb(kCmdB);
    frame();
    draws_into(kCmdB, 40, 0);
    vkEndCommandBuffer(kUp);
    vkEndCommandBuffer(kCmd);
    hold();
    draws_into(kCmdB, 40, 1);
    const VkCommandBuffer a[2] = {kUp, kCmd};
    submit(a, 2, H<VkFence>(0x31));
    hold();
    draws_into(kCmdB, 40, 2);
    vkEndCommandBuffer(kCmdB);
    submit(&kCmdB, 1, H<VkFence>(0x32));
}
static void reset_while_recording() {   // (the upload pool reset while recording, begun again)
    recording_begin();
    copy_runs(kUp, 0);
    frame();
    hold();
    copy_runs(kUp, 2);
    vkResetCommandPool(kDev, kUpPool, 0);
    begin_cb(kUp);
    copy_runs(kUp, 1);
    recording_end(5);
}
template <int kSeed>
static void oversize() {   // (a 4 KB packet with 2 KB of room: made directly, in its place; seed 7: first, the ring empty)
    recording_begin();
    if (kSeed != 7) draws_into(kCmd, 20, 0);
    std::vector<uint8_t> big(4096);
    for (size_t i = 0; i < big.size(); i++) big[i] = (uint8_t)(i * kSeed);
    vkCmdUpdateBuffer(kUp, H<VkBuffer>(0xE100), 0, big.size(), big.data());
    if (g_mutate) poison(big.data(), big.size());
    draws_into(kCmd, 20, kSeed == 7 ? 2 : 1);
    recording_end(6);
}
static void (*g_at_stop)() = nullptr;
static void teardown() {   // (stopped with frames queued, started again, stopped at vkDestroyDevice)
    recording_begin();
    for (int i = 0; i < 4; i++) frame();
    g_at_stop();
    frame();
    recording_end(12);
    vkDestroyDevice(kDev, nullptr);
}
/// The status reads, with packets in flight (the recorder held until a read waits for it or reaches the driver) and after
/// the submit: each sees what the direct calls see, the submitted work and nothing recorded since
static void status_reads_at(VkFence prev, bool recording) {
    const auto busy = [&] {
        if (recording) g_gate = true, draws_into(kCmd, 3, 7);
    };
    uint64_t v = 0;
    const VkSemaphore sem = H<VkSemaphore>(0x70);
    busy();
    vkGetSemaphoreCounterValue(kDev, sem, &v);
    const uint64_t want = v + 1;
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1, wi.pSemaphores = &sem, wi.pValues = &want;
    busy();
    vkWaitSemaphores(kDev, &wi, 0);
    wi.pValues = &v;
    busy();
    vkWaitSemaphores(kDev, &wi, 0);
    busy();
    vkWaitForFences(kDev, 1, &prev, VK_TRUE, 0);
    busy();
    vmaInvalidateAllocation(nullptr, (VmaAllocation)(uintptr_t)0xE400, 0, 16);
    uint32_t n = 1;
    VkCheckpointDataNV cd{VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV};
    busy();
    vkGetQueueCheckpointDataNV(H<VkQueue>(0x40), &n, &cd);
    VkDeviceFaultCountsEXT fc{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
    busy();
    vkGetDeviceFaultInfoEXT(kDev, &fc, nullptr);
    release();
}
static void status_reads() {
    for (int k = 0; k < 3; k++) {
        recording_begin();
        vkCmdFillBuffer(kCmd, H<VkBuffer>(0xE400), 0, 16, 0x100 + k);
        vkCmdSetCheckpointNV(kCmd, (void*)(uintptr_t)(0x200 + k));
        g_gate = true;   // (the frame's commands in flight at the query read, which is ordered: after them)
        frame();
        uint64_t q[2];
        vkGetQueryPoolResults(kDev, H<VkQueryPool>(0x400), 0, 2, sizeof q, q, 8, VK_QUERY_RESULT_64_BIT);
        frame();
        status_reads_at(H<VkFence>(0x30 + 20 + k - 1), true);
        vkCmdFillBuffer(kCmd, H<VkBuffer>(0xE400), 0, 16, 0x180 + k);
        vkCmdSetCheckpointNV(kCmd, (void*)(uintptr_t)(0x280 + k));
        status_reads_at(H<VkFence>(0x30 + 20 + k), true);
        recording_end(20 + k);
        status_reads_at(H<VkFence>(0x30 + 20 + k), false);
        vkGetQueryPoolResults(kDev, H<VkQueryPool>(0x400), 0, 2, sizeof q, q, 8, VK_QUERY_RESULT_64_BIT);
    }
}
/// A buffer destroyed while an open recording names it (valid: that recording is reset, never submitted). The last copy is
/// left unpublished: only the destruction's boundary publishes it and waits, so a missing boundary is caught every time
static void destroy_recorded() {
    recording_begin();
    frame();
    const bool threaded = rec::mode() == rec::THREAD;
    static uint64_t unpublished_at;
    if (threaded) {   // (drained, restarted at a ring boundary: the copy neither wraps nor fills a publication batch)
        const uint64_t cap = rec::g_rec.cap;
        rec::g_rec.stop();
        unpublished_at = (rec::g_rec.W.load() + cap - 1) & ~(cap - 1);
        rec::g_rec.W.store(unpublished_at), rec::g_rec.R.store(unpublished_at);
        rec::g_thread_start_hook = [] {   // (awake until the first publication: a sleep could make publish() flush the copy)
            while (rec::g_rec.W.load() == unpublished_at) std::this_thread::yield();
        };
    }
    copy_runs(kUp, 0);   // (names 0xE001)
    if (threaded) REQUIRE((rec::g_rec.w > unpublished_at && rec::g_rec.W.load() == unpublished_at));
    vkDestroyBuffer(kDev, H<VkBuffer>(0xE001), nullptr);
    vkResetCommandPool(kDev, kUpPool, 0);
    begin_cb(kUp);
    copy_runs(kUp, 2);
    recording_end(14);
    if (threaded) rec::g_rec.stop(), rec::g_thread_start_hook = nullptr;
}
static int g_stress_frames = 0;
static void stress() {
    recording_begin();
    for (int i = 0; i < g_stress_frames; i++) frame();
    recording_end(13);
}

// ---- runs
static std::vector<Call> run(void (*scenario)(), int mode, bool mutate) {
    rec::set_mode(mode);
    g_mutate = mutate;
    g_log.clear();
    if (mode == rec::THREAD) {   // (the producer holds the replay lock; its unlock waits for the recorder)
        std::lock_guard lk(g_replay_mu);
        scenario();
    } else {
        scenario();
    }
    if (mode == rec::DEFER && scenario == frame) CHECK_MESSAGE(g_log.empty(), "deferred: calls reached the driver before the drain");
    rec::drain();
    rec::set_mode(rec::OFF);
    return g_log;
}
struct Out {
    std::vector<Call> log;
    std::vector<uint64_t> reads;
    std::map<std::string, uint64_t> overlapped;
    int violations = 0;
    std::string violation;
    bool escaped = false;
    uint64_t failures = 0, budget_drains = 0, fallbacks = 0;
    size_t capacity = 0;
    long leaked = 0;
};
/// A scenario with the lifecycle tracked (own_thread: on a thread of its own, its arena's blocks counted against its chunks;
/// held: the recorder held at each point the producer must wait)
static Out run_tracked(void (*scenario)(), int mode, bool mutate, bool own_thread = false, bool lock = true, bool held = false) {
    Out o;
    const auto body = [&] {
        rec::Arena& a = rec::t_arena();
        const uint64_t f0 = a.failures, b0 = a.budget_drains, fb0 = a.fallbacks;
        const long live0 = g_aligned_live.load() - (long)a.nchunks;
        rec::set_mode(mode);
        g_mutate = mutate, g_track = true, g_hold_on = held;
        lifecycle_reset();
        g_log.clear();
        try {
            if (mode == rec::THREAD && lock) {
                std::lock_guard lk(g_replay_mu);
                scenario();
            } else {
                scenario();
            }
        } catch (const std::bad_alloc&) {
            o.escaped = true;
        }
        rec::drain();
        g_track = false, g_hold_on = false;
        release();
        o.log = g_log, o.violations = g_violations, o.violation = g_violation, o.reads = g_reads, o.overlapped = g_reads_overlapped;
        o.failures = a.failures - f0, o.budget_drains = a.budget_drains - b0, o.fallbacks = a.fallbacks - fb0, o.capacity = a.capacity;
        if (own_thread) o.leaked = g_aligned_live.load() - live0 - (long)a.nchunks;
    };
    if (own_thread) std::thread(body).join();
    else body();
    rec::set_mode(rec::OFF);
    return o;
}
static void check_run(const char* what, const std::vector<Call>& ref, const Out& o, const std::vector<uint64_t>* ref_reads = nullptr) {
    INFO(what);
    if (ref_reads) CHECK_MESSAGE(*ref_reads == o.reads, "the status reads saw other values");
    CHECK_MESSAGE(!o.escaped, "an allocation failure escaped a vkCmd*");
    CHECK_MESSAGE(o.violations == 0, o.violation);
    compare(what, ref, o.log);
}
static Out held(void (*scenario)(), bool lock) { return run_tracked(scenario, rec::THREAD, true, false, lock, true); }
static Out direct(void (*scenario)()) { return run_tracked(scenario, rec::OFF, false); }

// ---- the checks. First the ones in a child (before any recorder thread here): the switch, and the recorder's exception
TEST_CASE("RX_VK_RECORDER read as the renderer reads it, its line logged once") {
    static int logs;
    const struct { const char* value; int mode; const char* line; } runs[] = {
        {nullptr, rec::OFF, nullptr}, {"sync", rec::SYNC, nullptr}, {"defer", rec::DEFER, "vk: RX_VK_RECORDER=defer:"},
        {"thread", rec::THREAD, "vk: RX_VK_RECORDER=thread: vkCmd* packed"}};
    for (const auto& r : runs) {
        CAPTURE(r.value ? r.value : "(unset)");
        std::string out;
        CHECK(in_child([&] {
                  ScopedEnv e("RX_VK_RECORDER", r.value);
                  mkwvk::g_on_log = [](const char* l) { logs += !std::strncmp(l, "vk: RX_VK_RECORDER", 18); };
                  const int m = rec::mode(), again = rec::mode();
                  return m == r.mode && again == m && logs == (r.line ? 1 : 0) ? 0 : 1;
              }, &out) == 0);
        if (r.line) CHECK(out.find(std::string("LOG: ") + r.line) != std::string::npos);
    }
}

TEST_CASE("an exception on the recorder thread ends the process loudly") {
    std::string out;
    CHECK(in_child([] {
              rec::set_mode(rec::THREAD);
              std::lock_guard lk(g_replay_mu);
              vkCmdDraw(kCmd, 1, 1, 0, 0);
              g_throw = true;
              vkCmdDraw(kCmd, 2, 1, 0, 0);
              rec::boundary(rec::B_vkEndCommandBuffer);
              return 0;
          }, &out, 30) == 3);
    CHECK(out.find("FATAL: RX_VK_RECORDER=thread") != std::string::npos);
}

TEST_CASE("sync and defer: the driver sees what the direct calls give it") {
    rec::g_parts = false;
    rec::g_stats_log = false;
    const std::vector<Call> ref = run(frame, rec::OFF, false);
    compare("direct, caller memory reused", ref, run(frame, rec::OFF, true));
    rec::t_arena().packets = 0;
    compare("sync, caller memory reused", ref, run(frame, rec::SYNC, true));
    CHECK(rec::t_arena().packets == ref.size());
    CHECK((!rec::t_arena().ci && !rec::t_arena().used));   // (rewound)
    compare("deferred, caller memory poisoned in between", ref, run(frame, rec::DEFER, true));
    CHECK(rec::t_arena().fallbacks == 0);
    compare("fallback order, deferred", run(fallbacks, rec::OFF, false), run(fallbacks, rec::DEFER, false));
    CHECK(rec::t_arena().fallbacks == 2);

    std::set<std::string> seen;   // (every packed call made by the frame)
    for (const Call& c : ref) seen.insert(c.op);
    for (uint32_t op = 0; op < rec::OP_COUNT; op++) CHECK_MESSAGE(seen.count(rec::op_name(op)), "not covered: ", rec::op_name(op));

    const Out lref = direct(lifecycle);
    CHECK_MESSAGE(lref.violations == 0, lref.violation);
    const Out ld = run_tracked(lifecycle, rec::DEFER, true);
    check_run("defer lifecycle", lref.log, ld);
    CHECK(ld.fallbacks == 4);
    check_run("defer handoff", direct(across_threads<true>).log, run_tracked(across_threads<true>, rec::DEFER, true));
    {
        const size_t soft = rec::g_soft_budget;
        rec::g_soft_budget = 2048;
        const Out o = run_tracked(lifecycle, rec::DEFER, true);
        rec::g_soft_budget = soft;
        check_run("defer soft budget 2 KB", lref.log, o);
        CHECK(o.budget_drains > 0);
    }
    const Out bref = direct(big);
    {
        const size_t hard = rec::g_hard_budget;
        rec::g_hard_budget = size_t(1) << 20;
        const Out o = run_tracked(big, rec::DEFER, true, true);
        rec::g_hard_budget = hard;
        check_run("defer hard budget 1 MB", bref.log, o);
        CHECK(o.failures > 0);
        CHECK(o.capacity <= (size_t(1) << 20));
    }
    {
        const long live = g_aligned_live.load();
        g_aligned_calls = 0, g_fail_nth = 2;   // (the second chunk's allocation fails)
        const Out o = run_tracked(big, rec::DEFER, true, true);
        g_fail_nth = 0;
        check_run("defer allocation failure", bref.log, o);
        CHECK(o.failures == 1);
        CHECK(o.leaked == 0);
        CHECK(g_aligned_live.load() == live);
    }
}

TEST_CASE("thread: every vkCmd* run by the recorder thread, in order, waited for where it must be") {
    rec::g_parts = false;
    rec::g_stats_log = false;
    rec::g_poison = true;   // (each packet poisoned once run)
    const std::vector<Call> ref = run(frame, rec::OFF, false);
    {
        const uint64_t c0 = g_cmd_calls, off0 = g_cmd_off_main;
        compare("thread, caller memory poisoned", ref, run(frame, rec::THREAD, true));
        CHECK(g_cmd_calls - c0 == ref.size());
        CHECK(g_cmd_off_main - off0 == ref.size());
    }
    g_delay_ns = 1000;   // (the recorder behind the producer)
    const Out lref = direct(lifecycle);
    const uint64_t fb0 = rec::t_arena().fallbacks;
    check_run("thread lifecycle", lref.log, held(lifecycle, true));
    CHECK(rec::t_arena().fallbacks - fb0 == 4);
    check_run("thread handoff under the replay lock", direct(across_threads<true>).log, held(across_threads<true>, false));
    check_run("thread: a submit while another command buffer records", direct(two_recordings).log, held(two_recordings, true));
    check_run("thread: a pool reset while recording", direct(reset_while_recording).log, held(reset_while_recording, true));
    check_run("thread: the lock let go, the recording ended on another thread", direct(across_threads<false>).log,
              held(across_threads<false>, false));
    {   // (the status reads: unordered()'s made with packets in flight, every other one after them)
        const Out sref = direct(status_reads);
        const Out st = run_tracked(status_reads, rec::THREAD, true);
        check_run("thread status reads", sref.log, st, &sref.reads);
        CHECK(sref.reads.size() >= 60);
        const std::pair<const char*, rec::Bound> calls[] = {
            {"vkGetSemaphoreCounterValue", rec::B_vkGetSemaphoreCounterValue}, {"vkWaitSemaphores", rec::B_vkWaitSemaphores},
            {"vkWaitForFences", rec::B_vkWaitForFences}, {"vmaInvalidateAllocation", rec::B_vmaInvalidateAllocation},
            {"vkGetQueueCheckpointDataNV", rec::B_vkGetQueueCheckpointDataNV}, {"vkGetDeviceFaultInfoEXT", rec::B_vkGetDeviceFaultInfoEXT}};
        for (const auto& [c, b] : calls) {
            CAPTURE(c);
            const auto it = st.overlapped.find(c);
            CHECK((it != st.overlapped.end() && it->second > 0) == rec::unordered(b));
        }
        check_run("thread: a buffer destroyed while a recording names it", direct(destroy_recorded).log,
                  run_tracked(destroy_recorded, rec::THREAD, true));
    }
    {   // (teardown with work queued: stopped and joined, started again lazily, stopped at vkDestroyDevice)
        static size_t at_stop;
        static bool joined;
        g_at_stop = [] { at_stop = g_log.size(); };
        const Out tref = direct(teardown);
        const size_t ref_at = at_stop;
        g_at_stop = [] {
            rec::g_rec.stop();
            std::lock_guard lk(g_log_mu);
            at_stop = g_log.size(), joined = !rec::g_rec.th.joinable();
        };
        const uint64_t want_starts = rec::g_rec.ready.load() ? 1 : 2, starts0 = rec::g_rec.starts.load();
        check_run("thread teardown", tref.log, run_tracked(teardown, rec::THREAD, true));
        CHECK(at_stop == ref_at);
        CHECK(joined);
        CHECK(!rec::g_rec.th.joinable());
        CHECK(rec::g_rec.starts.load() - starts0 == want_starts);
    }
    {   // (an 8 KB ring with 2 KB of room: backpressure, and a packet bigger than its room made directly)
        rec::g_rec.stop();
        const size_t bytes = rec::g_ring_bytes, room = rec::g_ring_room;
        rec::g_ring_bytes = 8192, rec::g_ring_room = 2048;
        const uint64_t full0 = rec::g_rec.wait_n[rec::B_RING_FULL].load(), d0 = rec::g_rec.direct.load();
        check_run("thread, an 8 KB ring", lref.log, run_tracked(lifecycle, rec::THREAD, true));
        CHECK(rec::g_rec.wait_n[rec::B_RING_FULL].load() > full0);
        check_run("thread, a packet bigger than its room", direct(oversize<13>).log, run_tracked(oversize<13>, rec::THREAD, true));
        CHECK(rec::g_rec.direct.load() - d0 == 1);
        rec::g_rec.stop();   // (again first, the ring empty at its start: the room decides, not the ring's free space)
        const uint64_t at = (rec::g_rec.W.load() + 8191) & ~uint64_t(8191);
        rec::g_rec.W.store(at), rec::g_rec.R.store(at);
        const uint64_t d1 = rec::g_rec.direct.load();
        check_run("thread, the same packet first, the ring empty", direct(oversize<7>).log, run_tracked(oversize<7>, rec::THREAD, true));
        CHECK(rec::g_rec.direct.load() - d1 == 1);
        rec::g_rec.stop();
        rec::g_ring_bytes = bytes, rec::g_ring_room = room;
    }
    {   // (no memory for the ring: every call made directly)
        rec::g_rec.stop();
        g_aligned_calls = 0, g_fail_nth = 1;
        const Out o = run_tracked(lifecycle, rec::THREAD, true);
        g_fail_nth = 0;
        check_run("thread, no memory for the ring", lref.log, o);
        CHECK(rec::g_rec.broken.load());
        rec::g_rec.broken = false;
    }
    g_delay_ns = 0;
    {   // (2 x 1e5 packets through a 16 KB ring, each stream hashed against the direct one's)
        rec::g_rec.stop();
        const size_t bytes = rec::g_ring_bytes, room = rec::g_ring_room;
        rec::g_ring_bytes = 16384, rec::g_ring_room = 4096;
        g_stress_frames = (int)(100000 / ref.size()) + 1;
        uint64_t h[3], calls = 0;
        for (int i = 0; i < 3; i++) {
            g_hash_only = true, g_hash = 0xcbf29ce484222325ull;
            const uint64_t c0 = g_cmd_off_main;
            const Out o = run_tracked(stress, i ? rec::THREAD : rec::OFF, i != 0);
            g_hash_only = false;
            h[i] = g_hash;
            CHECK_MESSAGE(o.violations == 0, o.violation);
            if (i) calls += g_cmd_off_main - c0;
        }
        CHECK(h[1] == h[0]);
        CHECK(h[2] == h[0]);
        CHECK(calls >= 200000);
        rec::g_rec.stop();
        rec::g_ring_bytes = bytes, rec::g_ring_room = room;
    }
    rec::g_poison = false;
}

/// A draw captured once more as vk_draw.cpp's motion_capture records it, between vk_rt_scene.cpp's begin and end
static void captured_draw() {
    const VkCommandBuffer cmd = H<VkCommandBuffer>(0x100);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, H<VkPipeline>(0x810));
    vkCmdSetRasterizerDiscardEnable(cmd, VK_TRUE);
    mkwvk::rt::xfb_capture_begin(cmd, H<VkBuffer>(0x9800), 256, 4800);
    vkCmdDrawIndexed(cmd, 300, 1, 6, 0, 0);
    mkwvk::rt::xfb_capture_end(cmd);
    vkCmdSetRasterizerDiscardEnable(cmd, VK_FALSE);
}
TEST_CASE("a captured draw's transform feedback reaches the driver in its place, and the producer waits for none of it") {
    rec::g_parts = false;
    const std::vector<Call> ref = run(captured_draw, rec::OFF, false);
    std::string ops;
    for (const Call& c : ref) ops += c.op + " ";
    CHECK(ops == "vkCmdBindPipeline vkCmdSetRasterizerDiscardEnable vkCmdBindTransformFeedbackBuffersEXT vkCmdBeginTransformFeedbackEXT "
                 "vkCmdDrawIndexed vkCmdEndTransformFeedbackEXT vkCmdSetRasterizerDiscardEnable ");
    compare("captured draw, sync", ref, run(captured_draw, rec::SYNC, false));
    compare("captured draw, deferred", ref, run(captured_draw, rec::DEFER, false));
    for (const bool parts : {false, true}) {   // (parts: the hand-off by part, the game's default)
        rec::g_rec.stop();                     // (a recorder takes g_parts as it starts)
        rec::g_parts = parts;
        rec::set_mode(rec::THREAD);
        g_log.clear();
        g_gate = true;   // (the recorder held at its first call: a producer that waits for it opens the gate)
        bool waited;
        {
            std::lock_guard lk(g_replay_mu);
            captured_draw();
            waited = !g_gate;
            release();
        }
        rec::set_mode(rec::OFF);
        CHECK(rec::g_rec.parts == parts);
        CHECK_MESSAGE(!waited, "the capture waited for the recorder");
        compare(parts ? "captured draw, thread by part" : "captured draw, thread", ref, g_log);
    }
    rec::g_rec.stop();
    rec::g_parts = false;
}

TEST_CASE("B_DIRECT: packed, direct, packed reach the driver in order") {
    rec::g_parts = false;
    const auto order = [](int mode, bool bounded) {
        const VkCommandBuffer cmd = H<VkCommandBuffer>(0x300);
        rec::set_mode(mode);
        g_log.clear();
        // (thread: bounded, each packed call takes 0.3 ms so a missing wait shows; the control: the recorder held until the
        // direct call is made, so the wrong order is certain)
        if (mode == rec::THREAD) bounded ? (void)(g_delay_ns = 300000) : (void)(g_gate = true);
        {
            std::lock_guard lk(g_replay_mu);
            vkCmdSetLineWidth(cmd, 1.0f);
            vkCmdSetLineWidth(cmd, 2.0f);
            if (bounded) rec::boundary(rec::B_DIRECT);
            fake_vkCmdSetLineWidth(cmd, 9.0f);   // (opaque: not through vk_work.h)
            release();
            vkCmdSetLineWidth(cmd, 3.0f);
        }
        rec::drain();
        g_delay_ns = 0;
        std::string seq;
        for (const Call& c : g_log) {
            float v;
            std::memcpy(&v, c.bytes.data() + c.bytes.size() - sizeof v, sizeof v);
            seq += (char)('0' + (int)v);
        }
        rec::set_mode(rec::OFF);
        return seq;
    };
    for (const int mode : {(int)rec::DEFER, (int)rec::THREAD}) {
        CAPTURE(mode);
        CHECK(order(mode, true) == "1293");
        CHECK(order(mode, false) != "1293");
    }
}

static void vrs_pass_and_rate() {
    const VkCommandBuffer cmd = H<VkCommandBuffer>(0x400);
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = H<VkImageView>(0xB100), ca.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingFragmentShadingRateAttachmentInfoKHR fsr{VK_STRUCTURE_TYPE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR};
    fsr.imageView = H<VkImageView>(0xB200);
    fsr.imageLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
    fsr.shadingRateAttachmentTexelSize = {16, 16};
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.pNext = &fsr;
    ri.renderArea = {{0, 0}, {1920, 1080}};
    ri.layerCount = 1, ri.colorAttachmentCount = 1, ri.pColorAttachments = &ca;
    vkCmdBeginRendering(cmd, &ri);
    if (g_mutate) poison(&fsr), poison(&ca), poison(&ri);

    VkExtent2D sz{2, 2};
    VkFragmentShadingRateCombinerOpKHR ops[2] = {
        VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR,
        VK_FRAGMENT_SHADING_RATE_COMBINER_OP_REPLACE_KHR,
    };
    vkCmdSetFragmentShadingRateKHR(cmd, &sz, ops);
    if (g_mutate) poison(&sz), poison(ops, 2);
    vkCmdSetFragmentShadingRateKHR(cmd, nullptr, nullptr);
    vkCmdEndRendering(cmd);
}

TEST_CASE("VRS: vkCmdBeginRendering FSR pNext and vkCmdSetFragmentShadingRateKHR pack cleanly under poison") {
    rec::g_parts = false;
    const uint64_t fb0 = rec::begin_rendering_fallbacks();
    const std::vector<Call> ref = run(vrs_pass_and_rate, rec::OFF, false);
    CHECK(rec::begin_rendering_fallbacks() == fb0);
    CHECK(ref.size() == 4);
    compare("vrs, sync", ref, run(vrs_pass_and_rate, rec::SYNC, true));
    compare("vrs, defer", ref, run(vrs_pass_and_rate, rec::DEFER, true));
    for (const bool parts : {false, true}) {
        rec::g_rec.stop();
        rec::g_parts = parts;
        compare(parts ? "vrs, thread by part" : "vrs, thread", ref, run(vrs_pass_and_rate, rec::THREAD, true));
    }
    rec::g_rec.stop();
    rec::g_parts = false;
    CHECK(rec::begin_rendering_fallbacks() == fb0);

    // Chained fsr.pNext must fall back and increment begin_rendering_fallbacks().
    const auto chained_fsr = [] {
        const VkCommandBuffer cmd = H<VkCommandBuffer>(0x401);
        VkBaseInStructure extra{VK_STRUCTURE_TYPE_RENDERING_INFO, nullptr};
        VkRenderingFragmentShadingRateAttachmentInfoKHR fsr{VK_STRUCTURE_TYPE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR};
        fsr.pNext = &extra;
        fsr.imageView = H<VkImageView>(0xB300);
        fsr.imageLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
        fsr.shadingRateAttachmentTexelSize = {8, 8};
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.pNext = &fsr;
        ri.renderArea = {{0, 0}, {1280, 720}};
        ri.layerCount = 1;
        vkCmdBeginRendering(cmd, &ri);
        if (g_mutate) poison(&extra), poison(&fsr), poison(&ri);
        vkCmdEndRendering(cmd);
    };
    const uint64_t fb_before = rec::begin_rendering_fallbacks();
    const std::vector<Call> ref_chain = run(chained_fsr, rec::OFF, false);
    compare("vrs chained pNext, sync", ref_chain, run(chained_fsr, rec::SYNC, true));
    compare("vrs chained pNext, defer", ref_chain, run(chained_fsr, rec::DEFER, true));
    compare("vrs chained pNext, thread", ref_chain, run(chained_fsr, rec::THREAD, true));
    CHECK(rec::begin_rendering_fallbacks() == fb_before + 3);

    // Packet allocation failure with FSR pNext must fall back directly and increment begin_rendering_fallbacks().
    {
        const auto vrs_tracked = [] {
            const VkCommandBuffer cmd = H<VkCommandBuffer>(0x400);
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            vkBeginCommandBuffer(cmd, &bi);
            vrs_pass_and_rate();
            vkEndCommandBuffer(cmd);
        };
        const uint64_t fb_alloc = rec::begin_rendering_fallbacks();
        const Out oref = direct(vrs_tracked);
        const size_t hard = rec::g_hard_budget;
        rec::g_hard_budget = 1;
        const Out o = run_tracked(vrs_tracked, rec::DEFER, true, true);
        rec::g_hard_budget = hard;
        check_run("vrs alloc failure fallback", oref.log, o);
        CHECK(o.failures > 0);
        CHECK(rec::begin_rendering_fallbacks() == fb_alloc + 1);
    }
}
