"""RX_VK_RECORDER=thread's two opt-in switches, RX_VK_RECORDER_OWN and RX_VK_RECORDER_IDLE=wait. No game, no GPU, no Vulkan library.

python -I -B tests/test_recorder_own_idle.py --headers <Vulkan-Headers/include> [--cxx clang++]

1. The sources: rec::OwnSlot marks the slot's own calls in vk_replay.cpp's begin_recording and vk_draw.cpp's draw_begin_recording
   and nowhere else (the frame's command buffer, the painter, NGX and FSR keep their waits); begin_recording calls slot_begin() before
   them and slot_done() after draw_begin_recording; the slot's command pool resets and command buffer begins are a SlotBegin of the
   slot's own objects, posted to the recorder (rec::post_slot_begin) before the recording's first command, or else made alone
   within the OwnSlot (sb() once in begin_recording); submit_recording keeps the slot's end position after its two ends;
   the slot's own Vulkan calls use vk_work.h's boundary wrappers. The actual begin_recording and recording_wait
   are also exercised with independently held previous parts and GPU work in test_recorder_parts.py. What no fixture
   here runs (part_submit, submit_recording, post_part_submit, the lazy-upload path): a slot's submitted flag, batch value
   and r.value written only where counted (through parentheses and std::exchange too), every slot begun marked used
   (r.value = value; at begin_recording's top level), SlotBegin's graphics pool reset and buffer begun in no condition, the
   upload's as asked. Controls: each cleared after its mark, plainly, through parentheses or by std::exchange; r.value set
   only with eager uploads or cleared before a part goes; the graphics reset or begin under a condition.
2. tests/recorder_own_idle_test.cpp, built with the real vk_work.h and vk_recorder.h and a fake Vulkan, the recorder thread held in
   a gated packet (no timing: a 3 s watchdog turns a wrong wait into a failure):
   - the switches read as the renderer reads them, and named in the recorder's log line;
   - RX_VK_RECORDER_OWN=1: the slot's descriptor pool reset within OwnSlot reaches the driver while a packet is in flight; a call
     that is not the slot's own (vkEndCommandBuffer) within it, the reset outside it, the switch off (unset or 0), and a slot whose
     last end the recorder has not run (the guard, logged once) all wait for the packet;
   - RX_VK_RECORDER_IDLE: unset, WaitOnAddress is never called; =wait without the functions, turned off and logged at the start;
     the recorder waiting on W is woken by a publish; a publish between sleeping set and the wait (the wake made to do nothing)
     makes the wait return at once on the changed W;
   - own_slots: two slots with their own command pools, command buffers, descriptor pools, extra pools and sets; slot 1's binds held
     in the recorder while slot 0 comes round, its GPU work completing late: slot 0's own calls reach the driver while slot 1's
     packets are held, and the fakes, which know which object each held packet names, find no reset, begin or destruction of an
     object in use and no slot reused before its GPU work completed. _wrong (slot 1's pool reset) and _early (slot 0 reused before
     its GPU work completed) show the fakes catch each;
   - real_ (Windows; skipped elsewhere): vk_replay.cpp's own WaitOnAddress adapter (rec_wait_hooks, cut from the source): a publish
     wakes the recorder asleep on W; with no wake the 2 ms timeout brings it back; a publish just before the wait with the wake off;
     stop while asleep; both switches together. Each ends with vkDestroyDevice's teardown (the recorder stopped and joined) and a
     normal return.
3. The test has teeth: vk_recorder.h with vkEndCommandBuffer among the slot's own calls, the guard removed, the switch ignored,
   OwnSlot ignoring slot_begin(), the wait's compare taken from W instead of the r it last saw, the wake removed, or (Windows) the
   wait's timeout taken out, must fail it; so must (Windows) vk_replay.cpp's adapter with a wake that does nothing or a wait that
   compares against W as it is now (the real_parked and real_race waits get a 10 s timeout, so within the 3 s a case allows
   only the wake or the compare ends them), and the source check with another slot's descriptor pools.
"""
import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_recorder_sync as recsync  # noqa: E402  (its test_loader() and the paths)
from srccut import block as cut_block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = recsync.ROOT
VK = recsync.VK


def body(text, head, what):
    """the function that starts with `head`, braces matched"""
    if text.count(head) != 1:
        raise SystemExit("%s: the anchor %r must appear once" % (what, head))
    at = text.index(head) + len(head)
    depth = 1
    start = at
    while depth:
        depth += {"{": 1, "}": -1}.get(text[at], 0)
        at += 1
    return text[start:at]


BEGIN = "Recording& begin_recording(uint64_t value) {"
SUBMIT = "void submit_recording(Recording& r, bool signal_value = true, uint64_t signal_at = 0) {"
SLOT_BEGIN = "struct SlotBegin {"
SLOT_BEGIN_POST = "if (!rec::post_slot_begin(sb)) { rec::OwnSlot own; sb(); }"   # (posted, or else made here: never both)
SLOT_BEGIN_MADE = ("const SlotBegin sb{dev.device, r.pool, up_plan.reset_pool ? r.upload_pool : VK_NULL_HANDLE, r.cmd, "
                   "up_plan.begin_cb ? r.upload : VK_NULL_HANDLE};")
DRAW_BEGIN = "void draw_begin_recording(int slot, VkCommandBuffer cmd, uint64_t value) {"
RECORDING_WAIT = "void recording_wait(Recording& r) {"
FLUSH_UPLOAD = "bool replay_flush_upload(VkCommandBuffer& cur) {"
ENSURE_UPLOAD = "void ensure_upload_begun(Recording& r) {"
# (the slot's own begins, ends, resets and waits: each through vk_work.h's boundary wrapper, which runs the held packets first)
SLOT_CALLS = (BEGIN, SUBMIT, SLOT_BEGIN, RECORDING_WAIT, FLUSH_UPLOAD, ENSURE_UPLOAD)
PAST_WRAPPER = re.compile(r"vkx::|\(\s*(?:::)?vk[A-Z]\w*\s*\)\s*\(|\bvk[A-Z]\w*\b(?!\s*\()")   # (::vkx::f(...), (f)(...),
# or f's address taken, as a pointer: no macro)
# (what records into the slot's buffers right after their begins, by file: through the wrappers too, the begins being posted
# to the recorder; the files' own #undef checked with the slot's)
RECORD_FUNCS = (("vk_replay.cpp", "void gpu_time_begin(Recording& r) {"),
                ("vk_gprof.cpp", "void gprof_begin_recording(int slot, VkCommandBuffer cmd, VkCommandBuffer upload) {"),
                ("vk_texture.cpp", "void texture_begin_recording(VkCommandBuffer upload, uint64_t value) {"),
                ("vk_draw.cpp", DRAW_BEGIN))


