// The uniform snapshot's guard (vk_memory.cpp, cut) against a plain list: a range the GPU writes in this submission, or
// in an earlier one it has not done, is reported (uniform_range then binds it in place), kept through split_part's parts,
// let go once the GPU is done; nothing noted with the snapshot off.
#include "check.h"
#include "std_all.h"
#include <random>
static bool snapshot = true;
bool uniform_snapshot_on() { return snapshot; }
uint64_t mem_rec_value = 0, mem_rec_high = 0, mem_completed = 0;
#include "cut/ub_gpu_write_guard.inc"

static uint64_t gpu_done = 0, sub_value = 0;
static void part() { memory_recording_value(sub_value, gpu_done); }   // (begin_recording)
static void submission(uint64_t value) { sub_value = value, part(), memory_gpu_writes_begin(); }
struct Ref { uint64_t lo, hi, value; };
static std::vector<Ref> ref;
static void note(uint64_t at, uint64_t n) {
  memory_gpu_writes_note(at, n);
  if (at && n) ref.push_back({at, at + n, sub_value});
}
static bool ref_written(uint64_t at, uint64_t n) {
  for (const Ref& r : ref)
    if (at < r.hi && r.lo < at + n && (r.value == sub_value || r.value > mem_completed)) return true;
  return false;
}

TEST_CASE("the snapshot off: no GPU write is noted") {
  snapshot = false;
  submission(1);
  memory_gpu_writes_note(0x100000, 0x400);
  CHECK_FALSE(memory_gpu_writes_any());
  CHECK(memory_gpu_written(0x100200, 0x40) == 0);
  snapshot = true;
}

TEST_CASE("GPU writes in this submission or one still on the GPU are reported, and let go once done") {
  // (0: not written; 1: in this submission; 2: in one the GPU has not done)
  submission(1);
  CHECK_FALSE(memory_gpu_writes_any());
  CHECK(memory_gpu_written(0x100000, 0x100) == 0);
  note(0x100000, 0x400);   // (a buffer copy, then uniform ranges against it)
  CHECK(memory_gpu_written(0x100200, 0x40) == 1);
  CHECK(memory_gpu_written(0x0ffff0, 0x20) == 1);
  CHECK(memory_gpu_written(0x100400, 0x40) == 0);
  CHECK(memory_gpu_written(0x0fffc0, 0x40) == 0);
  part();   // (split_part: notes kept)
  note(0x200000, 0x1000);
  part();
  CHECK(memory_gpu_written(0x200ff0, 0x10) == 1);
  CHECK(memory_gpu_written(0x100000, 0x10) == 1);
  note(0x300000, 0x100), note(0x300100, 0x100), note(0x300400, 0x100), note(0x3000c0, 0x400);
  CHECK(memory_gpu_written(0x3004f0, 0x10) == 1);
  CHECK(memory_gpu_written(0x300500, 0x100) == 0);
  std::mt19937_64 rng(12345);
  for (int i = 0; i < 3000; i++) {
    const uint64_t at = 0x1000000 + ((rng() % 0x4000000) & ~0xfull), n = 1 + rng() % 0x3000;
    if (rng() % 3 == 0) note(at, n);
    const uint64_t q = 0x1000000 + ((rng() % 0x4000000) & ~0xfull), qn = 16 + rng() % 0x1000;
    REQUIRE((memory_gpu_written(q, qn) != 0) == ref_written(q, qn));
  }
  submission(2);   // (the GPU not done with submission 1)
  CHECK(memory_gpu_written(0x100200, 0x40) == 2);
  CHECK(memory_gpu_written(0x200ff0, 0x10) == 2);
  CHECK(memory_gpu_written(0x100400, 0x40) == 0);
  note(0x500000, 0x10);
  CHECK(memory_gpu_written(0x500008, 0x8) == 1);
  note(0x1003c0, 0x100);   // (over the end of submission 1's copy: now this one's)
  CHECK(memory_gpu_written(0x100000, 0x10) == 1);
  gpu_done = 1;
  part();
  CHECK(memory_gpu_written(0x200ff0, 0x10) == 0);
  CHECK(memory_gpu_written(0x500008, 0x8) == 1);
  submission(3);
  CHECK(memory_gpu_written(0x200ff0, 0x10) == 0);
  CHECK(memory_gpu_written(0x500008, 0x8) == 2);
  CHECK(memory_gpu_written(0x100000, 0x10) == 2);
  gpu_done = 2;
  part();
  CHECK(memory_gpu_written(0x500008, 0x8) == 0);
  gpu_done = 3;
  submission(4);
  CHECK_FALSE(memory_gpu_writes_any());
  gpu_done = 4;   // (a submission whose value the GPU passed already, as bench_replay's)
  submission(4);
  note(0x600000, 0x40);
  CHECK(memory_gpu_written(0x600010, 0x10) == 1);
  submission(5);
  CHECK(memory_gpu_written(0x600010, 0x10) == 0);
  ref.clear();   // (submissions with the GPU some behind: no write it has not done is let go)
  for (uint64_t v = 5; v < 65;) {
    for (int i = 0; i < 200; i++) {
      const uint64_t at = 0x1000000 + ((rng() % 0x400000) & ~0xfull), n = 1 + rng() % 0x3000;
      if (rng() % 4 == 0) note(at, n);
      if (rng() % 16 == 0) {
        if (gpu_done + 1 < v && rng() % 2) gpu_done++;
        part();
      }
      const uint64_t q = 0x1000000 + ((rng() % 0x400000) & ~0xfull), qn = 16 + rng() % 0x1000;
      if (ref_written(q, qn)) REQUIRE(memory_gpu_written(q, qn) != 0);
    }
    v++;
    if (gpu_done + 1 < v && rng() % 3 == 0) gpu_done += 1 + rng() % (v - 1 - gpu_done);
    submission(v);
  }
}
