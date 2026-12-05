"""RX_VK_LATE_BY_PART: a capture's page is late only while the PART that last wrote it back is not done on the GPU, not
while its whole submission is (gpu/vk/late_replay.h landed_by_part, gpu/vk/vk_memory.cpp late_landed_by_part, its three
callers, and vk_replay.cpp's vk_parts_reached / vk_part_seq).

A submission is recorded in parts, each submitted at its end with the write-backs of what the GPU wrote in it
(memory_end_submission). With Skip Upscaler Wait on, the game makes the next captures while the frame before's upscale and
HUD, its last parts, are still on the GPU: by its submission, a page that frame wrote back early was late at nearly every
capture, and each one took a stamp block or a wait for the frame before's whole submission. By its part, it is not late:
the part is done, so its write-backs are in guest memory and in the capture's copy.

The fixture compiles the rule, the page tables and wb_pages_note, late_landed_by_part and late_by_part_on, vk_parts_reached
and vk_part_seq (with a stand-in timeline and part map), and capture_late_at_replay, all cut from the source, and plays
one frame of parts:

  - a page written back by a part done by the timeline is not late, though its submission is not done; one by a part not
    done, one written in place by a submission not done, one by a part not submitted yet (no place) stay late, as before;
    a page written back by a done part and then again by one not done is late (its newest note decides);
  - recordings that overlap (part 9 submitted before part 8): each page asks its own part, so a page of part 8 is late
    while one of part 9 is not (an answer of "every part up to N is done" would call part 8's done);
  - no timeline (RX_VK_PER_QUEUE_FENCES=0, none made, the counter unreadable) or no part: nothing changes;
  - the take (capture_late_at_replay) completes the late list by the timeline as the capture read it (late_reached): a
    page whose part was done then is not added, one whose part was not, or that a part recorded since writes back, is;
    pages late at the capture stay; with late_reached 0 (the switch at 0 at the capture) the list is main's.

Then the source (each place is where the rule must be, in the order it needs):
  - capture_make reads the timeline before it takes the page tables' lock and before it copies the pages, and asks the
    rule for each page it would call late; late_fix_build reads it before it copies the late pages again and asks it
    after a write in place has had its say, for pages it copies again only; the take asks it in complete's lambda;
  - why one part is enough: every write-back of a page is noted in memory_end_submission, and each of its calls in
    vk_replay.cpp is followed by its part's submit_recording, before any other part is ended or submitted and without
    replay_mu let go between; submit_recording is the one place a recording gets its place on the timeline (++rec_seq).
    So a page's earlier notes have earlier places, and the newest one's part being done means all of them are;
  - the switch has its row.

python -I -B tests/test_late_by_part.py [--cxx g++ / clang++ / cl] (default: $CXX, else g++)
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import block, between   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/page_marks.h"
#include "gpu/vk/late_replay.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <vector>
#define CHECK(ok) do { if (!(ok)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #ok); std::exit(1); } } while (0)
constexpr uint64_t kPageShift = 12, kChunkPages = 512, kPages = 1u << 14;
// ---- vk_replay.cpp's side: the recordings' timeline and the part map, stand-ins ----
using VkSemaphore = uintptr_t;
using VkDevice = uintptr_t;
enum VkResult { VK_SUCCESS = 0, VK_ERROR_DEVICE_LOST = -4 };
constexpr uintptr_t VK_NULL_HANDLE = 0;
struct Dev { VkDevice device = 7; } dev;
VkSemaphore rec_timeline = 0x77;
uint64_t timeline_now = 0;              // (the recordings' timeline's counter)
VkResult counter_result = VK_SUCCESS;
VkResult vkGetSemaphoreCounterValue(VkDevice, VkSemaphore s, uint64_t* v) {
    CHECK(s == rec_timeline);
    if (counter_result == VK_SUCCESS) *v = timeline_now;
    return counter_result;
}
bool fences_off = false;
bool per_queue_fences_off() { return fences_off; }
std::mutex rec_map_mu;
std::map<uint64_t, uint64_t> part_rec;   // (part -> its place on the timeline, as submit_recording maps it)
@PARTS@
// ---- vk_memory.cpp's side ----
using VkBuffer = uintptr_t;
struct VmaAllocationT {};
using VmaAllocation = VmaAllocationT*;
void logf(const char*, ...) {}
std::mutex wb_pages_mu;
@WBPAGES@;
WbPages wb_pages, wb_parts, wb_direct;
void (*wb_writers_hook)(uint64_t, uint64_t, uint64_t, uint64_t) = nullptr;
mkwvk::PageMarks<kPages, kChunkPages> wb_ever;
@WBNOTE@
@CAPTURE@;
@BYPART@
bool mirror_on() { return true; }
bool mem_check_on() { return false; }
struct { void late_at_replay(size_t) {} } the_check;
decltype(the_check)& mem_checker() { return the_check; }
@ATREPLAY@

void back(uint64_t page, uint64_t value, uint64_t part) {   // (a mirror's write-back noted by part `part` of submission `value`)
    wb_pages_note(page << kPageShift, (page + 1) << kPageShift, value, part);
}
void in_place(uint64_t page, uint64_t value) { wb_pages_note(page << kPageShift, (page + 1) << kPageShift, value, 0); }
bool landed(uint64_t page, uint64_t done) {   // (late_landed_by_part as the capture asks it: the timeline read first)
    const uint64_t reached = late_by_part_on() ? vk_parts_reached() : 0;
    std::lock_guard lk(wb_pages_mu);
    return late_landed_by_part(page, done, reached);
}
uint8_t buffer[4096];

int main() {
    const bool on = late_by_part_on();
    // (the pure rule: only a page late by its submission, not written in place since, whose part has a place the timeline reached)
    CHECK(late_replay::landed_by_part(10, 0, 9, 31, 31));
    CHECK(!late_replay::landed_by_part(10, 0, 9, 32, 31));      // (its part not done)
    CHECK(!late_replay::landed_by_part(9, 0, 9, 31, 31));       // (not late at all: nothing to spare)
    CHECK(!late_replay::landed_by_part(10, 10, 9, 31, 31));     // (written in place by a submission not done)
    CHECK(late_replay::landed_by_part(10, 9, 9, 31, 31));       // (in place, done)
    CHECK(!late_replay::landed_by_part(10, 0, 9, 0, 31));       // (no place: not submitted yet, older than kept, no part)
    CHECK(!late_replay::landed_by_part(10, 0, 9, 31, 0));       // (no timeline)

    // (one frame, submission 10, recorded in parts 1, 2 and 3 (the upscale and HUD, still on the GPU), at places 31, 32, 33; the
    // GPU's progress by submissions is 9: submission 10 is not done)
    const uint64_t A = 100, B = 101, C = 102, D = 103, E = 104, F = 105, G = 106, H = 107;
    back(A, 10, 1);           // (written back by part 1, done)
    back(B, 10, 3);           // (by part 3, not done)
    in_place(C, 10);          // (written in place by submission 10)
    back(D, 10, 1), in_place(D, 10);   // (written back, then in place by the same submission: its words unknown)
    back(E, 11, 4);           // (by part 4 of the next submission, not submitted yet: no place)
    back(F, 10, 9);           // (overlapping recordings: part 9 submitted at place 34 before part 8 at 35)
    back(G, 10, 8);
    back(H, 10, 1), back(H, 10, 3);    // (by part 1, then again by part 3: the newest note, part 3's, decides)
    part_rec = {{1, 31}, {2, 32}, {3, 33}, {9, 34}, {8, 35}};
    timeline_now = 32;
    CHECK(vk_parts_reached() == 32 && vk_part_seq(1) == 31 && vk_part_seq(4) == 0 && vk_part_seq(0) == 0);
    CHECK(landed(A, 9) == on);
    CHECK(!landed(B, 9) && !landed(C, 9) && !landed(D, 9) && !landed(E, 9));
    CHECK(!landed(H, 9));     // (part 1 is done, but the page's newest write-back is part 3's)
    CHECK(!landed(A, 10));    // (done by its submission: not late, nothing to spare)
    timeline_now = 34;        // (part 9 done, part 8 not)
    CHECK(landed(F, 9) == on && !landed(G, 9));
    timeline_now = 35;
    CHECK(landed(G, 9) == on);
    // (nothing known: no timeline, RX_VK_PER_QUEUE_FENCES=0, the counter unreadable)
    fences_off = true;
    CHECK(vk_parts_reached() == 0 && vk_part_seq(1) == 0 && !landed(A, 9));
    fences_off = false;
    rec_timeline = VK_NULL_HANDLE;
    CHECK(vk_parts_reached() == 0 && vk_part_seq(1) == 0 && !landed(A, 9));
    rec_timeline = 0x77;
    counter_result = VK_ERROR_DEVICE_LOST;
    CHECK(vk_parts_reached() == 0 && !landed(A, 9));
    counter_result = VK_SUCCESS;

    // (the take: a capture made with the GPU at 9 and the timeline at 32, whose pages capture_make did not find late (the
    // write-backs were recorded after it), completed at its take)
    if (late_at_replay_on()) {
        timeline_now = 40;    // (the timeline now: not what the take judges by)
        Capture c;
        c.pages = {(uint32_t)A, (uint32_t)B, (uint32_t)C, (uint32_t)E, (uint32_t)F, (uint32_t)G};
        c.map = buffer, c.late_done = 9, c.late_reached = on ? 32 : 0;
        capture_late_at_replay(c);
        // (A: part 1 done at the capture, in its copy; F and G: parts 9 and 8 not done at 32; B, part 3, not done; C written
        // in place, not late here (main's rule); E, part 4, not submitted)
        const std::vector<uint32_t> want = on ? std::vector<uint32_t>{1, 3, 4, 5} : std::vector<uint32_t>{0, 1, 3, 4, 5};
        CHECK(c.late == want && c.late_new == want);
        CHECK(c.late_value == 11);
        // (a page already late at the capture stays late, with its write-back)
        Capture was;
        was.pages = {(uint32_t)A};
        was.map = buffer, was.late_done = 9, was.late_reached = 32, was.late = {0}, was.late_pv = {10}, was.late_value = 10;
        capture_late_at_replay(was);
        CHECK(was.late == std::vector<uint32_t>{0} && was.late_pv == std::vector<uint64_t>{10} && was.late_new.empty());
    }
    std::printf("PASS: a capture's page is late by its writer's part (RX_VK_LATE_BY_PART %s)\n", on ? "on" : "=0");
    return 0;
}
'''


def need(where, text, needles):
    for needle in needles:
        if needle not in text:
            raise SystemExit("FAIL: %s no longer has: %s" % (where, needle))


def order(where, text, first, then):
    a, b = text.find(first), text.find(then)
    if a < 0 or b < 0 or a > b:
        raise SystemExit("FAIL: %s: %r is not before %r" % (where, first, then))


def check_source(memory, replay, switches):
    make = block(memory, "std::unique_ptr<Capture> capture_make() {", where="vk_memory.cpp")
    read = "c->late_reached = late_by_part_on() ? vk_parts_reached() : 0;"
    need("vk_memory.cpp: capture_make()", make,
         [read, "if (pv > done && !late_landed_by_part(pages[i], done, c->late_reached)) {", "c->late_done = 0, c->late_reached = 0;"])
    order("vk_memory.cpp: capture_make() reads the timeline before the page tables' lock", make, read, "std::lock_guard lk(wb_pages_mu);")
    order("vk_memory.cpp: capture_make() reads the timeline before it copies the pages", make, read, "c->pages.assign(pages, pages + n);")
    build = block(memory, "bool late_fix_build(Capture& c) {", where="vk_memory.cpp")
    now = "const uint64_t reached = late_by_part_on() ? vk_parts_reached() : 0;"
    rule = "if (!merged[i] && late_landed_by_part(pg, Dp, reached)) continue;"
    need("vk_memory.cpp: late_fix_build()", build, [now, rule])
    order("vk_memory.cpp: late_fix_build() reads the timeline before it copies the late pages again", build, now, "guarded_copy(")
    order("vk_memory.cpp: late_fix_build() lets a write in place have its say first", build, "if (wb_direct.get(pg) > Dp) { fail(6); continue; }", rule)
    order("vk_memory.cpp: late_fix_build() asks the rule before a fix is made", build, rule, "const bool whole = wb_whole_pages.get(pg) > Dp")
    need("vk_memory.cpp: capture_late_at_replay()", block(memory, "void capture_late_at_replay(Capture& c) {", where="vk_memory.cpp"),
         ["return late_landed_by_part(pg, c.late_done, c.late_reached) ? c.late_done : wb_pages.get(pg);"])
    # (one part is enough: each note is its part's, made just before that part's submit, which gives the place)
    if replay.count("++rec_seq") != 1 or "++rec_seq" not in block(replay, "void submit_recording(Recording& r, bool signal_value = true, uint64_t signal_at = 0) {", where="vk_replay.cpp"):
        raise SystemExit("FAIL: vk_replay.cpp: a recording's place on the timeline is given somewhere else than submit_recording")
    ends = [m.start() for m in re.finditer(r"memory_end_submission\(", replay)]
    if len(ends) < 3:
        raise SystemExit("FAIL: vk_replay.cpp: the parts' ends (memory_end_submission) are not where this check looks")
    for at in ends:
        nxt = replay.find("submit_recording(", at)
        later = [e for e in ends if e > at]
        gap = replay[at:nxt]
        if nxt < 0 or (later and later[0] < nxt) or "replay_mu" in gap or "\n}" in gap:
            line = replay.count("\n", 0, at) + 1
            raise SystemExit("FAIL: vk_replay.cpp:%d: a part's end is not followed by its own submit_recording in the same "
                             "function, with nothing let go between: a page's notes may then have places out of their order" % line)
    need("vk_memory.cpp: memory_end_submission()", block(memory, "void memory_end_submission(VkCommandBuffer cmd, uint64_t part) {", where="vk_memory.cpp"),
         ["wb_pages_note(p->lo + r.dstOffset, p->lo + r.dstOffset + r.size, mem_rec_value, part);"])
    for mt in re.finditer(r"\bwb_pages_note\(", memory):   # (every other note is a write in place: part 0)
        start = memory.rfind("\n", 0, mt.start()) + 1
        line = memory[start:memory.find("\n", mt.start())]
        if "//" in line[:mt.start() - start] or line.lstrip().startswith("void wb_pages_note("):
            continue
        if "mem_rec_value, part);" in line or line.rstrip().endswith(", 0);"):
            continue
        raise SystemExit("FAIL: vk_memory.cpp:%d: a write-back noted with a part somewhere else than memory_end_submission: %s"
                         % (memory.count("\n", 0, mt.start()) + 1, line.strip()))
    need("switches.def", switches, ["SW(RX_VK_LATE_BY_PART, kill, bool,"])


def compile_command(cxx, src, exe, tmp):
    """The compile of the fixture with cxx: MSVC's command line for cl and clang-cl, GCC's for the others"""
    if Path(cxx).name.lower() in ("cl", "cl.exe", "clang-cl", "clang-cl.exe"):
        return [cxx, "/nologo", "/std:c++20", "/EHsc", "/O1", "/W3", "/I", str(ROOT), str(src), "/Fo" + str(Path(tmp) / "late_by_part.obj"),
                "/Fe" + str(exe)]
    command = [cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT), str(src), "-o", str(exe)]
    return command + ([] if os.name == "nt" else ["-pthread"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX") or "g++", help="the C++ compiler (default: $CXX, else g++); cl and clang-cl too")
    args = parser.parse_args()
    memory = (ROOT / "gpu/vk/vk_memory.cpp").read_text(encoding="utf-8")
    replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    switches = (ROOT / "gpu/vk/switches.def").read_text(encoding="utf-8")
    check_source(memory, replay, switches)
    m = lambda marker: block(memory, marker, where="vk_memory.cpp")   # noqa: E731
    fixture = (FIXTURE
               .replace("@PARTS@", block(replay, "uint64_t vk_parts_reached() {", where="vk_replay.cpp")
                        + block(replay, "uint64_t vk_part_seq(uint64_t part) {", where="vk_replay.cpp"))
               .replace("@WBPAGES@", m("struct WbPages {"))
               .replace("@WBNOTE@", between(memory, "bool wb_spans_on() {", "void wb_pages_note(uint64_t guest_lo, uint64_t guest_hi, uint64_t value, uint64_t part) {")
                        + m("void wb_pages_note(uint64_t guest_lo, uint64_t guest_hi, uint64_t value, uint64_t part) {"))
               .replace("@CAPTURE@", m("struct Capture {"))
               .replace("@BYPART@", m("bool late_by_part_on() {") + m("bool late_landed_by_part(uint64_t page, uint64_t done, uint64_t reached) {"))
               .replace("@ATREPLAY@", m("bool late_at_replay_on() {") + m("bool late_at_replay_in_place() {")
                        + m("void capture_late_at_replay(Capture& c) {")))
    env = {k: v for k, v in os.environ.items() if k not in ("RX_VK_LATE_BY_PART", "RX_VK_LATE_AT_REPLAY", "RX_VK_CAPTURE_WAIT")}
    with tempfile.TemporaryDirectory(prefix="late-by-part-") as tmp:
        src = Path(tmp) / "late_by_part.cpp"
        exe = Path(tmp) / ("late_by_part" + (".exe" if os.name == "nt" else ""))
        src.write_text(fixture, encoding="utf-8")
        subprocess.run(compile_command(args.cxx, src, exe, tmp), check=True, cwd=tmp)
        for value in (None, "0"):   # (on, its default; and off)
            run_env = dict(env)
            if value is not None:
                run_env["RX_VK_LATE_BY_PART"] = value
            subprocess.run([str(exe)], check=True, env=run_env, timeout=60)


if __name__ == "__main__":
    main()