def no_strings(text):
    """the code with its string literals emptied (a log's words name no call)"""
    return re.sub(r'"(?:\\.|[^"\\\n])*"', '""', text)


def code(text):
    """the text with each comment (// and /* */) a space: a call commented out is not a call, and the words around a
    comment stay apart"""
    return re.sub(r"//[^\n]*", " ", re.sub(r"/\*.*?\*/", " ", text, flags=re.S))


def undefines_vk(text):
    """whether a #undef names a vk* function (continued lines joined first, as the preprocessor joins them, nothing
    between: #un\\<newline>def is #undef; then comments taken out)"""
    return re.search(r"(?m)^[ \t]*#[ \t]*undef[ \t]+vk", code(text.replace("\\\n", ""))) is not None


def squash(text):
    """the text with no white space: a check of a statement's shape, not its line breaks"""
    return re.sub(r"\s+", "", text)


KEYWORDS = {"if", "else", "do", "while", "for", "switch", "return", "co_return", "case", "throw"}


def unparen(text):
    """the text with each ( path ) that is no call's argument list read as the path alone ((r.batch) = 0 is r.batch = 0;
    after a keyword, as if (x)(r.batch) = 0, too)"""
    def one(m):
        if m.group(1) is None and m.start() and m.string[m.start() - 1] == ">":
            return m.group(0)   # (a template's call: f<T>(x))
        if m.group(1) is not None and m.group(1) not in KEYWORDS:
            return m.group(0)   # (a call)
        return (m.group(1) or "") + " " + m.group(2) + " "
    while True:
        bare = re.sub(r"(?:\b(\w+)\s*)?\(\s*(\w+(?:\s*(?:\.|->)\s*\w+)*)\s*\)", one, text)
        if bare == text:
            return text
        text = bare


def loose(text):
    """a regex of the statement that any spacing matches (its words, not its layout)"""
    return re.compile(r"\s*".join(re.escape(c) for c in squash(text)))


def top_level_statement(text, at):
    """whether the statement at `at` in a function's body (body()'s text, comments taken out) is at its top level and starts
    a statement there (not in a block, nor an if's or a loop's body without braces); preprocessor lines aside"""
    before = re.sub(r"(?m)^[ \t]*#.*$", "", text[:at]).rstrip()
    return at >= 0 and before.count("{") == before.count("}") and (not before or before[-1] in ";{}")


