// A fake Vulkan that logs each call with its arguments dereferenced as a driver reads them (never the pointers), so two logs
// are equal exactly when the driver was handed the same values; it tracks each command buffer's state, its in-use flag
// (two calls at once on one are a violation) and a fake GPU (effects at submit, status reads logged apart). The recorder
// thread can be held at the gate until a producer waits for it or reaches the driver itself (deterministic, no timing).
#pragma once
#include "common.h"

#include "std_all.h"
#include <stdexcept>

struct Call {
    std::string op, bytes;
    bool operator==(const Call&) const = default;
};
static std::vector<Call> g_log;
static std::mutex g_log_mu;
static std::atomic<int> g_delay_ns{0};   // (each vkCmd* takes this long: the recorder lags the producer)
static std::atomic<bool> g_gate{false};  // (the recorder thread held at the driver while set)
static bool g_hold_on = false;           // (hold() closes the gate: the points where the producer must wait)
static void release() { g_gate = false; }
static void hold() {
    if (g_hold_on) g_gate = true;
}
static bool g_hash_only = false;
static uint64_t g_hash = 0xcbf29ce484222325ull;
static std::thread::id g_main_id;
static std::atomic<uint64_t> g_cmd_off_main{0}, g_cmd_calls{0};
static std::atomic<bool> g_throw{false};
static void spin_for(int ns) {
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::nanoseconds(ns)) {}
}
static void fold(const Call& c) {
    for (const std::string* str : {&c.op, &c.bytes})
        for (unsigned char ch : *str) g_hash = (g_hash ^ ch) * 0x100000001b3ull;
    g_hash = (g_hash ^ 0xFF) * 0x100000001b3ull;
}
static void begin(const char* op) { g_log.push_back({op, {}}); }
template <class T>
static void put(const T& v) {
    static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>, "fields one by one: no padding, no pointers");
    g_log.back().bytes.append(reinterpret_cast<const char*>(&v), sizeof v);
}
template <class T>
static void handle(T h) {
    put((uint64_t)(uintptr_t)h);
}
static void raw(const void* p, size_t n) { g_log.back().bytes.append(static_cast<const char*>(p), n); }
static bool readable(const void* p, uint64_t n) {   // (a pointer or count the caller poisoned since: logged as such)
    if ((uintptr_t)p == (uintptr_t)0xCDCDCDCDCDCDCDCDull || n > 4096) {
        g_log.back().bytes.append("UNREADABLE");
        return false;
    }
    return true;
}
template <class T, class F>
static void each(const T* p, uint64_t n, F f) {
    put((uint32_t)n);
    if (!n || !readable(p, n)) return;
    for (uint64_t i = 0; i < n; i++) f(p[i]);
}
template <class T, class F>
static void opt(const T* p, F f) {
    put((uint8_t)(p != nullptr));
    if (p && readable(p, 1)) f(*p);
}
static void L(const VkImageSubresourceRange& r) { put(r.aspectMask), put(r.baseMipLevel), put(r.levelCount), put(r.baseArrayLayer), put(r.layerCount); }
static void L(const VkImageSubresourceLayers& r) { put(r.aspectMask), put(r.mipLevel), put(r.baseArrayLayer), put(r.layerCount); }
static void L(const VkOffset3D& o) { put(o.x), put(o.y), put(o.z); }
static void L(const VkExtent2D& e) { put(e.width), put(e.height); }
static void L(const VkExtent3D& e) { put(e.width), put(e.height), put(e.depth); }
static void L(const VkRect2D& r) { put(r.offset.x), put(r.offset.y), put(r.extent.width), put(r.extent.height); }
static void L(const VkViewport& v) { put(v.x), put(v.y), put(v.width), put(v.height), put(v.minDepth), put(v.maxDepth); }
static void L(const VkClearValue& v) { raw(&v, sizeof v); }
static void L(const VkClearColorValue& v) { raw(&v, sizeof v); }
static void L(const VkClearDepthStencilValue& v) { put(v.depth), put(v.stencil); }
#define RX_STAGES(b) put(b.sType), put((uint8_t)!!b.pNext), put(b.srcStageMask), put(b.srcAccessMask), put(b.dstStageMask), put(b.dstAccessMask)
static void L(const VkMemoryBarrier2& b) { RX_STAGES(b); }
static void L(const VkBufferMemoryBarrier2& b) {
    RX_STAGES(b), put(b.srcQueueFamilyIndex), put(b.dstQueueFamilyIndex), handle(b.buffer), put(b.offset), put(b.size);
}
static void L(const VkImageMemoryBarrier2& b) {
    RX_STAGES(b), put(b.oldLayout), put(b.newLayout), put(b.srcQueueFamilyIndex), put(b.dstQueueFamilyIndex), handle(b.image), L(b.subresourceRange);
}
static void L(const VkRenderingAttachmentInfo& a) {
    put(a.sType), put((uint8_t)!!a.pNext), handle(a.imageView), put(a.imageLayout), put(a.resolveMode), handle(a.resolveImageView);
    put(a.resolveImageLayout), put(a.loadOp), put(a.storeOp), L(a.clearValue);
}
static void L(const VkBufferCopy& c) { put(c.srcOffset), put(c.dstOffset), put(c.size); }
static void L(const VkBufferImageCopy& c) {
    put(c.bufferOffset), put(c.bufferRowLength), put(c.bufferImageHeight), L(c.imageSubresource), L(c.imageOffset), L(c.imageExtent);
}
static void L(const VkImageCopy& c) { L(c.srcSubresource), L(c.srcOffset), L(c.dstSubresource), L(c.dstOffset), L(c.extent); }
static void L(const VkImageResolve& c) { L(c.srcSubresource), L(c.srcOffset), L(c.dstSubresource), L(c.dstOffset), L(c.extent); }
static void L(const VkImageBlit& b) {
    L(b.srcSubresource), L(b.srcOffsets[0]), L(b.srcOffsets[1]), L(b.dstSubresource), L(b.dstOffsets[0]), L(b.dstOffsets[1]);
}
static void L(const VkClearAttachment& a) { put(a.aspectMask), put(a.colorAttachment), L(a.clearValue); }
static void L(const VkClearRect& r) { L(r.rect), put(r.baseArrayLayer), put(r.layerCount); }
static void L(const VkColorBlendEquationEXT& e) {
    put(e.srcColorBlendFactor), put(e.dstColorBlendFactor), put(e.colorBlendOp), put(e.srcAlphaBlendFactor), put(e.dstAlphaBlendFactor), put(e.alphaBlendOp);
}
static void L(const VkWriteDescriptorSet& w) {   // (by type, one of the three arrays, as a driver reads a push)
    put(w.sType), put((uint8_t)!!w.pNext), handle(w.dstSet), put(w.dstBinding), put(w.dstArrayElement), put(w.descriptorType);
    switch (rec::write_kind(w.descriptorType)) {
    case 1: each(w.pImageInfo, w.descriptorCount, [](const VkDescriptorImageInfo& i) { handle(i.sampler), handle(i.imageView), put(i.imageLayout); }); break;
    case 2: each(w.pBufferInfo, w.descriptorCount, [](const VkDescriptorBufferInfo& b) { handle(b.buffer), put(b.offset), put(b.range); }); break;
    case 3: each(w.pTexelBufferView, w.descriptorCount, [](VkBufferView v) { handle(v); }); break;
    default: put(w.descriptorCount); break;
    }
}
template <class T>
static void A(const T* p, uint64_t n) {
    each(p, n, [](const T& v) { L(v); });
}

