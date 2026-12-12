// The presenter thread (every PC but under Streamline's loader), read in vk_replay.cpp/vk_main.cpp: present_image alone hands
// a present over (with its Reflex and Anti-Lag ids), the presenter waits for the copy's fence with a limit, presents on the
// presents' own queue under its lock, waits under FIFO with a limit, and never makes a swapchain; remakes wait for it idle.
#include "check.h"
#include "source_text.h"
#define HAS(t, n) CHECK_MESSAGE(src_has(t, n), n)
#define LACKS(t, n) CHECK_MESSAGE(!src_has(t, n), n)
#define BEFORE(t, a, b) CHECK_MESSAGE(src_at(t, a) < src_at(t, b), a, " before ", b)

TEST_CASE("the presenter thread's hand-over, waits, locks and remakes") {
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp"), main_cpp = read_repo_file("gpu/vk/vk_main.cpp");
    const std::string out = src_block(replay, "static bool present_out(uint32_t index, std::unique_lock<decltype(dev.present_mu)>& qk, OutputTrialSource trial, bool preview_path) {");
    const std::string hand = out.substr(0, src_at(out, "present_hand_off("));
    for (const char* n : {"const bool hand_off = present_copy_done && present_thread_on();", "if (hand_off) {", "qk.unlock();",
                          "static_cast<const VkPresentIdKHR*>(pi.pNext)->pPresentIds[0]", "if (reflex_id) reflex_present_handed_off();"})
        HAS(hand, n);
    HAS(out, "present_hand_off(index, present_copy_done, reflex_id, antilag_id, frame, gate);");
    const std::string rest = out.substr(src_at(out, "present_hand_off("));
    HAS(rest, "qk.unlock();\n        present_thread_drain();\n        qk.lock();");
    BEFORE(rest, "present_thread_drain();", "vkQueuePresentKHR");
    const std::string image = src_block(replay, "void present_image_with_trial(VkImage src, uint32_t sw, uint32_t sh, const int crop[4], VkImageView view,\n                              bool source_srgb, bool allow_scale, OutputTrialSource trial, VkFormat framegen_format) {");
    HAS(image, "present_copy_done = probe.copy_fence = f.done;\n    present_out(index, qk, trial, preview_path);\n"
               "    present_copy_done = probe.copy_fence = VK_NULL_HANDLE;");
    for (const char* site : {"reflex_swapchain_stale() || hdr_changed || vsync_changed) {", "if (res == VK_ERROR_OUT_OF_DATE_KHR) {",
                             "if (presenter_surface_lost.exchange(false", "    if (res == VK_ERROR_SURFACE_LOST_KHR) {"}) {
        CAPTURE(site);
        const std::string at = image.substr(src_at(image, site));
        if (src_has(site, "SURFACE_LOST_KHR) {")) {
            BEFORE(at, "present_thread_drain();", "invalidate_lost_surface(res);");
            continue;
        }
        BEFORE(at, "present_thread_drain();", "std::lock_guard qk(dev.present_mu);");
        if (src_has(site, "presenter_surface_lost")) {
            BEFORE(at, "std::lock_guard qk(dev.present_mu);", "invalidate_lost_surface(VK_ERROR_SURFACE_LOST_KHR);");
            BEFORE(at, "invalidate_lost_surface(VK_ERROR_SURFACE_LOST_KHR);", "return;");
        }
    }
    const std::string commit = src_block(replay, "bool present_commit(");
    HAS(commit, "present_out(p.index, qk);");
    LACKS(commit, "present_copy_done");
    const std::string give = src_block(replay, "void present_hand_off(uint32_t index, VkFence done, uint64_t reflex_id, uint64_t antilag_id, OutputTrialFrame trial, uint64_t gate) {");
    HAS(src_block(replay, "bool presenter_wait_idle(std::unique_lock<std::mutex>& lk, int limit_ms = 0) {"), "presenter.cv.wait(lk, idle);");
    BEFORE(give, "presenter_wait_idle(lk);", "presenter.busy = true");
    HAS(give, "presenter.reflex_id = reflex_id;");
    HAS(src_block(replay, "bool present_thread_drain() {"), "presenter_wait_idle(lk, 5000)");
    const std::string loop = src_block(replay, "void presenter_loop() {");
    for (const char* n : {"const uint64_t reflex_id = presenter.reflex_id;", "const bool reflex = reflex_id > next_id;",
                          "pi.pNext = dev.present_wait || reflex ? &pid : nullptr;", "if (reflex) reflex_present_end(id);",
                          "vkQueuePresentKHR(own ? dev.present_queue : dev.queue, &pi)", "std::unique_lock q(own ? dev.present_queue_mu : dev.present_mu);",
                          "std::lock_guard pq(dev.presenter_queue_mu);", "wait_for_present(dev.device, sc, target, 20000000ull)",
                          "dev.swap_mode == VK_PRESENT_MODE_FIFO_KHR", "presenter.busy = false", "notify_all"})
        HAS(loop, n);
    for (const char* n : {"UINT64_MAX", "create_swapchain", "reflex_presented"}) LACKS(loop, n);
    BEFORE(loop, "vkQueuePresentKHR", "if (reflex) reflex_present_end(id);");
    BEFORE(loop, "presenter_wait_copy(done)", "std::unique_lock q(own");
    BEFORE(loop, "std::unique_lock q(own", "std::lock_guard pq(dev.presenter_queue_mu);");
    const std::string copy = src_block(replay, "bool presenter_wait_copy(VkFence done) {");
    LACKS(copy, "UINT64_MAX");
    HAS(copy, "100000000ull");
    HAS(copy, "VK_ERROR_DEVICE_LOST");
    HAS(src_block(replay, "void device_wait_idle_locked() {"), "std::lock_guard pr(dev.presenter_queue_mu);");
    const std::string finish = src_block(replay, "void present_finish(VkResult res, bool on_presenter) {");
    for (const char* n : {"on_presenter && (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR)", "swap_resize",
                          "on_presenter && res == VK_ERROR_SURFACE_LOST_KHR", "presenter_surface_lost.store(true"})
        HAS(finish, n);
    const std::string make = src_block(main_cpp, "bool create_swapchain(uint32_t width, uint32_t height) {");
    std::string first = make.substr(make.find('{') + 1);   // (its first statement: not made while a present is in the making)
    while (first.find_first_not_of(" \n") != std::string::npos && first.substr(first.find_first_not_of(" \n"), 2) == "//")
        first = first.substr(first.find('\n', first.find_first_not_of(" \n")));
    const std::string want = "if (!swapchain_made_ready()) return false;";
    CHECK(first.substr(first.find_first_not_of(" \n"), want.size()) == want);
    LACKS(make, "presenter_family");
    const std::string on = src_block(replay, "bool present_thread_on() {");
    LACKS(on, "getenv");
    HAS(on, "static const bool on = !dlssg_loaded();");
    HAS(on, "return on;");
    LACKS(src_block(main_cpp, "bool create_device() {"), "presenter_queue_pick");   // (no second queue for the presenter)
    LACKS(main_cpp, "presenter_family");
}