def source_problems(replay, draw, others):
    """what is wrong with OwnSlot's placement; others: {name: text} of the renderer's other files"""
    p = []
    begin, submit, draw_begin = (code(body(replay, BEGIN, "vk_replay.cpp")), code(body(replay, SUBMIT, "vk_replay.cpp")),
                                 code(body(draw, DRAW_BEGIN, "vk_draw.cpp")))
    if replay.count("rec::OwnSlot") != 1 or begin.count("rec::OwnSlot") != 1:
        p.append("vk_replay.cpp: rec::OwnSlot must appear once, in begin_recording")
    if draw.count("rec::OwnSlot") != 1 or draw_begin.count("rec::OwnSlot") != 1:
        p.append("vk_draw.cpp: rec::OwnSlot must appear once, in draw_begin_recording")
    for name, text in others.items():
        if "OwnSlot" in text:
            p.append("%s: OwnSlot outside the slot's own calls" % name)
    if not (0 <= begin.find("rec::slot_begin(") < begin.find("rec::OwnSlot")):
        p.append("begin_recording: rec::slot_begin() must come before the OwnSlot")
    if not (0 <= begin.find("draw_begin_recording(") < begin.find("rec::slot_done();")):
        p.append("begin_recording: rec::slot_done() must come after draw_begin_recording")
    own, at = "", begin.rfind("{", 0, begin.find("rec::OwnSlot"))   # (the block the OwnSlot is in, braces matched)
    if at >= 0:
        depth, i = 0, at
        while i < len(begin):
            depth += {"{": 1, "}": -1}.get(begin[i], 0)
            i += 1
            if not depth:
                break
        own = begin[at:i]
    if squash(own) != "{rec::OwnSlotown;sb();}":
        p.append("begin_recording: the OwnSlot block must hold the slot's own resets and begins (sb()) only")
    if squash(SLOT_BEGIN_POST) not in squash(begin):
        p.append("begin_recording: the slot's resets and begins posted, or else made within the OwnSlot (%s)" % SLOT_BEGIN_POST)
    if squash(SLOT_BEGIN_MADE) not in squash(begin):
        p.append("begin_recording: the SlotBegin must be made of the slot's own pools and buffers (%s)" % SLOT_BEGIN_MADE)
    sb = code(body(replay, SLOT_BEGIN, "vk_replay.cpp"))
    if re.findall(r"\b(vk\w+)\(", sb) != ["vkResetCommandPool", "vkResetCommandPool", "vkBeginCommandBuffer", "vkBeginCommandBuffer"]:
        p.append("SlotBegin: only the two pools' resets and the two buffers' begins, in that order")
    run = code(body(sb, "void operator()() const {", "SlotBegin")) if sb.count("void operator()() const {") == 1 else ""
    for call in SLOT_BEGIN_ALWAYS:   # (the graphics pool and buffer at every slot's start; the upload's as asked)
        at = [m.start() for m in loose(call).finditer(run)]
        if len(at) != 1 or not top_level_statement(run, at[0]):
            p.append("SlotBegin: %s once, a statement at operator()'s top level (in no condition)" % call)
    for call in SLOT_BEGIN_ASKED:
        if squash(run).count(squash(call)) != 1:
            p.append("SlotBegin: %s (the upload's, only as asked)" % call)
    value_set = [m.start() for m in loose("r.value = value;").finditer(begin)]
    if len(value_set) != 1 or not top_level_statement(begin, value_set[0]):
        p.append("begin_recording: r.value = value; once, a statement at its top level (every slot begun marked used, so its "
                 "next reuse waits for it)")
    post = begin.find("rec::post_slot_begin(sb)")
    if not (0 <= begin.find("rec::slot_begin(") < post < begin.find("rec::OwnSlot")):
        p.append("begin_recording: rec::post_slot_begin(sb) must come after slot_begin(), before the OwnSlot fallback")
    for call in RECORDS:   # (what records into r.cmd or r.upload: after their begins, never before the post)
        if begin.count(call) != 1 or not 0 <= post < begin.find(call):
            p.append("begin_recording: %s once, after rec::post_slot_begin(sb) (the slot's buffers begun first)" % call)
    pre = begin[:post] if post >= 0 else ""
    if re.search(r"\b(?:vkCmd\w*|full_barrier)\s*\(", pre) or len(re.findall(r"\br\.cmd\b", pre)) != 1 or len(re.findall(r"\br\.upload\b", pre)) != 2:
        p.append("begin_recording: nothing recorded into the slot's buffers before rec::post_slot_begin(sb) (r.cmd and r.upload "
                 "named there only by the SlotBegin and the upload's pick)")
    for fn, head in ((submit, SUBMIT), (code(body(replay, PART_SUBMIT, "vk_replay.cpp")), PART_SUBMIT)):
        held = re.search(r"if\s*\(batch_on\(\)\)\s*\{", fn)
        held_block = cut_block(fn[held.start():], held.group(), where=head, unique=False) if held else ""
        after_held = fn[held.start() + len(held_block):].lstrip() if held else ""
        direct = re.match(r"else\s*\{", after_held)
        made_block = fn
        if head == PART_SUBMIT:
            made_block = cut_block(after_held, direct.group(), where=head, unique=False) if direct else ""
            made_block = made_block.partition("{")[2]
        for statement, block in (("r.batch = batch_next;", held_block.partition("{")[2]),
                                 ("r.submitted = true;", held_block.partition("{")[2]),
                                 ("r.submitted = res == VK_SUCCESS;", made_block)):
            if not top_level_statement(block, block.find(statement)):
                p.append("%s: the slot must be marked submitted in the held and direct submit paths" % head)
    whole = code(replay)
    bare = unparen(whole)   # (a member written through parentheses is written: (r.submitted) = false)
    writes = re.findall(r"(?:\.|->)\s*submitted\s*(?:[-+*/|&^]?=(?!=)|\+\+|--)|(?:\+\+|--)\s*\w+\s*(?:\.|->)\s*submitted\b", bare)
    if len(writes) != 6 or squash(whole).count(squash(SUBMITTED_HELD)) != 2 or \
            squash(whole).count(squash(SUBMITTED_MADE)) != 2:
        p.append("a slot's submitted flag: set right after each submit, held (%s) or made (%s), in submit_recording and "
                 "part_submit, and cleared only by recording_wait's waits: a slot reused waits for the GPU whenever a part "
                 "was submitted" % (SUBMITTED_HELD, SUBMITTED_MADE))
    batch_writes = re.findall(r"(?:\.|->)\s*batch\s*(?:[-+*/|&^]?=(?!=)|\+\+|--)|(?:\+\+|--)\s*\w+\s*(?:\.|->)\s*batch\b", bare)
    if len(batch_writes) != 3 or len(re.findall(r"(?<!&)&(?!&)\s*\w+\s*(?:\.|->)\s*batch\b", bare)) != 1:
        p.append("a slot's batch value: set only where the slot is marked submitted as held (%s, in submit_recording and "
                 "part_submit) and cleared by recording_wait once waited for; its address taken only for that wait"
                 % SUBMITTED_HELD)
    if [len(re.findall(r"(?:\.|->)\s*%s\b" % m, whole)) for m in ("batch", "submitted")] != [6, 9]:
        p.append("vk_replay.cpp: a slot's batch value and submitted flag named only where counted (6 and 9 times: the "
                 "writes above, recording_wait's tests and wait, the uploads' test of a slot not submitted; none changed "
                 "otherwise, by std::exchange say)")
    if len(re.findall(r"\br\s*(?:\.|->)\s*value\s*(?:(?:[-+*/%|&^]|<<|>>)?=(?!=)|\+\+|--)|(?:\+\+|--)\s*r\s*(?:\.|->)\s*value\b",
                      bare)) != 2:
        p.append("vk_replay.cpp: r.value written only twice (begin_recording's, which marks the slot used, and a part "
                 "record's): a slot is never marked unused, so its reuse waits for it")
    if len(re.findall(r"\bpost_part\s*\(", whole)) != 1 or \
            any(re.search(r"\bpost_part\s*\(", code(t)) for t in list(others.values()) + [draw]):
        p.append("post_part_submit: only the slot's ticketed hand-off may post a part")
    files = {"vk_replay.cpp": replay, "vk_draw.cpp": draw, "vk_gprof.cpp": others["vk_gprof.cpp"],
             "vk_texture.cpp": others["vk_texture.cpp"]}
    if any(undefines_vk(t) for t in files.values()):
        p.append("vk_replay.cpp, vk_draw.cpp, vk_gprof.cpp, vk_texture.cpp: no vk* name undefined (vk_work.h's boundary "
                 "wrappers in force for every call)")
    if [len(re.findall(r"vkx::|\(\s*(?:::)?vk[A-Z]\w*\s*\)\s*\(", code(t))) for t in files.values()] != [12, 0, 0, 0]:
        p.append("a call past vk_work.h's wrappers ((f)(...), vkx::) only where pinned: 12 in vk_replay.cpp (the 12th the "
                 "present gate's watch's wait, a thread that records nothing), none in "
                 "vk_draw.cpp, vk_gprof.cpp or vk_texture.cpp (a helper's call reaches the driver in the ring's order)")
    for name, head in RECORD_FUNCS:
        if PAST_WRAPPER.search(no_strings(code(body(files[name], head, name)))):
            p.append("%s: a call past vk_work.h's boundary wrappers in what records into the slot's buffers right after "
                     "their posted begins" % head)
    if len(re.findall(r"\brec_ticket\b", whole)) != 4 or \
            any(re.search(r"\brec_ticket\b", code(t)) for t in list(others.values()) + [draw]):
        p.append("rec_ticket: named only by its declaration, recording_wait's wait and post_part_submit's set and test "
                 "(nothing else writes or reads a slot's part number)")
    pps = squash(code(body(replay, POST_PART, "vk_replay.cpp")))
    if squash(TICKET) not in pps or len(re.findall(r"\brec_ticket\s*\[[^\]]*\]\s*=(?!=)", code(replay))) != 1:
        p.append("post_part_submit: the part's number kept for the slot's reuse wait (%s), and set nowhere else" % TICKET)
    made = code(begin).find("const SlotBegin sb")
    block_at = code(begin)[:made].rstrip()
    if made < 0 or not block_at.endswith("{") or not top_level_statement(code(begin), len(block_at) - 1):
        p.append("begin_recording: the SlotBegin's block a statement at the function's top level (made and posted at every "
                 "slot's begin, in no condition)")
    if squash(SLOT_BEGIN_MADE + SLOT_BEGIN_POST) not in squash(code(begin)):
        p.append("begin_recording: the post right after the SlotBegin is made (nothing between them names its buffers)")
    if not (begin.count("recording_wait(r);") == 1 and
            0 <= begin.find("recording_wait(r);") < begin.find("rec::slot_begin(")):
        p.append("begin_recording: recording_wait(r) must precede rec::slot_begin()")
    for call in ("rec::slot_begin(rec_end_pos[r.slot]);", "draw_begin_recording(r.slot, r.cmd, value);"):
        if begin.count(call) != 1:
            p.append("begin_recording: %s must appear once (the slot's own end position and descriptor pools)" % call)
    if not (0 <= draw_begin.find("RecordingRes& r = res[slot];") < draw_begin.find("rec::OwnSlot")):
        p.append("draw_begin_recording: the OwnSlot's calls must be on res[slot], the slot's own")
    dblock = draw_begin[draw_begin.find("rec::OwnSlot"):]
    dblock = dblock[:dblock.find("}")]
    for call in ("vkResetDescriptorPool(dev.device, r.pool, 0);", "for (VkDescriptorPool p : r.extra) vkDestroyDescriptorPool(dev.device, p,"):
        if call not in dblock:
            p.append("draw_begin_recording: %s not within the OwnSlot" % call)
    ends = [m.start() for m in re.finditer(r"vkEndCommandBuffer\(r\.(cmd|upload)\);", submit)]
    keep = submit.find("rec_end_pos[r.slot] = rec::produced();")
    if len(ends) != 2 or keep < max(ends):
        p.append("submit_recording: rec_end_pos[r.slot] = rec::produced() must come after both ends")
    if len(re.findall(r"\bsb\s*\(\s*\)", begin)) != 1:
        p.append("begin_recording: sb() once, in the fallback only")
    if not re.search(r"\bvkBeginCommandBuffer\(r\.upload,\s*&bi\)", code(body(replay, ENSURE_UPLOAD, "vk_replay.cpp"))):
        p.append("ensure_upload_begun: begin the slot's upload buffer through the wrapper")
    for head in SLOT_CALLS:
        if PAST_WRAPPER.search(no_strings(code(body(replay, head, "vk_replay.cpp")))):
            p.append("%s: a call past vk_work.h's boundary wrappers (the recorder's held packets not run first)" % head)
    if squash("const VkResult end_res = vkEndCommandBuffer(cur);") not in squash(code(body(replay, FLUSH_UPLOAD, "vk_replay.cpp"))):
        p.append("replay_flush_upload: the upload chunk ended through the wrapper (const VkResult end_res = vkEndCommandBuffer(cur);)")
    return p