// ---- the command buffers' lifecycle and the fake GPU (g_track)
enum CbState { INITIAL, RECORDING, EXECUTABLE };
static bool g_track = false;
static std::map<uint64_t, CbState> g_state;
static std::map<uint64_t, uint64_t> g_pool_of;
static std::mutex g_viol_mu;
static int g_violations;
static std::string g_violation;
static void violation(const char* op, const void* cb, const char* what) {
    std::lock_guard lk(g_viol_mu);
    if (g_violations++) return;
    g_violation = std::string(op) + " on command buffer " + std::to_string((uintptr_t)cb) + " " + what + " (driver call " +
                  std::to_string(g_log.size()) + ")";
}
static CbState& state(const void* cb) { return g_state[(uint64_t)(uintptr_t)cb]; }
static void track(const void* cb, const char* op) {
    if (g_track && state(cb) != RECORDING) violation(op, cb, "not recording");
}
struct Fx {
    int kind;   // 1 timestamp (a: pool << 16 | query), 2 checkpoint, 3 fill (a: buffer, b: data)
    uint64_t a, b;
};
static std::map<uint64_t, std::vector<Fx>> g_cb_fx;
static std::map<uint64_t, uint64_t> g_query, g_mem;
static std::set<uint64_t> g_fences_done, g_destroyed;
static uint64_t g_timeline = 0, g_checkpoint = 0;
static std::vector<uint64_t> g_reads;
static std::map<std::string, uint64_t> g_reads_overlapped;   // (status reads made with packets not yet run)
static void gpu_reset() {
    g_cb_fx.clear(), g_query.clear(), g_mem.clear(), g_fences_done.clear(), g_destroyed.clear();
    g_timeline = 0, g_checkpoint = 0, g_reads.clear(), g_reads_overlapped.clear();
}
static void fx(const void* cb, int kind, uint64_t a, uint64_t b = 0) {
    if (g_track) g_cb_fx[(uint64_t)(uintptr_t)cb].push_back({kind, a, b});
}
static void alive(const void* cb, const char* op, VkBuffer b) {
    if (g_track && g_destroyed.count((uint64_t)(uintptr_t)b)) violation(op, cb, "names a destroyed buffer");
}
static std::atomic<bool> g_inuse[256];
static std::atomic<bool>& inuse(uint64_t cb) { return g_inuse[(cb >> 8) & 255]; }
/// One fake call: the recorder held while the gate is shut (2 s at most), its command buffer marked in use, a vkCmd* slowed
/// by g_delay_ns, the log's lock. A producer's call other than a vkCmd* lets the gate go once it is logged
struct Guard {
    const void* cb;
    bool held = false, opens;
    std::unique_lock<std::mutex> lk;
    Guard(const void* c, const char* op, bool cmd) : cb(c), opens(!cmd && !rec::t_recorder) {
        if (rec::t_recorder)
            for (auto t0 = std::chrono::steady_clock::now(); g_gate && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2);)
                std::this_thread::yield();
        if (cb) {
            if (inuse((uint64_t)(uintptr_t)cb).exchange(true)) violation(op, cb, "in use by another thread");
            else held = true;
        }
        if (cmd) {
            g_cmd_calls++;
            if (std::this_thread::get_id() != g_main_id) g_cmd_off_main++;
            if (const int d = g_delay_ns.load(std::memory_order_relaxed)) spin_for(d);
        }
        lk = std::unique_lock(g_log_mu);
    }
    ~Guard() {
        if (g_hash_only && !g_log.empty()) fold(g_log.back()), g_log.pop_back();
        lk.unlock();
        if (held) inuse((uint64_t)(uintptr_t)cb).store(false);
        if (opens) release();
    }
};
static void not_in_use(const void* cb, const char* op) {
    if (inuse((uint64_t)(uintptr_t)cb).load()) violation(op, cb, "in use by another thread");
}

