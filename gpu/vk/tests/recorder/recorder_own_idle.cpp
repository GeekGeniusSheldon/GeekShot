// RX_VK_RECORDER=thread's opt-in switches: RX_VK_RECORDER_OWN (a recording slot's own resets made without waiting for the
// recorder) and RX_VK_RECORDER_IDLE=wait (the recorder's idle waits on its ring counter). Each case in a child: the recorder
// held in a gated packet, a 3 s watchdog turning a wait that should not happen into a failure. (The Windows-only cases of
// vk_replay.cpp's WaitOnAddress adapter are not built here.)
#include "cut/rec_own_work.inc"
#include "common.h"

#include <condition_variable>
#include "std_all.h"
#include <optional>

RX_STUB_ALL
static std::atomic<int> logs_own{0}, logs_idle{0};
static std::mutex g_mu;
static std::condition_variable g_cv;
static bool g_gate_open = true;      // (the timestamp packet runs only once the gate is open)
static std::atomic<int> g_ran{0};    // (timestamp packets run)
static std::atomic<bool> g_watchdog{false};
static int g_ran_at = -1;            // (g_ran when the call under test reached the driver)
static void VKAPI_CALL gated_timestamp(VkCommandBuffer, VkPipelineStageFlags2, VkQueryPool, uint32_t) {
    std::unique_lock lk(g_mu);
    g_cv.wait(lk, [] { return g_gate_open; });
    g_ran++;
}
static VkResult VKAPI_CALL seen_reset_descriptor_pool(VkDevice, VkDescriptorPool, VkDescriptorPoolResetFlags) {
    g_ran_at = g_ran.load();
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL seen_end(VkCommandBuffer) {
    g_ran_at = g_ran.load();
    return VK_SUCCESS;
}
static void open_gate() {
    {
        std::lock_guard lk(g_mu);
        g_gate_open = true;
    }
    g_cv.notify_all();
}
static std::atomic<int> g_armed{0}, g_done{0};
static void watchdog() {   // (3 s, then the gate opened and the case fails)
    const int id = ++g_armed;
    std::thread([id] {
        for (int i = 0; i < 300 && g_done.load() < id; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (g_done.load() >= id) return;
        g_watchdog = true;
        open_gate();
    }).detach();
}
[[noreturn]] static void pass(const std::string& c) {   // (_Exit: the recorder may still wait on this file's mutexes)
    std::printf("PASS %s\n", c.c_str());
    std::_Exit(0);
}
[[noreturn]] static void fail(const char* what) {
    std::printf("FAIL: %s\n", what);
    std::_Exit(1);
}

static const VkCommandBuffer kCmd = H<VkCommandBuffer>(0x10);
static const VkDevice kDev = H<VkDevice>(0x20);
static const VkDescriptorPool kPool = H<VkDescriptorPool>(0x30);
static rec::DrainingMutex replay_mu;
static void timestamp() { vkCmdWriteTimestamp2(kCmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, H<VkQueryPool>(0x40), 0); }
static void packet_in_flight() {   // (one timestamp published, the recorder held in it)
    {
        std::lock_guard lk(g_mu);
        g_gate_open = false;
    }
    timestamp();
    rec::t_prod->flush();
}
static void warm_up() {
    replay_mu.lock();
    timestamp();
    replay_mu.unlock();
    g_ran = 0;
}

// ---- RX_VK_RECORDER_OWN: with a packet in flight, whether the call reached the driver before it ran (0) or after (1)
static int reset_with_packet_in_flight(uint64_t end_pos, bool own_slot, bool end_instead = false) {
    g_ran = 0, g_ran_at = -1;
    replay_mu.lock();
    packet_in_flight();
    watchdog();
    rec::g_test_producer_waits = open_gate;   // (the call waits for the recorder: the packet let run then, never before)
    rec::slot_begin(end_pos);
    {
        std::optional<rec::OwnSlot> own;
        if (own_slot) own.emplace();
        if (end_instead) vkEndCommandBuffer(kCmd);
        else vkResetDescriptorPool(kDev, kPool, 0);
    }
    rec::slot_done();
    rec::g_test_producer_waits = nullptr;
    const int at = g_ran_at;
    open_gate();
    replay_mu.unlock();
    g_done = g_armed.load();
    if (g_watchdog) fail("the call waited for the recorder held in its packet (3 s watchdog)");
    return at;
}

// ---- RX_VK_RECORDER_IDLE=wait: fake WaitOnAddress and WakeByAddressSingle
static std::mutex w_mu;
static std::condition_variable w_cv;
static bool w_woken = false, w_parked = false, w_wake_works = true;
static std::atomic<int> w_waits{0}, w_returned_at_once{0};
static bool fake_wait(volatile void* addr, void* compare, size_t size, uint32_t) {
    w_waits++;
    if (std::memcmp((const void*)addr, compare, size)) return w_returned_at_once++, true;
    std::unique_lock lk(w_mu);
    w_parked = true;
    w_cv.notify_all();
    w_cv.wait(lk, [] { return w_woken || g_watchdog.load(); });
    w_woken = false, w_parked = false;
    return true;
}
static void fake_wake(void*) {
    if (!w_wake_works) return;
    std::lock_guard lk(w_mu);
    w_woken = true;
    w_cv.notify_all();
}
static void release_parked() {
    std::lock_guard lk(w_mu);
    g_watchdog = true;
    w_cv.notify_all();
}
static bool wait_until(bool (*ok)()) {   // (3 s)
    for (int i = 0; i < 300 && !ok(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return ok();
}
static std::atomic<bool> race_armed{false};
static std::atomic<int> race_step{0};
static void race_hook() {   // (a publish between sleeping set and the wait: only the wait's compare returns it)
    int expect = 0;
    if (!race_armed.load() || !race_step.compare_exchange_strong(expect, 1)) return;
    while (race_step.load() != 2 && !g_watchdog.load()) std::this_thread::yield();
}
static bool publish_runs() {   // (one packet published while the recorder waits on W: it ran within 3 s)
    replay_mu.lock();
    timestamp();
    rec::t_prod->flush();   // (the producer does not wait for it: no kick())
    const bool ran = wait_until([] { return g_ran.load() == 1; });
    if (!ran) release_parked();
    replay_mu.unlock();
    return ran;
}

// ---- RX_VK_RECORDER_OWN with identities: two slots, each with its pools, command buffer and sets. The fakes fail a reset,
// begin or destruction of an object a held packet names, or of a slot whose GPU work has not completed
static VkCommandPool CP(int s) { return H<VkCommandPool>(0x100 + s); }
static VkCommandBuffer CB(int s) { return H<VkCommandBuffer>(0x200 + s); }
static VkDescriptorPool DP(int s) { return H<VkDescriptorPool>(0x300 + s); }
static VkDescriptorPool EX(int s) { return H<VkDescriptorPool>(0x400 + s); }
static int slot_of(const void* h, uintptr_t base) { return (int)((uintptr_t)h - base); }
static std::atomic<int> in_flight_cb[2], in_flight_set[2], in_flight_xset[2];
static std::atomic<bool> gpu_done[2];
static std::mutex bad_mu;
static std::string g_bad;
static void own_check(int s, bool busy, const char* what) {
    std::lock_guard lk(bad_mu);
    if (!g_bad.empty()) return;
    if (!gpu_done[s]) g_bad = "slot reused before its GPU work completed (slot " + std::to_string(s) + ")";
    else if (busy) g_bad = std::string(what) + " (slot " + std::to_string(s) + ")";
}
static std::atomic<int>& set_count(uintptr_t h) { return h >= 0x600 ? in_flight_xset[h - 0x600] : in_flight_set[h - 0x500]; }
static void VKAPI_CALL gated_bind(VkCommandBuffer cb, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t n, const VkDescriptorSet* sets,
                                  uint32_t, const uint32_t*) {
    {
        std::unique_lock lk(g_mu);
        g_cv.wait(lk, [] { return g_gate_open; });
    }
    for (uint32_t i = 0; i < n; i++) set_count((uintptr_t)sets[i])--;
    in_flight_cb[slot_of(cb, 0x200)]--;
}
static VkResult VKAPI_CALL id_reset_command_pool(VkDevice, VkCommandPool p, VkCommandPoolResetFlags) {
    const int s = slot_of(p, 0x100);
    own_check(s, in_flight_cb[s] > 0, "a command pool reset while a held packet records into its command buffer");
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL id_begin(VkCommandBuffer cb, const VkCommandBufferBeginInfo*) {
    const int s = slot_of(cb, 0x200);
    own_check(s, in_flight_cb[s] > 0, "a command buffer begun while a held packet records into it");
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL id_reset_descriptor_pool(VkDevice, VkDescriptorPool p, VkDescriptorPoolResetFlags) {
    const int s = slot_of(p, 0x300);
    own_check(s, in_flight_set[s] > 0, "a descriptor pool reset while a held packet binds a set from it");
    return VK_SUCCESS;
}
static void VKAPI_CALL id_destroy_descriptor_pool(VkDevice, VkDescriptorPool p, const VkAllocationCallbacks*) {
    const int s = slot_of(p, 0x400);
    own_check(s, in_flight_xset[s] > 0, "an extra descriptor pool destroyed while a held packet binds a set from it");
}
static void record_binds(int s) {   // (a set from each of the slot's pools)
    for (const uintptr_t h : {0x500u + s, 0x600u + s}) {
        in_flight_cb[s]++, set_count(h)++;
        const VkDescriptorSet set = H<VkDescriptorSet>(h);
        vkCmdBindDescriptorSets(CB(s), VK_PIPELINE_BIND_POINT_GRAPHICS, H<VkPipelineLayout>(0x700), 0, 1, &set, 0, nullptr);
    }
}
static void own_calls(uint64_t end_pos, int s, int pool_slot, bool reuse) {   // (as begin_recording and draw_begin_recording)
    rec::slot_begin(end_pos);
    {
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        rec::OwnSlot own;
        vkResetCommandPool(kDev, CP(s), 0);
        vkBeginCommandBuffer(CB(s), &bi);
        vkResetDescriptorPool(kDev, DP(pool_slot), 0);
        if (reuse) vkDestroyDescriptorPool(kDev, EX(s), nullptr);
    }
    rec::slot_done();
}
/// slot 0 used and ended; slot 1 begun, its commands held; slot 0 comes round, its GPU work completing late (unless `early`),
/// and makes its own calls (on slot 1's descriptor pool if `wrong`): the fakes' verdict
static std::string two_slots(bool wrong, bool early) {
    vkx::vkCmdBindDescriptorSets = gated_bind;
    vkx::vkResetCommandPool = id_reset_command_pool;
    vkx::vkBeginCommandBuffer = id_begin;
    vkx::vkResetDescriptorPool = id_reset_descriptor_pool;
    vkx::vkDestroyDescriptorPool = id_destroy_descriptor_pool;
    uint64_t end_pos[2] = {0, 0};
    gpu_done[0] = gpu_done[1] = true;
    replay_mu.lock();
    own_calls(end_pos[0], 0, 0, false);
    record_binds(0);
    vkEndCommandBuffer(CB(0));   // (waits: slot 0's packets run)
    end_pos[0] = rec::produced();
    gpu_done[0] = false;         // (submitted)
    own_calls(end_pos[1], 1, 1, false);
    {
        std::lock_guard lk(g_mu);
        g_gate_open = false;     // (the recorder held in slot 1's first packet)
    }
    record_binds(1);
    rec::t_prod->flush();
    watchdog();
    if (!early) {   // (recording_wait: slot 0's GPU work completes, late)
        std::thread([] { std::this_thread::sleep_for(std::chrono::milliseconds(20)), gpu_done[0] = true; }).detach();
        while (!gpu_done[0]) std::this_thread::yield();
    }
    own_calls(end_pos[0], 0, wrong ? 1 : 0, true);
    const bool held = in_flight_cb[1] == 2;
    open_gate();
    replay_mu.unlock();
    g_done = g_armed.load();
    if (g_watchdog) fail("a slot's own call waited for the recorder held in another slot's packet (3 s watchdog)");
    if (!held) fail("slot 1's packets ran before slot 0's own calls: nothing was held");
    std::lock_guard lk(bad_mu);
    return g_bad;
}

static int run_case(const std::string& c) {
    vkx::vkCmdWriteTimestamp2 = gated_timestamp;
    vkx::vkResetDescriptorPool = seen_reset_descriptor_pool;
    vkx::vkEndCommandBuffer = seen_end;
    mkwvk::g_on_log = [](const char* l) {
        if (std::strstr(l, "reused before the recorder ran its last end")) logs_own++;
        if (std::strstr(l, "no WaitOnAddress here")) logs_idle++;
    };
    const int mode = rec::mode();   // (first: it reads the switches)
    rec::g_parts = false;           // (these cases are of the drains; the hand-off by part has recorder_parts)
    std::printf("mode %d own %d idle_wait %d\n", mode, (int)rec::g_own, (int)rec::g_idle_wait);
    if (c == "env") pass(c);
    if (mode != rec::THREAD) fail("RX_VK_RECORDER=thread expected");
    if (c.starts_with("own_slots")) {   // (_wrong and _early: the fakes catch each fault)
        if (!rec::g_own) fail("RX_VK_RECORDER_OWN=1 expected");
        warm_up();
        const std::string verdict = two_slots(c == "own_slots_wrong", c == "own_slots_early");
        if (c == "own_slots" && !verdict.empty()) fail(verdict.c_str());
        if (c != "own_slots") std::printf("caught: %s\n", verdict.c_str());
        pass(c);
    }
    if (c.starts_with("own")) {
        warm_up();
        if (c == "own_skip") {
            if (!rec::g_own) fail("RX_VK_RECORDER_OWN=1 expected");
            if (reset_with_packet_in_flight(0, true) != 0) fail("the slot's own reset waited for the recorder");
        } else if (c == "own_off") {
            if (rec::g_own) fail("RX_VK_RECORDER_OWN off expected");
            if (reset_with_packet_in_flight(0, true) != 1) fail("with the switch off the reset did not wait");
        } else if (c == "own_other") {
            if (reset_with_packet_in_flight(0, true, true) != 1) fail("vkEndCommandBuffer within OwnSlot did not wait");
        } else if (c == "own_outside") {
            if (reset_with_packet_in_flight(0, false) != 1) fail("the reset outside OwnSlot did not wait");
        } else {   // (own_guard: the slot's last end not yet run by the recorder: the reset waits, logged once)
            replay_mu.lock();
            const uint64_t far_end = rec::produced() + (uint64_t(1) << 40);
            replay_mu.unlock();
            for (int i = 0; i < 2; i++)
                if (reset_with_packet_in_flight(far_end, true) != 1) fail("the guard let the reset skip the wait");
            if (logs_own != 1) fail("the guard's line not logged exactly once");
        }
        pass(c);
    }
    if (c == "idle_default") {   // (unset: the condition variable, WaitOnAddress never called)
        rec::g_wait_on_address = fake_wait, rec::g_wake_by_address = fake_wake;
        warm_up();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        warm_up();
        if (w_waits) fail("WaitOnAddress called with RX_VK_RECORDER_IDLE unset");
    } else if (c == "idle_no_hooks") {   // (=wait without the functions: off at the start, logged, the packets still run)
        if (!rec::g_idle_wait) fail("RX_VK_RECORDER_IDLE=wait expected");
        warm_up();
        if (rec::g_idle_wait || logs_idle != 1) fail("the idle wait not turned off, or not logged once, without WaitOnAddress");
    } else if (c == "idle_parked") {   // (waiting on W: a publish wakes it)
        rec::g_wait_on_address = fake_wait, rec::g_wake_by_address = fake_wake;
        warm_up();
        if (!wait_until([] { std::lock_guard lk(w_mu); return w_parked; })) fail("the recorder never waited on W");
        if (!publish_runs()) fail("a publish did not wake the recorder waiting on W (3 s)");
    } else if (c == "idle_race") {   // (a publish after sleeping is set, before the wait: the wait returns at once)
        rec::g_wait_on_address = fake_wait, rec::g_wake_by_address = fake_wake;
        rec::g_test_idle_waiting = race_hook;
        warm_up();
        race_armed = true;
        fake_wake(nullptr);   // (the parked recorder let go with nothing new: it idles again, into the armed hook)
        if (!wait_until([] { return race_step.load() == 1; })) fail("the recorder never reached its wait");
        {
            std::lock_guard lk(w_mu);
            w_woken = false;
        }
        w_wake_works = false;   // (from here: only the compare)
        replay_mu.lock();
        timestamp();
        rec::t_prod->flush();
        race_step = 2;
        const bool ran = wait_until([] { return g_ran.load() == 1; });
        if (!ran) release_parked();
        replay_mu.unlock();
        if (!ran) fail("the recorder waited on W after a publish it should have compared against (3 s)");
        if (!w_returned_at_once) fail("WaitOnAddress did not return at once on the changed W");
    } else {
        return 2;
    }
    pass(c);
}

TEST_CASE("RX_VK_RECORDER_OWN and RX_VK_RECORDER_IDLE=wait") {
    const struct { const char* name; const char* own; const char* idle; const char* parts; const char* want; } cases[] = {
        {"env", nullptr, nullptr, nullptr, "mode 3 own 0 idle_wait 0"},
        {"env", "1", "wait", nullptr, "mode 3 own 1 idle_wait 1"},
        {"env", "0", "spin", nullptr, "mode 3 own 0 idle_wait 0"},
        {"env", "off", nullptr, nullptr, "mode 3 own 0 idle_wait 0"},
        {"env", "1", "wait", "0", "mode 3 own 1 idle_wait 1"},
        {"own_skip", "1", nullptr, nullptr, nullptr}, {"own_off", nullptr, nullptr, nullptr, nullptr},
        {"own_off", "0", nullptr, nullptr, nullptr}, {"own_other", "1", nullptr, nullptr, nullptr},
        {"own_outside", "1", nullptr, nullptr, nullptr}, {"own_guard", "1", nullptr, nullptr, nullptr},
        {"idle_default", nullptr, nullptr, nullptr, nullptr}, {"idle_no_hooks", nullptr, "wait", nullptr, nullptr},
        {"idle_parked", nullptr, "wait", nullptr, nullptr}, {"idle_race", nullptr, "wait", nullptr, nullptr},
        {"own_slots", "1", nullptr, nullptr, nullptr},
        {"own_slots_wrong", "1", nullptr, nullptr, "caught: a descriptor pool reset while a held packet binds a set from it (slot 1)"},
        {"own_slots_early", "1", nullptr, nullptr, "caught: slot reused before its GPU work completed (slot 0)"},
    };
    for (const auto& k : cases) {
        INFO(k.name, " own ", k.own ? k.own : "-", " idle ", k.idle ? k.idle : "-", " parts ", k.parts ? k.parts : "-");
        std::string out;
        const int rc = in_child([&] {
            for (const char* s : {"RX_VK_RECORDER_SPIN_US", "RX_VK_RECORDER_RING_MB", "RX_VK_RECORDER_POISON"}) unsetenv(s);
            ScopedEnv a("RX_VK_RECORDER", "thread"), b("RX_VK_RECORDER_STATS", "0"), o("RX_VK_RECORDER_OWN", k.own),
                i("RX_VK_RECORDER_IDLE", k.idle), p("RX_VK_RECORDER_PARTS", k.parts);
            return run_case(k.name);
        }, &out);
        INFO(out);
        CHECK(rc == 0);
        if (k.want) CHECK(out.find(k.want) != std::string::npos);
        if (std::string(k.name) == "env" && k.own && !std::strcmp(k.own, "1")) {   // (the log line names the switches)
            if (k.parts) CHECK((out.find("(RX_VK_RECORDER_OWN=1)") != std::string::npos && out.find("(RX_VK_RECORDER_IDLE=wait)") != std::string::npos));
            else CHECK((out.find("; RX_VK_RECORDER_OWN=1") != std::string::npos && out.find("the recorder waits on the ring after") != std::string::npos));
        }
    }
}