PART_SUBMIT = "void part_submit(const PartSubmit& s) {"
SUBMITTED_HELD = "r.batch = batch_next; r.submitted = true;"
HELD12 = "            r.batch = batch_next;\n            r.submitted = true;\n"   # (part_submit's, as written)
HELD8 = "        r.batch = batch_next;\n        r.submitted = true;\n"           # (submit_recording's)
SUBMITTED_MADE = "const VkResult res = submit_or_retry(si, r.fence); r.submitted = res == VK_SUCCESS;"
SLOT_BEGIN_ALWAYS = ('check(vkResetCommandPool(device, pool, 0), "graphics vkResetCommandPool");',
                     'check(vkBeginCommandBuffer(cmd, &bi), "graphics vkBeginCommandBuffer");')
SLOT_BEGIN_ASKED = ('if (upload_pool) check(vkResetCommandPool(device, upload_pool, 0), "upload vkResetCommandPool");',
                    'if (upload) check(vkBeginCommandBuffer(upload, &bi), "upload vkBeginCommandBuffer");')
RECORDS = ("gpu_time_begin(r);", "gprof_begin_recording(r.slot, r.cmd, r.upload);", "texture_begin_recording(r.upload, value);",
           "draw_begin_recording(r.slot, r.cmd, value);")
POST_PART = "void post_part_submit(const PartSubmit& s) {"
TICKET = "rec_ticket[r.slot] = rec::post_part([s] { part_submit(s); }); if (!rec_ticket[r.slot]) part_submit(s), rec::part_made_here();"