#define F(name, params, ...) \
    static void VKAPI_CALL fake_##name params { Guard g_(cb, #name, true); begin(#name); track(cb, #name); __VA_ARGS__ }
F(vkCmdPipelineBarrier2, (VkCommandBuffer cb, const VkDependencyInfo* d), handle(cb); put(d->sType), put((uint8_t)!!d->pNext), put(d->dependencyFlags);
  A(d->pMemoryBarriers, d->memoryBarrierCount), A(d->pBufferMemoryBarriers, d->bufferMemoryBarrierCount);
  A(d->pImageMemoryBarriers, d->imageMemoryBarrierCount);)
F(vkCmdBeginRendering, (VkCommandBuffer cb, const VkRenderingInfo* r), handle(cb); put(r->sType), put((uint8_t)!!r->pNext), put(r->flags);
  if (r->pNext) {
      const VkBaseInStructure* next = static_cast<const VkBaseInStructure*>(r->pNext);
      put(next->sType), put((uint8_t)!!next->pNext);
      if (next->sType == VK_STRUCTURE_TYPE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR) {
          const auto* fsr = reinterpret_cast<const VkRenderingFragmentShadingRateAttachmentInfoKHR*>(next);
          handle(fsr->imageView), put(fsr->imageLayout), L(fsr->shadingRateAttachmentTexelSize);
      }
  }
  L(r->renderArea), put(r->layerCount), put(r->viewMask); A(r->pColorAttachments, r->colorAttachmentCount);
  opt(r->pDepthAttachment, [](const VkRenderingAttachmentInfo& a) { L(a); }); opt(r->pStencilAttachment, [](const VkRenderingAttachmentInfo& a) { L(a); });)
