// DLSS Frame Generation through Streamline: the hold's time (vk_replay.cpp's own lines: the present job's writes on the
// render thread, the game's thread's in present_tagged without Threaded rendering, what do_present declares and takes, the
// hold in present_image_with_trial). A game frame's present is held once with its job's time and wait; not on the game's
// own thread, not for a present made outside do_present or on another thread meanwhile, not without the game's picture or
// with Streamline off; frame generation's clock (#2184) reads every present's time.
#include "std_all.h"
#include "check.h"
typedef struct VkImage_T* VkImage;
static VkImage const image = reinterpret_cast<VkImage>(uintptr_t(1));
static bool async = true, streamline = true;
[[maybe_unused]] static bool async_on() { return async; }
[[maybe_unused]] static bool dlssg_active() { return streamline; }
void present_image_with_trial(VkImage src);
static int holds = 0, elsewhere = -1;
static long long held_at = -1, held_wait = -1;
static void dlssg_hold(int64_t game_at, int64_t game_wait) {
    holds++, held_at = game_at, held_wait = game_wait;
    if (elsewhere < 0) {   /* another thread presents during this one's do_present (in vk_replay.cpp after the hold, which
                              keeps present_image_mu): not with this one's time */
        elsewhere = 0;
        std::thread([] { const int before = holds; present_image_with_trial(image); elsewhere = holds - before; }).join();
    }
}
struct QueueLock { void lock() {} void unlock() {} };
int64_t present_game_at = 0;
int64_t present_perf_host = 0;   // (PerfInstr T1: carried with the present, as game_at)
int64_t present_game_wait = 0;
#include "cut/hold_decls.inc"
static long long recorded = 0;   // (stands in for framegen_record's reads)
void present_image_with_trial([[maybe_unused]] VkImage src) {
    QueueLock qk;
#include "cut/hold_hold.inc"
}
void do_present(VkImage src) {
#include "cut/hold_scope.inc"
    {
#include "cut/hold_take.inc"
        recorded += game_at + game_wait;
    }
    present_image_with_trial(src);
}
struct Job { int64_t game_at = 0, game_wait = 0; };
void render_thread_present(const Job& j, VkImage src = image) {
#include "cut/hold_render_at.inc"
#include "cut/hold_render_wait.inc"
    do_present(src);
}
void game_thread_present(int64_t game_at) {
    (void)game_at;
#include "cut/hold_game.inc"
    do_present(image);
}
// (what the run said: the holds so far and the last one's time and wait, by step)
static std::map<std::string, std::string> said;
static void say(const char* step, const std::string& what) { said[step] = what; }
static std::string n3(int a, long long b, long long c) { return std::to_string(a) + " " + std::to_string(b) + " " + std::to_string(c); }
static void run_presents() {
    async = true;
    present_pause_display = 11;
    render_thread_present(Job{1000, 250});
    CHECK(present_pause_display == 0);
    say("render", n3(holds, held_at, held_wait));
    say("elsewhere", std::to_string(elsewhere));
    async = false;
    game_thread_present(2000);
    say("game", std::to_string(holds));
    async = true;
    present_image_with_trial(image);
    say("outside", std::to_string(holds));
    render_thread_present(Job{3000, 10}, nullptr);
    say("nothing", std::to_string(holds));
    streamline = false;
    render_thread_present(Job{4000, 20});
    say("off", std::to_string(holds));
    say("clock", std::to_string(recorded));
}

TEST_CASE("a game frame's present under Streamline is held once, with its present job's time and wait") {
    run_presents();
    CHECK_MESSAGE(said["render"] != "0 -1 -1", "a game frame's present is never held: do_present took the job's time before the hold reads it");
    CHECK_MESSAGE(said["elsewhere"] == "0", "a present made on another thread during another's do_present is held too, with that one's time");
    CHECK_MESSAGE(said["render"] == "1 1000 250", "the hold is not given the present job's time and wait once");
    CHECK_MESSAGE(said["game"] == "1", "without Threaded rendering a game frame's present is held on the game's own thread");
    CHECK_MESSAGE(said["outside"] == "1", "a present made outside do_present (present_image) is held");
    CHECK_MESSAGE(said["nothing"] == "1", "a present without the game's picture is held");
    CHECK_MESSAGE(said["off"] == "1", "a present is held with Streamline's frame generation off");
    // (1000 + 250, 2000, 3000 + 10 and 4000 + 20)
    CHECK_MESSAGE(said["clock"] == "10280", "frame generation's clock does not read every present job's time and wait");
}