def test_sources():
    replay = (VK / "vk_replay.cpp").read_text(encoding="utf-8")
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    others = {f.name: f.read_text(encoding="utf-8", errors="replace") for f in sorted(VK.glob("*.cpp")) + sorted(VK.glob("*.h"))
              if f.name not in ("vk_replay.cpp", "vk_draw.cpp", "vk_recorder.h")}
    problems = source_problems(replay, draw, others)
    if problems:
        raise SystemExit("sources:\n  " + "\n  ".join(problems))
    # (controls: the check finds an OwnSlot elsewhere, and slot_begin() after it)
    stray = dict(others, **{"vk_menu.cpp": others.get("vk_menu.cpp", "") + "\nvoid f() { rec::OwnSlot own; }\n"})
    if not source_problems(replay, draw, stray):
        raise SystemExit("sources: the control with an OwnSlot in vk_menu.cpp passed")
    begin = body(replay, BEGIN, "vk_replay.cpp")
    late = begin.replace("    rec::slot_begin(rec_end_pos[r.slot]);", "", 1).replace("gpu_time_begin(r);", "gpu_time_begin(r);\n    rec::slot_begin(rec_end_pos[r.slot]);", 1)
    if late == begin or not source_problems(replay.replace(begin, late, 1), draw, others):
        raise SystemExit("sources: the control with slot_begin() after the OwnSlot passed")
    for what, old, new in (("recording_wait commented out", "recording_wait(r);", "// recording_wait(r);"),
                           ("another slot's descriptor pools", "draw_begin_recording(r.slot, r.cmd, value);",
                            "draw_begin_recording((r.slot + 1) % kRecordings, r.cmd, value);"),
                           ("another slot's command pool in the SlotBegin", "SlotBegin sb{dev.device, r.pool,",
                            "SlotBegin sb{dev.device, recs[(r.slot + 1) % kRecordings].pool,"),
                           ("the post after the recording's first command", "if (!rec::post_slot_begin(sb)) {",
                            "gpu_time_begin(r);\n        if (!rec::post_slot_begin(sb)) {"),
                           ("another call in the OwnSlot fallback", "            sb();", "            sb();\n            gpu_time_begin(r);"),
                           ("the fallback's condition reversed", "if (!rec::post_slot_begin(sb)) {", "if (rec::post_slot_begin(sb)) {")):
        if begin.count(old) != 1 or not source_problems(replay.replace(begin, begin.replace(old, new, 1), 1), draw, others):
            raise SystemExit("sources: the control with %s passed" % what)
    gprof = "    gprof_begin_recording(r.slot, r.cmd, r.upload);\n"
    first = "    if (!r.upload_bufs.empty()) r.upload = r.upload_bufs[0];\n"
    early = begin.replace(gprof, "", 1).replace(first, first + gprof, 1)   # (its query pool reset before the begins)
    if begin.count(gprof) != 1 or begin.count(first) != 1 or not source_problems(replay.replace(begin, early, 1), draw, others):
        raise SystemExit("sources: the control with gprof's pass timing before the post passed")
    sb = body(replay, SLOT_BEGIN, "vk_replay.cpp")
    extra = sb.replace("    void operator()() const {", "    void operator()() const {\n        vkEndCommandBuffer(cmd);", 1)
    if extra == sb or not source_problems(replay.replace(sb, extra, 1), draw, others):
        raise SystemExit("sources: the control with an end in the SlotBegin passed")
    for what, head, old, new in (("the SlotBegin's block under a condition", BEGIN,
                                  "    {\n        const SlotBegin sb{", "    if (rec::parts_wanted()) {\n        const SlotBegin sb{"),
                                 ("the SlotBegin's block under a condition, braces kept", BEGIN,
                                  "    {\n        const SlotBegin sb{", "    if (rec::parts_wanted())\n    {\n        const SlotBegin sb{"),
                                 ("a barrier on the SlotBegin's buffer before the post", BEGIN,
                                  "        if (!rec::post_slot_begin(sb)) {",
                                  "        full_barrier(sb.cmd, \"barrier (recording start)\");\n        if (!rec::post_slot_begin(sb)) {"),
                                 ("a command recorded before the post", BEGIN, "        if (!rec::post_slot_begin(sb)) {",
                                  "        vkCmdSetLineWidth(r.cmd, 1.0f);\n        if (!rec::post_slot_begin(sb)) {"),
                                 ("the part's number not kept", POST_PART, "    rec_ticket[r.slot] = rec::post_part(",
                                  "    (void)rec::post_part("),
                                 ("the SlotBegin made again after the post", BEGIN,
                                  "            sb();\n        }\n",
                                  "            sb();\n        } else {\n            sb();\n        }\n"),
                                 ("a held part marked submitted only with uploads", PART_SUBMIT,
                                  "            r.batch = batch_next;\n            r.submitted = true;\n",
                                  "            if (s.uploads) {\n            r.batch = batch_next;\n            r.submitted = true;\n"
                                  "            }\n"),
                                 ("a held recording marked submitted only with uploads", SUBMIT,
                                  "        r.batch = batch_next;\n        r.submitted = true;\n",
                                  "        if (r.upload_idx) {\n        r.batch = batch_next;\n        r.submitted = true;\n        }\n"),
                                 ("the lazy begin through a function pointer", ENSURE_UPLOAD,
                                  "    const VkResult res = vkBeginCommandBuffer(r.upload, &bi);",
                                  "    auto* begin = &vkBeginCommandBuffer;\n    const VkResult res = begin(r.upload, &bi);"),
                                 ("a part made but never marked submitted", PART_SUBMIT,
                                  "            r.submitted = res == VK_SUCCESS;", "            r.submitted = false;"),
                                 ("a part held but never marked submitted", PART_SUBMIT,
                                  "            r.submitted = true;", "            r.submitted = s.uploads;"),
                                 ("an early post of a part without uploads, its number not kept", POST_PART,
                                  "    Recording& r = *s.r;\n",
                                  "    Recording& r = *s.r;\n    if (!s.uploads) { (void)rec::post_part([s] { part_submit(s); }); "
                                  "return; }\n"),
                                 ("the part's number cleared after the post", POST_PART,
                                  "    if (!rec_ticket[r.slot]) part_submit(s), rec::part_made_here();",
                                  "    if (!rec_ticket[r.slot]) part_submit(s), rec::part_made_here();\n    rec_ticket[r.slot] &= 0;"),
                                 ("a barrier on the upload buffer before the SlotBegin's block", BEGIN,
                                  "    if (!r.upload_bufs.empty()) r.upload = r.upload_bufs[0];\n",
                                  "    if (!r.upload_bufs.empty()) r.upload = r.upload_bufs[0];\n    full_barrier(r.upload_bufs[0]);\n"),
                                 ("a barrier on the upload buffer at the start", BEGIN, "    occ_collect();\n",
                                  "    occ_collect();\n    full_barrier(recordings[recording_index].upload_bufs[0]);\n"),
                                 ("the upload chunk's end past the wrapper", FLUSH_UPLOAD, "vkEndCommandBuffer(cur);",
                                  "(::vkx::vkEndCommandBuffer)(cur);"),
                                 ("the upload chunk's end in parentheses", FLUSH_UPLOAD, "vkEndCommandBuffer(cur);",
                                  "(vkEndCommandBuffer)(cur);"),
                                 ("the lazy upload begin past the wrapper", ENSURE_UPLOAD, "vkBeginCommandBuffer(r.upload, &bi);",
                                  "::vkx::vkBeginCommandBuffer(r.upload, &bi);"),
                                 # (a slot's reuse wait skipped, or a wait that never ends: what no fixture here runs)
                                 ("r.value set only with eager uploads", BEGIN, "    r.value = value;",
                                  "    if (r.upload_eager) r.value = value;"),
                                 ("a slot marked unused before its part goes", POST_PART, "    rec_ticket[r.slot] = rec::post_part(",
                                  "    r.value = 0;\n    rec_ticket[r.slot] = rec::post_part("),
                                 ("a part's submitted flag cleared after", PART_SUBMIT, "    if (s.seq) note_seq_sent(s.seq);",
                                  "    if (s.seq) note_seq_sent(s.seq);\n    r.submitted = false;"),
                                 ("a slot's batch value cleared after it is marked submitted as held", PART_SUBMIT, HELD12,
                                  HELD12 + "            r.batch = 0;\n"),
                                 ("a slot's batch value cleared through parentheses after an if", PART_SUBMIT, HELD12,
                                  HELD12 + "            if (s.uploads)(r.batch) = 0;\n"),
                                 ("a slot's batch value cleared by std::exchange after the mark", PART_SUBMIT, HELD12,
                                  HELD12 + "            (void)std::exchange(r.batch, 0);\n"),
                                 ("a slot's submitted flag cleared through parentheses after a submit", SUBMIT, HELD8,
                                  HELD8 + "        (r.submitted) = false;\n"),
                                 ("a slot's submitted flag cleared by std::exchange after a submit", SUBMIT, HELD8,
                                  HELD8 + "        (void)std::exchange(r.submitted, false);\n"),
                                 ("the graphics pool reset only with an upload buffer", SLOT_BEGIN,
                                  '        check(vkResetCommandPool(device, pool, 0), "graphics vkResetCommandPool");',
                                  '        if (upload) check(vkResetCommandPool(device, pool, 0), "graphics vkResetCommandPool");'),
                                 ("the graphics buffer begun only with an upload buffer", SLOT_BEGIN,
                                  '        check(vkBeginCommandBuffer(cmd, &bi), "graphics vkBeginCommandBuffer");',
                                  '        if (upload) check(vkBeginCommandBuffer(cmd, &bi), "graphics vkBeginCommandBuffer");'),
                                 ("the upload pool reset whatever was asked", SLOT_BEGIN, "        if (upload_pool) check(",
                                  "        check(")):
        b = body(replay, head, "vk_replay.cpp")
        if b.count(old) != 1 or not source_problems(replay.replace(b, b.replace(old, new, 1), 1), draw, others):
            raise SystemExit("sources: the control with %s passed" % what)
    if not source_problems(replay.replace(FLUSH_UPLOAD, "#undef vkEndCommandBuffer\n" + FLUSH_UPLOAD, 1), draw, others):
        raise SystemExit("sources: the control with vkEndCommandBuffer's wrapper undefined before replay_flush_upload passed")
    if not source_problems(replay.replace(FLUSH_UPLOAD, "#undef /* direct call */ vkEndCommandBuffer\n" + FLUSH_UPLOAD, 1),
                           draw, others):
        raise SystemExit("sources: the control with vkEndCommandBuffer's wrapper undefined behind a comment passed")
    if not source_problems(replay.replace(FLUSH_UPLOAD, "#un\\\ndef vkEndCommandBuffer\n" + FLUSH_UPLOAD, 1), draw, others):
        raise SystemExit("sources: the control with vkEndCommandBuffer's wrapper undefined on a spliced line passed")
    if not source_problems(replay, draw, dict(others, **{"vk_gprof.cpp": "#undef vkCmdWriteTimestamp2\n" + others["vk_gprof.cpp"]})):
        raise SystemExit("sources: the control with a wrapper undefined in vk_gprof.cpp passed")
    if not source_problems(replay, draw, dict(others, **{"vk_gprof.cpp": others["vk_gprof.cpp"] + "\nstatic void reset_direct("
                                                         "VkCommandBuffer c, VkQueryPool q) { (vkCmdResetQueryPool)(c, q, 0, 1); }\n"})):
        raise SystemExit("sources: the control with a query reset past the wrapper in a vk_gprof.cpp helper passed")
    for what, (name, head), old, new in (
            ("gpu_time_begin's query reset past the wrapper", RECORD_FUNCS[0], "vkCmdResetQueryPool(r.cmd,",
             "(::vkx::vkCmdResetQueryPool)(r.cmd,"),
            ("a barrier past the wrapper in texture_begin_recording", RECORD_FUNCS[2], "\n",
             "\n    (vkCmdPipelineBarrier2)(upload, nullptr);\n")):
        texts = dict(others, **{"vk_replay.cpp": replay, "vk_draw.cpp": draw})
        b = body(texts[name], head, name)
        if old not in b:
            raise SystemExit("sources: the control with %s: its anchor %r not in %s" % (what, old, head))
        texts[name] = texts[name].replace(b, b.replace(old, new, 1), 1)
        if not source_problems(texts.pop("vk_replay.cpp"), texts.pop("vk_draw.cpp"), texts):
            raise SystemExit("sources: the control with %s passed" % what)
    plain = replay.replace("    rec_ticket[r.slot] = rec::post_part(", "    rec_ticket[r.slot]\n        = rec::post_part(", 1)
    if plain == replay or source_problems(plain, draw, others):   # (the same code wrapped: passes)
        raise SystemExit("sources: post_part_submit's set wrapped failed")
    if not source_problems(replay, draw, dict(others, **{"vk_menu.cpp": "void f() { memset(rec_ticket, 0, 64); }"})):
        raise SystemExit("sources: the control with the part numbers cleared in vk_menu.cpp passed")
    print("PASS sources: the slot's own calls and first commands use the boundary wrappers, the begin packet precedes "
          "recording, and each part keeps its ticket for reuse; a slot's submitted flag, batch value and r.value written "
          "only where counted, every slot begun marked used, the graphics pool and buffer reset and begun in no condition "
          "(each cleared or set elsewhere, through parentheses or std::exchange, or conditioned: caught)")


