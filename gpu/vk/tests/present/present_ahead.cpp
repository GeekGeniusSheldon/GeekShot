// Frame generation 2x and more: a paced set's copies go to the GPU together and only its presents wait for their times
// (#1702), where the swapchain has a spare image for each of the set's frames (vk_framegen.cpp present_ahead_wanted, cut).
#include "check.h"
#include "source_text.h"
#include "cut/present_ahead_wanted.inc"

TEST_CASE("present ahead for a paced set with a spare image for each frame") {
    CHECK(present_ahead_wanted(true, 2, 2));
    CHECK(present_ahead_wanted(true, 2, 3));
    CHECK(present_ahead_wanted(true, 3, 3));
    CHECK(present_ahead_wanted(true, 4, 4));
    CHECK_FALSE(present_ahead_wanted(false, 2, 2));   // frame pacing off
    CHECK_FALSE(present_ahead_wanted(true, 1, 2));    // no made frame
    CHECK_FALSE(present_ahead_wanted(true, 3, 2));    // a chain made for 2x
    CHECK_FALSE(present_ahead_wanted(true, 4, 3));
    CHECK_FALSE(present_ahead_wanted(true, 2, 1));    // a second acquire would time out
    CHECK_FALSE(present_ahead_wanted(true, 2, 0));
}

TEST_CASE("the copy is submitted, then a deferred present stops; present_commit skips an old swapchain's image") {
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp");
    const std::string display = src_block(read_repo_file("gpu/vk/vk_framegen.cpp"), "void display_main(");
    for (const char* n : {"present_ahead_wanted(", "dev.swap_spare", "if (!present_commit("}) CHECK_MESSAGE(src_has(display, n), n);
    const std::string image = src_block(replay, "void present_image_with_trial(VkImage src, uint32_t sw, uint32_t sh, const int crop[4], VkImageView view,\n                              bool source_srgb, bool allow_scale, OutputTrialSource trial, VkFormat framegen_format) {");
    CHECK(src_at(image, "frame_tail_submit(si, f.done, ") < src_at(image, "if (present_defer_into)"));
    CHECK(src_at(image, "if (present_defer_into)") < src_at(image, "present_out(index, qk, trial, preview_path)"));
    const std::string commit = src_block(replay, "bool present_commit(");
    CHECK(src_at(commit, "p.swapchain != dev.swapchain") < src_at(commit, "present_out("));
}
