// A capture's GPU wait for its late pages is timed apart from its other work, and the 600-take log line names it (issue
// 995: with a small mirror budget "retires and stamps" read 2.4-3 ms a capture, and nothing said it was the replay thread
// waiting for the GPU). Text of vk_memory.cpp take_capture.
#include "check.h"
#include "source_text.h"
#include <regex>
static std::string take() { return src_block(read_repo_file("gpu/vk/vk_memory.cpp"), "bool take_capture("); }

TEST_CASE("retires and stamps start after the lock") {
    const std::string t = take();
    const size_t lock = src_at(t, "std::lock_guard lk(pools_mu);");
    REQUIRE(lock != std::string::npos);
    CHECK(src_has(t.substr(lock, 300), "st_tk_lock +="));
    CHECK(std::regex_search(t, std::regex("st_tk_stamp \\+= std::chrono::duration<double, std::milli>\\(tk1 - tk_locked\\)")));
}

TEST_CASE("the log line names the wait and resets it") {
    const std::string t = take();
    std::smatch line;
    REQUIRE(std::regex_search(t, line, std::regex("logf\\(\"vk: a capture taken \\(ms\\):[\\s\\S]*?\\);")));
    const std::string l = line.str();
    CHECK(src_has(l, "GPU wait for late pages"));
    CHECK(src_has(l, "pools lock"));
    CHECK(src_has(l, "st_tk_late / 600"));
    CHECK(src_has(t, "st_tk_late = st_tk_lock = 0, st_tk_late_n = 0;"));
}