HOOKS = "const bool rec_wait_hooks = [] {\n"


def wait_hooks():
    """the body of vk_replay.cpp's WaitOnAddress installation (rec_wait_hooks), for the real_ cases"""
    replay = (VK / "vk_replay.cpp").read_text(encoding="utf-8")
    if replay.count(HOOKS) != 1:
        raise SystemExit("vk_replay.cpp: the anchor %r must appear once" % HOOKS.strip())
    at = replay.index(HOOKS) + len(HOOKS)
    end = replay.index("\n}();", at)
    return replay[at:end] + "\n"


def build(cxx, headers, out, recorder_text, name, hooks_text=None):
    d = out / name
    d.mkdir()
    (d / "vk_loader.h").write_text(recsync.test_loader(), encoding="utf-8")
    (d / "vk_work.h").write_text((VK / "vk_work.h").read_text(encoding="utf-8"), encoding="utf-8")
    (d / "vk_recorder.h").write_text(recorder_text, encoding="utf-8")
    # (whatever else the two headers include from gpu/vk: a header added there later comes along, as #60's gpu_wait_stats.h)
    work = (VK / "vk_work.h").read_text(encoding="utf-8")
    for h in sorted(set(re.findall(r'#include "([^"/]+)"', work + recorder_text))):
        if h not in ("vk_loader.h", "vk_work.h", "vk_recorder.h") and (VK / h).exists():
            shutil.copyfile(VK / h, d / h)
    (d / "rec_wait_hooks.inc").write_text(hooks_text or wait_hooks(), encoding="utf-8")
    exe = d / "recorder_own_idle_test.exe"
    cmd = [cxx, "-std=c++20", "-include", recsync.ENV_ON_H, "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
           "-Wno-missing-field-initializers", "-DVK_NO_PROTOTYPES", "-D_CRT_SECURE_NO_WARNINGS", "-DRX_REC_TEST_HOOKS",
           "-I" + str(d), "-I" + str(headers), str(ROOT / "tests" / "recorder_own_idle_test.cpp"), "-o", str(exe)]
    if os.name != "nt":
        cmd.append("-pthread")
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        raise SystemExit("%s: the build failed:\n%s" % (name, r.stdout))
    return exe