F(vkCmdEndRendering, (VkCommandBuffer cb), handle(cb);)
F(vkCmdDraw, (VkCommandBuffer cb, uint32_t a, uint32_t b, uint32_t c, uint32_t d), handle(cb), put(a), put(b), put(c), put(d);
  if (g_throw.exchange(false)) throw std::runtime_error("a driver call threw (test)");)
F(vkCmdDrawIndexed, (VkCommandBuffer cb, uint32_t a, uint32_t b, uint32_t c, int32_t d, uint32_t e), handle(cb), put(a), put(b), put(c), put(d), put(e);)
#define RX_INDIRECT(name) F(name, (VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, uint32_t n, uint32_t s), handle(cb), handle(b), put(o), put(n), put(s);)
#define RX_COUNT(name) F(name, (VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, VkBuffer cbuf, VkDeviceSize co, uint32_t m, uint32_t s), \
                         handle(cb), handle(b), put(o), handle(cbuf), put(co), put(m), put(s);)
RX_INDIRECT(vkCmdDrawIndirect) RX_INDIRECT(vkCmdDrawIndexedIndirect) RX_INDIRECT(vkCmdDrawMeshTasksIndirectEXT)
RX_COUNT(vkCmdDrawIndirectCount) RX_COUNT(vkCmdDrawIndexedIndirectCount) RX_COUNT(vkCmdDrawMeshTasksIndirectCountEXT)
F(vkCmdDrawMeshTasksEXT, (VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z), handle(cb), put(x), put(y), put(z);)
F(vkCmdDispatch, (VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z), handle(cb), put(x), put(y), put(z);)
F(vkCmdDispatchIndirect, (VkCommandBuffer cb, VkBuffer b, VkDeviceSize o), handle(cb), handle(b), put(o);)
F(vkCmdCopyBuffer, (VkCommandBuffer cb, VkBuffer s, VkBuffer d, uint32_t n, const VkBufferCopy* r), handle(cb), handle(s), handle(d); A(r, n);
  alive(cb, "vkCmdCopyBuffer", s), alive(cb, "vkCmdCopyBuffer", d);)
F(vkCmdCopyBufferToImage, (VkCommandBuffer cb, VkBuffer s, VkImage d, VkImageLayout l, uint32_t n, const VkBufferImageCopy* r),
  handle(cb), handle(s), handle(d), put(l); A(r, n);)
F(vkCmdCopyImageToBuffer, (VkCommandBuffer cb, VkImage s, VkImageLayout l, VkBuffer d, uint32_t n, const VkBufferImageCopy* r),
  handle(cb), handle(s), put(l), handle(d); A(r, n);)
#define RX_IMG2(name, T) F(name, (VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, uint32_t n, const T* r), \
                               handle(cb), handle(s), put(sl), handle(d), put(dl); A(r, n);)
RX_IMG2(vkCmdCopyImage, VkImageCopy) RX_IMG2(vkCmdResolveImage, VkImageResolve)
F(vkCmdBlitImage, (VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, uint32_t n, const VkImageBlit* r, VkFilter f),
  handle(cb), handle(s), put(sl), handle(d), put(dl); A(r, n); put(f);)
F(vkCmdClearColorImage, (VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearColorValue* c, uint32_t n, const VkImageSubresourceRange* r),
  handle(cb), handle(i), put(l); opt(c, [](const VkClearColorValue& v) { L(v); }); A(r, n);)
F(vkCmdClearDepthStencilImage, (VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearDepthStencilValue* c, uint32_t n,
  const VkImageSubresourceRange* r), handle(cb), handle(i), put(l); opt(c, [](const VkClearDepthStencilValue& v) { L(v); }); A(r, n);)
F(vkCmdClearAttachments, (VkCommandBuffer cb, uint32_t na, const VkClearAttachment* a, uint32_t nr, const VkClearRect* r), handle(cb); A(a, na); A(r, nr);)
F(vkCmdFillBuffer, (VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, VkDeviceSize s, uint32_t d), handle(cb), handle(b), put(o), put(s), put(d);
  alive(cb, "vkCmdFillBuffer", b); fx(cb, 3, (uint64_t)(uintptr_t)b, d);)
F(vkCmdUpdateBuffer, (VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, VkDeviceSize s, const void* d), handle(cb), handle(b), put(o), put(s);
  if (readable(d, s / 16)) raw(d, (size_t)s);)
