// The write-back checks' guest memory, mirror and shadow in words, and the shadow lists vk_memory.cpp's report functions
// fill (stale_shadow.cpp, pending_capture.cpp). cw_mode: RX_VK_WB_CPU_WORDS_FAST's (0 off, 1 on, 2 both, compared).
#pragma once
#include "check.h"
#include "std_all.h"
#include "wb_cpu_words_fast.h"
namespace wb_cpu_words_fast = mkwvk::wb_cpu_words_fast;
constexpr uint64_t kPageShift = 12;
int cw_mode = 0;
int wb_cpu_words_fast_mode() { return cw_mode; }
wb_cpu_words_fast::Stats st_cw_fast;
void logf(const char*, ...) {}
bool mirror_on() { return true; }
std::mutex shadow_written_mu;
std::vector<uint32_t> shadow_written_pages, shadow_written_collected_list, shadow_written_by_replay, shadow_forgotten_last;
bool shadow_written_all = false, shadow_forgotten_all = false;
int64_t st_wbd_known_game = 0, st_wbd_known_collected = 0, st_wbd_known_replay = 0;
void shadow_written_to(std::vector<uint32_t>& list, const uint32_t* pages, int64_t n);
std::vector<uint32_t> guest, mirror, shadow;
static void clear_lists() {
    shadow_written_pages.clear(), shadow_written_collected_list.clear(), shadow_written_by_replay.clear();
    shadow_written_all = false;
}