SWITCHES = ("RX_VK_RECORDER", "RX_VK_PARALLEL", "RX_VK_RECORDER_OWN", "RX_VK_RECORDER_IDLE", "RX_VK_RECORDER_SPIN_US",
            "RX_VK_RECORDER_STATS", "RX_VK_RECORDER_RING_MB", "RX_VK_RECORDER_POISON", "RX_VK_RECORDER_PARTS")


def run(exe, case, env_add):
    env = {k: v for k, v in os.environ.items() if k not in SWITCHES}
    env["RX_VK_RECORDER"] = "thread"
    env["RX_VK_RECORDER_STATS"] = "0"
    env.update(env_add)
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    try:
        r = subprocess.run([str(exe), case], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env, timeout=60,
                           creationflags=flags)
        return r.returncode, r.stdout
    except subprocess.TimeoutExpired as e:
        return None, (e.stdout or "") if isinstance(e.stdout, str) else "TIMEOUT"


OWN, IDLE, PARTS = "RX_VK_RECORDER_OWN", "RX_VK_RECORDER_IDLE", "RX_VK_RECORDER_PARTS"


def names_switches(env, out):
    """the recorder's log line names RX_VK_RECORDER_OWN=1 and the idle wait: by part (the default) the recorder always waits
    on the ring, which the line says, and RX_VK_RECORDER_IDLE changes nothing; with RX_VK_RECORDER_PARTS=0 it names both"""
    if env.get(PARTS) == "0":
        return "(RX_VK_RECORDER_OWN=1)" in out and "(RX_VK_RECORDER_IDLE=wait)" in out
    return "; RX_VK_RECORDER_OWN=1" in out and "the recorder waits on the ring after" in out