F(vkCmdBeginQuery, (VkCommandBuffer cb, VkQueryPool p, uint32_t q, VkQueryControlFlags f), handle(cb), handle(p), put(q), put(f);)
F(vkCmdEndQuery, (VkCommandBuffer cb, VkQueryPool p, uint32_t q), handle(cb), handle(p), put(q);)
F(vkCmdBindPipeline, (VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipeline p), handle(cb), put(bp), handle(p);)
F(vkCmdBindDescriptorSets, (VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t first, uint32_t n, const VkDescriptorSet* s,
  uint32_t nd, const uint32_t* d), handle(cb), put(bp), handle(l), put(first); each(s, n, [](VkDescriptorSet v) { handle(v); });
  each(d, nd, [](uint32_t v) { put(v); });)
F(vkCmdBindIndexBuffer, (VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, VkIndexType t), handle(cb), handle(b), put(o), put(t);)
F(vkCmdBindIndexBuffer2KHR, (VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, VkDeviceSize z, VkIndexType t), handle(cb), handle(b), put(o),
  put(z), put(t);)
F(vkCmdExecuteCommands, (VkCommandBuffer cb, uint32_t n, const VkCommandBuffer* c), handle(cb); each(c, n, [](VkCommandBuffer v) { handle(v); });)
F(vkCmdBindVertexBuffers2, (VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBuffer* b, const VkDeviceSize* o, const VkDeviceSize* s,
  const VkDeviceSize* st), handle(cb), put(first); each(b, n, [](VkBuffer v) { handle(v); }); each(o, n, [](VkDeviceSize v) { put(v); });
  put((uint8_t)(n && s)); if (n && s) each(s, n, [](VkDeviceSize v) { put(v); });   /* (no bindings: the pointers not read) */
  put((uint8_t)(n && st)); if (n && st) each(st, n, [](VkDeviceSize v) { put(v); });)
F(vkCmdPushConstants, (VkCommandBuffer cb, VkPipelineLayout l, VkShaderStageFlags f, uint32_t o, uint32_t s, const void* v),
  handle(cb), handle(l), put(f), put(o), put(s); if (readable(v, s / 16)) raw(v, s);)
F(vkCmdPushDescriptorSetKHR, (VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t set, uint32_t n, const VkWriteDescriptorSet* w),
  handle(cb), put(bp), handle(l), put(set); A(w, n);)
F(vkCmdPushDescriptorSetWithTemplateKHR, (VkCommandBuffer cb, VkDescriptorUpdateTemplate tpl, VkPipelineLayout l, uint32_t set, const void* d),
  handle(cb), handle(tpl), handle(l), put(set); if (readable(d, 2)) raw(d, 32);)
F(vkCmdSetViewport, (VkCommandBuffer cb, uint32_t first, uint32_t n, const VkViewport* v), handle(cb), put(first); A(v, n);)
F(vkCmdSetScissor, (VkCommandBuffer cb, uint32_t first, uint32_t n, const VkRect2D* r), handle(cb), put(first); A(r, n);)
F(vkCmdSetViewportWithCount, (VkCommandBuffer cb, uint32_t n, const VkViewport* v), handle(cb); A(v, n);)
F(vkCmdSetScissorWithCount, (VkCommandBuffer cb, uint32_t n, const VkRect2D* r), handle(cb); A(r, n);)
F(vkCmdSetBlendConstants, (VkCommandBuffer cb, const float b[4]), handle(cb); each(b, 4, [](float v) { put(v); });)
#define RX_FACE(name) F(name, (VkCommandBuffer cb, VkStencilFaceFlags f, uint32_t v), handle(cb), put(f), put(v);)
RX_FACE(vkCmdSetStencilReference) RX_FACE(vkCmdSetStencilCompareMask) RX_FACE(vkCmdSetStencilWriteMask)
F(vkCmdSetStencilOp, (VkCommandBuffer cb, VkStencilFaceFlags f, VkStencilOp a, VkStencilOp b, VkStencilOp c, VkCompareOp d),
  handle(cb), put(f), put(a), put(b), put(c), put(d);)
