// The timeline's values (vk_replay.cpp: do_submit, do_present's value, the ordered and queued paths, cut): each
// submission and present signals a new value in order across normal replay, frame dumps (legacy) and the queue; a present
// with a reserved value takes no second one; the synchronous branches keep their order lock.
#include "check.h"
#include "source_text.h"
#include "std_all.h"
std::atomic<uint64_t> pushed{0}, q_values{0};
uint64_t present_value = 0, last = 0;
unsigned allocations = 0;
void signal(uint64_t v) {
  REQUIRE(v > last);
  last = v, pushed = v, allocations++;
}
struct TurfActorSnapshot {};
struct FocalSnapshot {};
bool run_submit(const uint64_t*, int, uint64_t value, uint64_t, bool, TurfActorSnapshot, FocalSnapshot) { return signal(value), true; }
void submit_job(std::vector<uint64_t>&, uint64_t value, uint64_t, const TurfActorSnapshot&, const FocalSnapshot&) { signal(value); }
#include "cut/tm_do_submit.inc"
void direct_present() {
#include "cut/tm_direct_present.inc"
  signal(value);
}
void ordered_submit() {
  std::vector<uint64_t> h;
  uint64_t queue = 0;
  TurfActorSnapshot turf_actor;
  FocalSnapshot focal_state;
#include "cut/tm_ordered_submit.inc"
}
void ordered_present() {
#include "cut/tm_ordered_present.inc"
  const auto reserved = q_values.load();
  direct_present();
  REQUIRE(q_values.load() == reserved);
}
enum Kind { JOB_SUBMIT, JOB_PRESENT };
struct Job { Kind kind; uint64_t value = 0; };
void queued(Kind kind) {
  Job j{kind};
#include "cut/tm_enqueue.inc"
  if (kind == JOB_PRESENT) {
    present_value = j.value;
    const auto reserved = q_values.load();
    direct_present();
    REQUIRE(q_values.load() == reserved);
  } else {
    signal(j.value);
  }
}

TEST_CASE("timeline values across ordered, dump/legacy and queued paths") {
  for (unsigned frame = 0; frame < 100; frame++) {   // (normal replay, a frame dump's legacy replay, normal again)
    ordered_submit(), ordered_present(), do_submit(nullptr, 0, {}, {}), direct_present(), ordered_submit(), ordered_present();
  }
  CHECK((last == 600 && q_values == 600 && allocations == 600));
  for (unsigned i = 0; i < 100; i++) do_submit(nullptr, 0, {}, {}), direct_present(), queued(JOB_SUBMIT), queued(JOB_PRESENT);
  CHECK((last == 1000 && q_values == 1000 && allocations == 1000));
  q_values = 1100;   // (ordered work allocated ahead of the last submission)
  do_submit(nullptr, 0, {}, {});
  CHECK((last == 1101 && q_values == 1101));
  const std::string s = read_repo_file("gpu/vk/vk_replay.cpp");
  for (const char* f : {"void submit_q(", "void present_tagged("}) {
    const std::string body = src_block(s, f), branch = body.substr(src_at(body, "    if (!async_on()) {"));
    CHECK_MESSAGE(src_at(branch, "sync_order_mu") < src_at(branch, "if (sync_waits_on())"), f);
  }
}
