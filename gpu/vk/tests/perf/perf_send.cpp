// The game-side performance sender (perf_report.cpp send_summary, send_pending, write_summary, cut): a busy relay stops the
// retry pass (issue 1265), the exit send never waits behind an in-flight send, a full queue drains when the relay recovers.
#include "check.h"
#include "gpu/vk/perf_report.h"
#include "std_all.h"
#include <filesystem>
#include <fstream>

namespace pr = mkwvk::perf_report;
namespace fsys = std::filesystem;

/* stand-ins for what perf_report.cpp gives these functions */
static fsys::path folder;
static std::string send_url = "https://relay/telemetry/perf";
static std::mutex send_mu;
static bool keep_sent = false;
static std::atomic<bool> shutting_down{false};
constexpr int kMaxPending = 48, kDrainPerSummary = 12;
static int post_status = 429, posts = 0;
static void logf(const char*, ...) {}
static bool organized_game() { return false; }

/* the host's table as far as send_summary reads it (vk_api.h MkwVkHost, version 51's builder_perf_send): the builder
   posts every summary; the game starts no curl of its own */
struct StubHost { std::uint32_t version; int (*builder_perf_send)(const char* path); };
static int stub_send(const char*) { posts++; return post_status; }
static const StubHost served{80, stub_send};
namespace mkwvk { static const StubHost* host = &served; }

namespace mkwvk {
#include "cut/perf_send.inc"
}
using mkwvk::send_summary;
using mkwvk::send_pending;
using mkwvk::write_summary;


static void queue(const char* name) {
    fsys::create_directory(folder / "perf_pending");
    std::ofstream f(folder / "perf_pending" / (std::string(name) + ".json"));
    f << "{}";
}
static int left() {
    int n = 0;
    std::error_code ec;
    for (fsys::directory_iterator it(folder / "perf_pending", ec), end; !ec && it != end; it.increment(ec))
        n += it->path().extension() == ".json";
    return n;
}

TEST_CASE("the sender's keep, drop and retry") {
    TempDir tmp;
    folder = tmp.path;
    logf("");
    for (const char* n : {"100.json", "200.json", "300.json"}) queue(n);
    /* no builder serves the game: nothing is posted (no curl of its own), every summary waits */
    mkwvk::host = nullptr;
    post_status = 200, posts = 0;
    send_pending();
    CHECK_MESSAGE(!(posts != 0 || left() != 3), "no builder: ? POSTs, ? summaries left (want 0, 3)");
    mkwvk::host = &served;

    post_status = 429, posts = 0;
    send_pending();
    CHECK_MESSAGE(!(posts != 1 || left() != 3), "a busy relay got ? POSTs, ? summaries left (want 1, 3)");

    post_status = 200, posts = 0;
    send_pending();
    CHECK_MESSAGE(!(posts != 3 || left() != 0), "a working relay got ? POSTs, ? summaries left (want 3, 0)");

    /* the exit's send with a curl still in flight: it must not wait for that curl's turn */
    queue("400");
    post_status = 200, posts = 0;
    shutting_down = true;
    std::unique_lock<std::mutex> held(send_mu);
    std::atomic<bool> done{false};
    std::thread t([&] { send_summary("400"); done = true; });
    for (int i = 0; i < 100 && !done; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (!done) {
        FAIL_CHECK("the exit send waited behind an in-flight send");
        std::_Exit(1);   /* the thread is still blocked */
    }
    t.join();
    held.unlock();
    CHECK_MESSAGE(!(posts != 0 || left() != 1), "the deferred exit send posted ? times, ? summaries left (want 0, 1)");

    /* a full queue with a recovered relay: the periodic writer drains older files and keeps the new one */
    {
        for (int i = 0; i < kMaxPending; i++) {
            char n[16];
            std::snprintf(n, sizeof n, "old%03d", i);
            queue(n);
        }
        post_status = 200, posts = 0;
        keep_sent = true;
        write_summary(folder, "fresh", "{}");
        keep_sent = false;
        const bool kept = fsys::exists(folder / "perf_sent" / "fresh.json");
        CHECK_MESSAGE(!(!kept || left() >= kMaxPending || posts <= kDrainPerSummary), "a full queue kept ? waiting with ? POSTs, fresh kept=?");
        fsys::remove_all(folder / "perf_sent");
    }

    /* the same full queue while the relay is busy: one attempt, not one per queued file */
    {
        for (int i = 0; left() < kMaxPending; i++) {
            char n[16];
            std::snprintf(n, sizeof n, "extra%03d", i);
            queue(n);
        }
        post_status = 429, posts = 0;
        write_summary(folder, "later", "{}");
        CHECK_MESSAGE(!(posts > 1), "a busy relay got ? POSTs from the periodic drain (want 1)");
    }

}