F(vkCmdSetDepthBias, (VkCommandBuffer cb, float a, float b, float c), handle(cb), put(a), put(b), put(c);)
#define RX_ONE(name, T) F(name, (VkCommandBuffer cb, T v), handle(cb), put(v);)
RX_ONE(vkCmdSetDepthBiasEnable, VkBool32) RX_ONE(vkCmdSetLineWidth, float) RX_ONE(vkCmdSetDepthBoundsTestEnable, VkBool32)
RX_ONE(vkCmdSetCullMode, VkCullModeFlags) RX_ONE(vkCmdSetFrontFace, VkFrontFace) RX_ONE(vkCmdSetPrimitiveTopology, VkPrimitiveTopology)
RX_ONE(vkCmdSetPrimitiveRestartEnable, VkBool32) RX_ONE(vkCmdSetDepthTestEnable, VkBool32) RX_ONE(vkCmdSetDepthWriteEnable, VkBool32)
RX_ONE(vkCmdSetDepthCompareOp, VkCompareOp) RX_ONE(vkCmdSetStencilTestEnable, VkBool32) RX_ONE(vkCmdSetRasterizerDiscardEnable, VkBool32)
RX_ONE(vkCmdSetPolygonModeEXT, VkPolygonMode) RX_ONE(vkCmdSetDepthClampEnableEXT, VkBool32) RX_ONE(vkCmdSetAlphaToCoverageEnableEXT, VkBool32)
F(vkCmdSetColorBlendEnableEXT, (VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBool32* v), handle(cb), put(first); each(v, n, [](VkBool32 x) { put(x); });)
F(vkCmdSetColorBlendEquationEXT, (VkCommandBuffer cb, uint32_t first, uint32_t n, const VkColorBlendEquationEXT* v), handle(cb), put(first); A(v, n);)
F(vkCmdSetColorWriteMaskEXT, (VkCommandBuffer cb, uint32_t first, uint32_t n, const VkColorComponentFlags* v), handle(cb), put(first);
  each(v, n, [](VkColorComponentFlags x) { put(x); });)
F(vkCmdSetFragmentShadingRateKHR, (VkCommandBuffer cb, const VkExtent2D* sz, const VkFragmentShadingRateCombinerOpKHR ops[2]),
  handle(cb); const VkExtent2D s = sz ? *sz : VkExtent2D{1, 1};
  const VkFragmentShadingRateCombinerOpKHR c0 = ops ? ops[0] : VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR;
  const VkFragmentShadingRateCombinerOpKHR c1 = ops ? ops[1] : VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR;
  L(s); put(c0); put(c1);)
F(vkCmdWriteBufferMarkerAMD, (VkCommandBuffer cb, VkPipelineStageFlagBits s, VkBuffer b, VkDeviceSize o, uint32_t m), handle(cb), put(s), handle(b), put(o), put(m);)
F(vkCmdSetCheckpointNV, (VkCommandBuffer cb, const void* m), handle(cb), handle(m); fx(cb, 2, (uint64_t)(uintptr_t)m);)
F(vkCmdWriteTimestamp2, (VkCommandBuffer cb, VkPipelineStageFlags2 s, VkQueryPool p, uint32_t q), handle(cb), put(s), handle(p), put(q);
  fx(cb, 1, (uint64_t)(uintptr_t)p << 16 | q);)
F(vkCmdResetQueryPool, (VkCommandBuffer cb, VkQueryPool p, uint32_t f, uint32_t n), handle(cb), handle(p), put(f), put(n);)
F(vkCmdCopyQueryPoolResults, (VkCommandBuffer cb, VkQueryPool p, uint32_t f, uint32_t n, VkBuffer b, VkDeviceSize o, VkDeviceSize s,
  VkQueryResultFlags fl), handle(cb), handle(p), put(f), put(n), handle(b), put(o), put(s), put(fl);)
F(vkCmdBindTransformFeedbackBuffersEXT, (VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBuffer* b, const VkDeviceSize* o,
  const VkDeviceSize* s), handle(cb), put(first); each(b, n, [](VkBuffer v) { handle(v); }); each(o, n, [](VkDeviceSize v) { put(v); });
  put((uint8_t)(s != nullptr)); if (s) each(s, n, [](VkDeviceSize v) { put(v); });)
#define RX_XFB(name) F(name, (VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBuffer* b, const VkDeviceSize* o), handle(cb), put(first); \
                       each(b, n, [](VkBuffer v) { handle(v); }); put((uint8_t)(o != nullptr)); if (o) each(o, n, [](VkDeviceSize v) { put(v); });)
RX_XFB(vkCmdBeginTransformFeedbackEXT) RX_XFB(vkCmdEndTransformFeedbackEXT)