# (case, its switches, what the env case's line must say)
CASES = (
    ("env", {}, "mode 3 own 0 idle_wait 0"),
    ("env", {OWN: "1", IDLE: "wait"}, "mode 3 own 1 idle_wait 1"),
    ("env", {OWN: "0", IDLE: "spin"}, "mode 3 own 0 idle_wait 0"),
    ("env", {OWN: "off"}, "mode 3 own 0 idle_wait 0"),
    ("env", {OWN: "1", IDLE: "wait", PARTS: "0"}, "mode 3 own 1 idle_wait 1"),
    ("own_skip", {OWN: "1"}, None),
    ("own_off", {}, None),
    ("own_off", {OWN: "0"}, None),
    ("own_other", {OWN: "1"}, None),
    ("own_outside", {OWN: "1"}, None),
    ("own_guard", {OWN: "1"}, None),
    ("idle_default", {}, None),
    ("idle_no_hooks", {IDLE: "wait"}, None),
    ("idle_parked", {IDLE: "wait"}, None),
    ("idle_race", {IDLE: "wait"}, None),
    ("own_slots", {OWN: "1"}, None),
    ("own_slots_wrong", {OWN: "1"}, "caught: a descriptor pool reset while a held packet binds a set from it (slot 1)"),
    ("own_slots_early", {OWN: "1"}, "caught: slot reused before its GPU work completed (slot 0)"),
    ("real_parked", {IDLE: "wait"}, None),
    ("real_timeout", {IDLE: "wait"}, None),
    ("real_race", {IDLE: "wait"}, None),
    ("real_stop", {IDLE: "wait"}, None),
    ("real_both", {OWN: "1", IDLE: "wait"}, None),
)


def check(exe, cases=CASES):
    """the failures, as text"""
    bad = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(lambda c: (c, run(exe, c[0], c[1])), cases))
    for (case, env, line), (code, out) in results:
        label = "%s %s" % (case, " ".join("%s=%s" % kv for kv in env.items()) or "(defaults)")
        if code != 0:
            bad.append("%s: exit %s\n%s" % (label, code, out.strip()[-600:]))
        elif line and line not in out:
            bad.append("%s: expected %r\n%s" % (label, line, out.strip()[-600:]))
        elif case == "env" and env.get(OWN) == "1" and not names_switches(env, out):
            bad.append("%s: the recorder's log line does not name the switches\n%s" % (label, out.strip()[-600:]))
    return bad


# (each broken vk_recorder.h, and the case that must catch it)
BROKEN = (
    ("vkEndCommandBuffer among the slot's own calls", "return k == B_vkResetCommandPool ||",
     "return k == B_vkEndCommandBuffer || k == B_vkResetCommandPool ||", "own_other", {OWN: "1"}),
    ("the guard removed", "    if (g->idle_at(end_pos)) {", "    if (end_pos || true) {", "own_guard", {OWN: "1"}),
    ("the switch ignored", 'g_own = env_on("RX_VK_RECORDER_OWN");', "g_own = true;", "own_off", {}),
    ("OwnSlot ignoring slot_begin()", "OwnSlot() { t_own_slot = t_slot_ready; }", "OwnSlot() { t_own_slot = true; }", "own_guard", {OWN: "1"}),
    ("the compare taken from W", "uint64_t compare = r;", "uint64_t compare = W.load(std::memory_order_acquire);", "idle_race", {IDLE: "wait"}),
    ("the wake removed", "            g_wake_by_address(&W);\n", "", "idle_parked", {IDLE: "wait"}),
    ("the wait's timeout taken out", "g_wait_on_address(&W, &compare, sizeof compare, 2);",
     "g_wait_on_address(&W, &compare, sizeof compare, 0xFFFFFFFFu);", "real_timeout", {IDLE: "wait"}),
)


# (vk_replay.cpp's WaitOnAddress adapter broken, and the real_ case that must catch it)
HOOKS_BROKEN = (
    ("a wake that does nothing", "[](void* a) { wake(a); }", "[](void*) {}", "real_parked"),
    ("a wait comparing against W as it is now", "{ return wait(a, c, n, ms) != 0; }",
     "{ (void)c; uint64_t now = *(volatile uint64_t*)a; return wait(a, &now, n, ms) != 0; }", "real_race"),
)


def caught(exe, case, env):
    """whether a broken build fails `case`. A real_ case runs the operating system's wait, which may return early (WaitOnAddress
    allows it) or start late under load, and so can now and then let a broken adapter through; a real break fails nearly every
    run. So a real_ case counts as caught when any of up to three runs fails: a fluke cannot make the suite intermittent"""
    for _ in range(3 if case.startswith("real_") else 1):
        if check(exe, ((case, env, None),)):
            return True
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "clang++"))
    parser.add_argument("--headers", required=True, help="Vulkan-Headers' include folder")
    args = parser.parse_args()
    cxx = shutil.which(args.cxx)
    if not cxx:
        raise SystemExit("C++ compiler not found: " + args.cxx)
    test_sources()
    recorder = (VK / "vk_recorder.h").read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="longshot-recorder-own-") as folder:
        out = Path(folder)
        bad = check(build(cxx, args.headers, out, recorder, "real"))
        if bad:
            raise SystemExit("FAIL:\n" + "\n".join(bad))
        print("PASS the switches: %d cases" % len(CASES))
        for i, (what, old, new, case, env) in enumerate(BROKEN):
            if case.startswith("real_") and os.name != "nt":
                print("SKIP broken: %s (the real adapter is Windows')" % what)
                continue
            if recorder.count(old) != 1:
                raise SystemExit("broken %r: the anchor %r must appear once in vk_recorder.h" % (what, old))
            exe = build(cxx, args.headers, out, recorder.replace(old, new), "broken%d" % i)
            if not caught(exe, case, env):
                raise SystemExit("FAIL: vk_recorder.h with %s passed %s" % (what, case))
            print("PASS broken: %s fails %s" % (what, case))
        if os.name == "nt":   # (vk_replay.cpp's adapter broken: the real_ cases, which run without the timeout, must catch it)
            hooks = wait_hooks()
            for i, (what, old, new, case) in enumerate(HOOKS_BROKEN):
                if hooks.count(old) != 1:
                    raise SystemExit("broken adapter %r: the anchor %r must appear once in rec_wait_hooks" % (what, old))
                exe = build(cxx, args.headers, out, recorder, "hooks%d" % i, hooks.replace(old, new))
                if not caught(exe, case, {IDLE: "wait"}):
                    raise SystemExit("FAIL: the adapter with %s passed %s" % (what, case))
                print("PASS broken adapter: %s fails %s" % (what, case))
    print("recorder own/idle: all passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