static VkResult VKAPI_CALL fake_vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo* bi) {
    Guard g_(cb, "vkBeginCommandBuffer", false);
    begin("vkBeginCommandBuffer"), handle(cb), put(bi->flags);
    g_cb_fx.erase((uint64_t)(uintptr_t)cb);
    if (g_track && state(cb) == RECORDING) violation("vkBeginCommandBuffer", cb, "already recording");
    state(cb) = RECORDING;
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL fake_vkEndCommandBuffer(VkCommandBuffer cb) {
    Guard g_(cb, "vkEndCommandBuffer", false);
    begin("vkEndCommandBuffer"), handle(cb);
    track(cb, "vkEndCommandBuffer");
    state(cb) = EXECUTABLE;
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL fake_vkResetCommandPool(VkDevice d, VkCommandPool pool, VkCommandPoolResetFlags f) {
    Guard g_(nullptr, "vkResetCommandPool", false);
    begin("vkResetCommandPool"), handle(d), handle(pool), put(f);
    for (const auto& [cb, of] : g_pool_of)
        if (of == (uint64_t)(uintptr_t)pool) not_in_use((const void*)(uintptr_t)cb, "vkResetCommandPool"), g_state[cb] = INITIAL, g_cb_fx.erase(cb);
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL fake_vkQueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2* si, VkFence fence) {
    Guard g_(nullptr, "vkQueueSubmit2", false);
    begin("vkQueueSubmit2"), handle(q);
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t c = 0; c < si[i].commandBufferInfoCount; c++) {
            const VkCommandBuffer cb = si[i].pCommandBufferInfos[c].commandBuffer;
            handle(cb);
            not_in_use(cb, "vkQueueSubmit2");
            if (g_track && state(cb) != EXECUTABLE) violation("vkQueueSubmit2", cb, "not executable");
            for (const Fx& e : g_cb_fx[(uint64_t)(uintptr_t)cb])   // (the fake GPU runs it now)
                if (e.kind == 1) g_query[e.a] = g_timeline + 1;
                else if (e.kind == 2) g_checkpoint = e.a;
                else g_mem[e.a] = e.b;
        }
    handle(fence);
    g_timeline++;
    if (fence) g_fences_done.insert((uint64_t)(uintptr_t)fence);
    return VK_SUCCESS;
}
static void read_seen(const char* op, uint64_t v) {   // (a status read: apart from the ordered stream)
    g_reads.push_back(std::hash<std::string>()(op)), g_reads.push_back(v);
    if (rec::mode() == rec::THREAD && rec::t_prod && rec::g_rec.w > rec::g_rec.R.load()) g_reads_overlapped[op]++;
}
static VkResult VKAPI_CALL fake_vkWaitForFences(VkDevice, uint32_t n, const VkFence* f, VkBool32, uint64_t) {
    Guard g_(nullptr, "vkWaitForFences", false);
    bool done = true;
    for (uint32_t i = 0; i < n; i++) done = done && g_fences_done.count((uint64_t)(uintptr_t)f[i]);
    read_seen("vkWaitForFences", done);
    return done ? VK_SUCCESS : VK_TIMEOUT;
}
static VkResult VKAPI_CALL fake_vkGetSemaphoreCounterValue(VkDevice, VkSemaphore, uint64_t* v) {
    Guard g_(nullptr, "vkGetSemaphoreCounterValue", false);
    *v = g_timeline;
    read_seen("vkGetSemaphoreCounterValue", *v);
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL fake_vkWaitSemaphores(VkDevice, const VkSemaphoreWaitInfo* wi, uint64_t) {
    Guard g_(nullptr, "vkWaitSemaphores", false);
    const bool done = g_timeline >= wi->pValues[0];
    read_seen("vkWaitSemaphores", done);
    return done ? VK_SUCCESS : VK_TIMEOUT;
}
static void VKAPI_CALL fake_vkGetQueueCheckpointDataNV(VkQueue, uint32_t* n, VkCheckpointDataNV* cd) {
    Guard g_(nullptr, "vkGetQueueCheckpointDataNV", false);
    if (cd && *n) cd[0].pCheckpointMarker = (void*)(uintptr_t)g_checkpoint, *n = 1;
    read_seen("vkGetQueueCheckpointDataNV", g_checkpoint);
}
static VkResult VKAPI_CALL fake_vkGetDeviceFaultInfoEXT(VkDevice, VkDeviceFaultCountsEXT* c, VkDeviceFaultInfoEXT*) {
    Guard g_(nullptr, "vkGetDeviceFaultInfoEXT", false);
    c->addressInfoCount = 0, c->vendorInfoCount = 0, c->vendorBinarySize = g_timeline;
    read_seen("vkGetDeviceFaultInfoEXT", g_timeline);
    return VK_SUCCESS;
}
struct VmaAllocator_T;
struct VmaAllocation_T;
typedef VmaAllocator_T* VmaAllocator;
typedef VmaAllocation_T* VmaAllocation;
VkResult(vmaInvalidateAllocation)(VmaAllocator, VmaAllocation a, VkDeviceSize, VkDeviceSize) {   // (the buffer the GPU wrote)
    Guard g_(nullptr, "vmaInvalidateAllocation", false);
    read_seen("vmaInvalidateAllocation", g_mem.count((uint64_t)(uintptr_t)a) ? g_mem[(uint64_t)(uintptr_t)a] : 0);
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL fake_vkGetQueryPoolResults(VkDevice d, VkQueryPool p, uint32_t first, uint32_t n, size_t size, void* data,
                                                      VkDeviceSize stride, VkQueryResultFlags flags) {
    Guard g_(nullptr, "vkGetQueryPoolResults", false);
    begin("vkGetQueryPoolResults"), handle(d), handle(p), put(first), put(n), put(stride), put(flags);
    std::memset(data, 0, size);
    for (uint32_t i = 0; i < n && (i + 1) * stride <= size; i++) {
        const auto it = g_query.find((uint64_t)(uintptr_t)p << 16 | (first + i));
        const uint64_t v = it == g_query.end() ? 0 : it->second;
        std::memcpy(static_cast<uint8_t*>(data) + i * stride, &v, 8), put(v);
    }
    return VK_SUCCESS;
}
static void VKAPI_CALL fake_vkDestroyBuffer(VkDevice d, VkBuffer b, const VkAllocationCallbacks*) {
    Guard g_(nullptr, "vkDestroyBuffer", false);
    begin("vkDestroyBuffer"), handle(d), handle(b);
    g_destroyed.insert((uint64_t)(uintptr_t)b);
}
static void VKAPI_CALL fake_vkDestroyDevice(VkDevice d, const VkAllocationCallbacks*) {
    Guard g_(nullptr, "vkDestroyDevice", false);
    begin("vkDestroyDevice"), handle(d);
}

namespace vkx {
#define RX_FAKE(f) PFN_##f f = fake_##f;
RX_REC_CALLS(RX_FAKE, RX_FAKE)
RX_FAKE(vkBeginCommandBuffer) RX_FAKE(vkEndCommandBuffer) RX_FAKE(vkResetCommandPool) RX_FAKE(vkQueueSubmit2) RX_FAKE(vkWaitForFences)
RX_FAKE(vkGetQueryPoolResults) RX_FAKE(vkDestroyBuffer) RX_FAKE(vkDestroyDevice) RX_FAKE(vkGetSemaphoreCounterValue)
RX_FAKE(vkWaitSemaphores) RX_FAKE(vkGetQueueCheckpointDataNV) RX_FAKE(vkGetDeviceFaultInfoEXT)
#undef RX_FAKE
} // namespace vkx
// (a producer that waits for the recorder lets the gate go: the commands it waits for run then, never before)
[[maybe_unused]] static const bool g_hooked = (rec::g_test_producer_waits = release, g_main_id = std::this_thread::get_id(), true);
// (a broken recorder that hangs ends the check in a minute, not at ctest's timeout)
[[maybe_unused]] static const bool g_watchdog = (std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(60));
    std::printf("FAIL: watchdog: still running after 60 s\n");
    std::_Exit(1);
}).detach(), true);

template <class T>
static void poison(T* p, size_t n = 1) {
    std::memset((void*)p, 0xCD, sizeof(T) * n);
}
static void compare(const char* what, const std::vector<Call>& ref, const std::vector<Call>& got) {
    INFO(what);
    size_t i = 0;
    while (i < ref.size() && i < got.size() && ref[i] == got[i]) i++;
    CHECK_MESSAGE(i == std::max(ref.size(), got.size()), "call ", i, " of ", ref.size(), "/", got.size(), ": expected ",
                  i < ref.size() ? ref[i].op : "(end)", ", got ", i < got.size() ? got[i].op : "(end)");
}
