"""RX_VK_RECORDER_PARTS, the hand-off by part (gpu/vk/vk_recorder.h post_part, boundary_parts, queue_lock_event; vk_internal.h
QueueMutex; docs/dev/reference/threads.md, The hand-off by part), against a fake Vulkan: tests/recorder_parts_test.cpp built with the
real vk_work.h, vk_recorder.h and vk_internal.h's QueueMutex.

  - handoff: two parts posted while the recorder is held in the first's packets; the producer waits neither at a part's end
    nor at replay_mu's release; the driver sees each part's calls, then its end and submit, made on the recorder thread, in
    order; a wait for the second part comes back only once it is submitted
  - settle: a fence wait on a thread without replay_mu reaches the driver only after the part handed over before it is submitted
  - queue: a thread about to take the queue's lock waits for the parts handed over; one holding it while the recorder waits for
    it at a part's submit does not wait for the recorder, and the part goes on once the lock is let go
  - slot: a slot whose part is submitted resets its pool with another packet in flight (OwnSlot, RX_VK_RECORDER_OWN unset)
  - slot_begin: vk_replay.cpp's SlotBegin (cut from it) posted with another packet in flight: the post does not wait; the
    driver sees the slot's command pool resets and command buffer begins on the recorder, after the packet ahead and before the
    recording's first command; the packet is not counted as a part. slot_begin_off: RX_VK_RECORDER_SLOT_BEGIN=0, not posted,
    and begin_recording's fallback (OwnSlot) makes them on the producer at once; the post publishes the packet.
    env_slot_begin_on/_off: RX_VK_RECORDER_SLOT_BEGIN as mode_init reads it from the environment
  - slot_fail_*: a fake driver refusal at each slot operation takes the renderer's fatal path before any more commands run.
  - slot_reuse_*: the real begin_recording and recording_wait, with the previous part and GPU separately gated; the fake
    resets and begins that reach the driver before the slot's GPU work completed are noted, each kind on its own, and
    fail the case when the gate opens (the recorder idle by then), and a control posts the slot's startup before its GPU
    wait (fence and batch): it must fail naming both a reset and a begin.
    Reuse waits for the slot's fence or batch timeline value and flushes a held batch when needed.
  - timeout: a wait for a part with a deadline comes back unmet in time, and owes the next part's submit a flush of what is held
    (vk_replay.cpp part_submit: a waiter's flush that came before its part was held, RX_VK_BATCH), once; a poll owes none
  - target: the flush owed is sent by the part the waiter waited for, not by the first part submitted after it gave up
  - retired: a pooled render target's image and view destroyed within rec::Retired (RX_VK_RECORDER_RETIRED, vk_texture.cpp
    pool_take_memory), with the ring's mark taken before the packet, reach the driver with the packet in flight; the same
    destroys outside it (an image's, a view's), and a buffer's within it, wait; retired_off: the switch off, both wait; retired_drain: the same with
    RX_VK_RECORDER_PARTS=0; retired_unrun: the mark taken after the packet (one written before the image was pooled, still in
    the ring), the recorder inside it: the image's and a view's destroys wait;
    retired_unpublished: the same with the packet written and not published yet (the mark is the write position);
    retired_no_recorder: Retired on a thread with no producer reads nothing and skips nothing;
    retired_on: rec::retired_on (do_present's keep) on with the recorder thread and the switch, off with =0 or the recorder
    broken (no ring or no thread: every call made directly);
    env_retired_on/_off: RX_VK_RECORDER_RETIRED as mode_init reads it from the environment
  - the sources: rec::Retired only around pool_take_memory's destroys of the pooled image (exactly), with the ring's mark
    pool_put kept (right after the image's node is made), after the new image is bound to its memory; pool_put the only way into the
    pool. Each retired case makes its call once the recorder is inside the held packet.

Then the controls: each with one piece of the hand-off broken must fail its case (the watchdog or a check), and the source
check must find each misplaced or widened scope, a scope without its mark, and a pool_put without it or with it under a
condition; a recorder that publishes its position past a packet before running it fails retired_unrun.

    python -I -B tests/test_recorder_parts.py --headers <Vulkan-Headers/include> [--cxx clang++]
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_recorder_sync as recsync  # noqa: E402  (its test_loader() and the paths)
from srccut import between, block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = recsync.ROOT
POST = "    if (!g_slot_begin.load(std::memory_order_relaxed) || !parts_wanted() || t_recorder) return false;\n"   # (its switch)
SLOT_BEGIN_DECL = "inline std::atomic<bool> g_slot_begin{false};"   # (a thread reading the mode before mode_init's store: off)
VK = recsync.VK
CASES = ("handoff", "settle", "queue", "slot", "slot_begin", "slot_begin_off", "timeout", "target", "retired", "retired_off",
         "retired_drain", "retired_unrun", "retired_unpublished", "retired_no_recorder", "env_retired_on", "env_retired_off",
         "env_slot_begin_on", "env_slot_begin_off", "slot_reuse_fence", "slot_reuse_batch", "slot_reuse_batch_flushed")
CASE_ENV = {"env_retired_on": {"RX_VK_RECORDER": "thread"},   # (the env cases: the switches as mode_init reads them)
            "env_retired_off": {"RX_VK_RECORDER": "thread", "RX_VK_RECORDER_RETIRED": "0"},
            "env_slot_begin_on": {"RX_VK_RECORDER": "thread"},
            "env_slot_begin_off": {"RX_VK_RECORDER": "thread", "RX_VK_RECORDER_SLOT_BEGIN": "0"}}
SLOT_FAILURES = (
    ("slot_fail_graphics_reset", "FATAL: recording slot graphics vkResetCommandPool failed (-1)"),
    ("slot_fail_upload_reset", "FATAL: recording slot upload vkResetCommandPool failed (-1)"),
    ("slot_fail_graphics_begin", "FATAL: recording slot graphics vkBeginCommandBuffer failed (-1)"),
    ("slot_fail_upload_begin", "FATAL: recording slot upload vkBeginCommandBuffer failed (-1)"),
    ("slot_fail_device_lost", "DEVICE LOST: recording slot graphics vkBeginCommandBuffer failed (-4)"),
)
PUT = "void pool_put(Dead& d) {"
SCOPE = ("{ rec::Retired retired(best->ring); for (auto& kv : best->views) if (kv.second) vkDestroyImageView(dev.device, "
         "kv.second, nullptr); vkDestroyImage(dev.device, best->image, nullptr); }")
MARK = "node->ring = rec::ring_mark();"
MADE = "const auto node = std::prev(pool_by_age.end());"
SIZE_CLASS = "if (!fit.dedicated && fit.bytes == target_pool::class_bytes(fit.bytes, target_block_bytes())) {"
TAKE = "bool pool_take_memory(ImageNeed& need, VkImage& image, VmaAllocation& allocation) {"


def code(text):
    """the text without its comments: a scope commented out is not one (comments and literals in one pass: a /* in a //
    comment or a string opens nothing)"""
    return re.sub(r"//[^\n]*|/\*.*?\*/|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'",
                  lambda c: "" if c.group()[0] == "/" else c.group(), text, flags=re.S)


def squash(text):
    """the text with no white space: a statement's shape, not its line breaks"""
    return re.sub(r"\s+", "", text)


def top_level_statement(fn, at):
    """whether the statement at `at` in a function's text (block()'s, from its head; comments taken out) is at the function's
    top level and starts a statement there (not in a block, nor an if's or a loop's body without braces)"""
    open_ = fn.find("{")
    before = fn[open_ + 1:at].rstrip()
    return 0 <= open_ < at and before.count("{") == before.count("}") and (not before or before[-1] in ";{}")


def retired_problems(texture, others):
    """what is wrong with rec::Retired's place: once, in pool_take_memory, around the pooled image's own destroys only (SCOPE,
    exactly), with the ring's mark pool_put kept for it, after the new image is bound to its memory; pool_put the only way into
    the pool, keeping the mark. others: {name: text} of the renderer's other files"""
    p = []
    take = code(block(texture, TAKE, where="vk_texture.cpp"))
    if code(texture).count("rec::Retired") != 1 or take.count("rec::Retired") != 1:
        p.append("vk_texture.cpp: rec::Retired must appear once, in pool_take_memory")
    for name, text in others.items():
        if "rec::Retired" in code(text) or "ring_mark" in code(text):   # (other files have Retired names of their own: SamplerBook)
            p.append("%s: Retired or ring_mark outside vk_texture.cpp's pool" % name)
    at = take.find("rec::Retired")
    scope, i = "", take.rfind("{", 0, at)   # (the block it is in, braces matched)
    if at >= 0 and i >= 0:
        depth = 0
        for j in range(i, len(take)):
            depth += {"{": 1, "}": -1}.get(take[j], 0)
            if not depth:
                scope = take[i:j + 1]
                break
    if squash(scope) != squash(SCOPE):
        p.append("pool_take_memory: the Retired scope must be exactly the pooled image's own destroys with its mark: " + SCOPE)
    if not (0 <= take.find("create_aliasing_image(") < at):
        p.append("pool_take_memory: the new image must be bound to the pooled memory before the Retired destroys")
    put = code(block(texture, PUT, where="vk_texture.cpp"))
    if code(texture).count("ring_mark()") != 1 or squash(MARK) not in squash(put):
        p.append("pool_put must keep the ring's mark (%s), and nothing else take one" % MARK)
    if squash(MADE + MARK) not in squash(put) or not top_level_statement(put, put.find("const auto node")):
        p.append("pool_put: the mark taken right after the image's node is made (%s %s), at its top level: every pooled "
                 "image's, past no return or condition" % (MADE, MARK))
    if code(texture).count("pool_by_age.push_back(") != 1 or "pool_by_age.push_back(" not in put:
        p.append("vk_texture.cpp: only pool_put puts an image into the pool")
    return p


PRESENT = "void do_present(const nvn_tex* t, const int crop[4], uint64_t native_generation = 0) {"
SOURCE = ("const bool retired = rec::retired_on(); const uint64_t swept_upto = retired ? completed() : 0; "
          "if (tex) src = tex->image, sw = tex->width, sh = tex->height; "
          "if (tex && retired) tex->last_value = std::max(tex->last_value, std::max(value, swept_upto + 1));")
SWEEP = "texture_frame(retired ? swept_upto : completed());"
RETIRED_ON = ("inline bool retired_on() { return mode() == THREAD && g_retired.load(std::memory_order_relaxed) && "
              "!g_rec.broken.load(std::memory_order_relaxed); }")
RETIRED_T = "t_retired = g_retired.load(std::memory_order_relaxed) && g && g->idle_at(mark);"   # (Retired's reading)
RETIRED_DECL = "inline std::atomic<bool> g_retired{false};"   # (a thread reading the mode before mode_init's store waits)
# (mode_init publishes the mode after the switches it stores, release; mode() reads it with acquire: do_present's retired_on,
# seeing THREAD, sees RX_VK_RECORDER_RETIRED, not the initial false)
def norm(text):
    """code's tokens with white space only where two words meet: a line break, a brace on its own line or wrapped arguments
    change nothing"""
    return re.sub(r" (?=\W)|(?<=\W) ", "", re.sub(r"\s+", " ", text)).strip()


def recorder_norm(recorder):
    """the header normalized: each comment a space between tokens, as the compiler takes it, and each literal's text in
    hex, so a brace, a return or a # in a log line is not code (comments and literals in one pass: a /* in a // comment
    or a string opens nothing); ::std:: and std::memory_order::x spelled one way"""
    text = re.sub(r"//[^\n]*|/\*.*?\*/|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'",
                  lambda c: " " if c.group()[0] == "/" else c.group()[0] + c.group()[1:-1].encode().hex() + c.group()[0],
                  recorder, flags=re.S)
    text = re.sub(r"(?<![\w:])::std::", "std::", text)
    return re.sub(r"\bstd::memory_order::(\w+)", r"std::memory_order_\1", norm(text))


MODE_DECL = norm("inline std::atomic<int> g_mode{-1};")
MODE_CAS = norm("if (!g_mode.compare_exchange_strong(was, m, std::memory_order_release, std::memory_order_acquire)) return was;")
MODE_FN = norm("inline int mode() { const int m = g_mode.load(std::memory_order_acquire); return m >= 0 ? m : mode_init(); }")
RETIRED_SRC = 'g_retired.store(env_on_or("RX_VK_RECORDER_RETIRED", 1), std::memory_order_relaxed);'
RETIRED_STORE = recorder_norm(RETIRED_SRC)
SETTER_STORE = norm("g_mode.store(m, std::memory_order_relaxed);")
SETTER = norm("inline void set_mode(int m)")
CANDIDATE = norm("const int m = mode_from_env(&refused);")   # (the one value mode_init's branch and publish both read)
# (every use of g_mode in vk_recorder.h, its only file: these and nothing else)
MODE_USES = (MODE_DECL[MODE_DECL.index("g_mode"):], "g_mode.load(std::memory_order_relaxed)",
             "g_mode.load(std::memory_order_acquire)", MODE_CAS[MODE_CAS.index("g_mode"):], SETTER_STORE)


def order_problems(recorder):
    return order_problems_norm(recorder_norm(recorder))


def statement_at(s, at):
    """whether a statement of s's outermost braces starts at `at`: not nested, not an if's or a loop's body"""
    return at > 0 and s[at - 1] in ";{}" and s.count("{", 0, at) - s.count("}", 0, at) == 1


def order_problems_norm(t):
    """the mode and the switch are shared (each declaration a statement of its own: no static, no thread_local), the mode
    unset and the switch off; mode_init's THREAD branch, a statement of it, stores the switch as a statement of its own;
    then a statement of mode_init publishes the mode once, with release (acquire when it loses), the value the branch
    tested (const); mode_init touches the mode nowhere else, has no preprocessor conditional and no goto, and returns
    only the publish's loser's value or, last, what it published; mode(), defined once, returns what it read with
    acquire or mode_init's result; every use of the mode is a load, that publish, or set_mode's store (the checks', named
    nowhere in the header but its own declaration)"""
    bad = []
    init = block(t, "inline int mode_init()", where="vk_recorder.h")
    branch = block(init, "if(m==THREAD){", where="mode_init")
    setter = block(t, SETTER + "{", where="vk_recorder.h")
    at, cas, start = branch.find(RETIRED_STORE), init.find(MODE_CAS), init.find(branch)
    for decl in (MODE_DECL, norm(RETIRED_DECL)):
        if t.count(decl) != 1 or not re.search(r"[;{}]" + re.escape(decl), t):
            bad.append("not declared once as a statement of its own (shared, %s): %s" % (decl.split("{")[1], decl))
    if sorted(set(re.findall(r"\bg_retired\b(.)", t))) != [".", "{"] or len(re.findall(r"\bg_retired\{", t)) != 1:
        bad.append("g_retired declared again (a local or another copy the store could reach instead of the shared one)")
    if not (statement_at(branch, at) and t.count("g_retired.store(") == 1):
        bad.append("RX_VK_RECORDER_RETIRED not stored once, as a statement of mode_init's THREAD branch")
    if not (statement_at(init, start) and statement_at(init, cas) and start + len(branch) <= cas
            and init.count(CANDIDATE) == 1 and not re.search(r"#\s*(?:if|ifdef|ifndef|elif|else|endif)\b|\bgoto\b", init)
            and init.count("g_mode") == 1 and len(re.findall(r"\breturn\b", init)) == 2 and init.endswith(";return m;}")):
        bad.append("mode_init's THREAD branch and one publish of the same const value not its own statements in that "
                   "order, a preprocessor conditional or a goto in it, another use of the mode, or another return")
    if re.search(r"\bset_mode\b", t.replace(SETTER, "")):
        bad.append("set_mode (the checks') named in the header")
    if t.count(MODE_FN) != 1 or len(re.findall(r"\bmode\(\)[^;{}()]*\{", t)) != 1:   # (any definition, any return type)
        bad.append("mode() not defined once, returning what it read with acquire, or mode_init's result")
    uses = [t[u.start():u.start() + 120] for u in re.finditer(r"\bg_mode\b", t)]
    if any(not u.startswith(MODE_USES) for u in uses) or sum(u.startswith(SETTER_STORE) for u in uses) != 1 \
            or setter.count(SETTER_STORE) != 1:
        bad.append("a use of the mode other than a load, mode_init's publish and set_mode's store")
    return ["vk_recorder.h: " + b + " (%s ... %s ... %s)" % (RETIRED_SRC, MODE_CAS, MODE_FN) for b in bad]


def present_problems(replay):
    """do_present names its source's image after texture_frame's sweep (the headless blit, the window's): with Retired on
    the image's end must wait for the present's value and past what that sweep reads as done (a held present runs after
    later values are done), so the sweep does not pool it (its ring mark taken) ahead of those packets; with it off the
    present is main's (no source kept, the sweep reading the GPU at its call)"""
    present = squash(code(block(replay, PRESENT, where="vk_replay.cpp")))
    at, sweep = present.find(squash(SOURCE)), present.find(squash(SWEEP))
    if 0 <= at < sweep and present.count("texture_frame(") == 1:
        return []
    return ["do_present: the source kept to the present's value and past the sweep's reading, Retired on only, before the "
            "sweep, which reads the same then and the GPU otherwise: %s ... %s" % (SOURCE, SWEEP)]


def test_retired_sources():
    replay = (VK / "vk_replay.cpp").read_text(encoding="utf-8")
    if present_problems(replay):
        raise SystemExit("sources:\n  " + "\n  ".join(present_problems(replay)))
    for what, old, new in (("the present's source not kept to its value",
                            "        if (tex && retired) tex->last_value = std::max(tex->last_value, std::max(value, swept_upto + 1));\n",
                            ""),
                           ("the source kept to its value only (a held present's done already)",
                            "std::max(value, swept_upto + 1)", "value"),
                           ("the sweep reading the GPU again", SWEEP, "texture_frame(completed());"),
                           ("the source kept with Retired off too", "if (tex && retired) tex->last_value", "if (tex) tex->last_value"),
                           ("the sweep reading the early snapshot with Retired off too", SWEEP, "texture_frame(swept_upto);")):
        broken = replay.replace(old, new, 1)
        if broken == replay or not present_problems(broken):
            raise SystemExit("sources: the control with %s passed" % what)
    recorder_code = squash(code((VK / "vk_recorder.h").read_text(encoding="utf-8")))
    if recorder_code.count(squash(RETIRED_ON)) != 1 or recorder_code.count("boolretired_on(") != 1:
        raise SystemExit("sources: vk_recorder.h: retired_on as Retired reads it, the recorder thread with the switch on "
                         "and its ring not broken: "
                         + RETIRED_ON)
    recorder =(VK / "vk_recorder.h").read_text(encoding="utf-8")
    if order_problems(recorder):
        raise SystemExit("sources:\n  " + "\n  ".join(order_problems(recorder)))
    # (edits that change nothing the compiler sees, made all over the header: the check still passes)
    cas_line = "    if (!g_mode.compare_exchange_strong(was, m, std::memory_order_release, std::memory_order_acquire)) return was;\n"
    from_env = "inline int mode_from_env(bool* refused) {"
    for what, edited in (("every opening brace moved to a fresh line", re.sub(r"\s*\{", "\n{", recorder)),
                         ("argument lists wrapped (lines with no literal, comment or directive)",
                          "\n".join(line if re.search(r"[\"'#]|//|/\*|\*/", line) else line.replace(", ", ",\n        ")
                                    for line in recorder.split("\n"))),
                         ("the mode declared with ::std::",
                          recorder.replace("inline std::atomic<int> g_mode{-1};", "inline ::std::atomic<int> g_mode{-1};")),
                         ("a log line after the publish naming {, return and #if",
                          recorder.replace(cas_line, cas_line + '    if (m == OFF) ::mkwvk::logf("vk: { return #if");\n')),
                         ("a // comment naming /* before the switch's declaration",
                          recorder.replace(RETIRED_DECL, "// (a /* in a line comment)\n" + RETIRED_DECL + "   /* after */")),
                         ("a comment between a return and its value", re.sub(r"\breturn (?=\w)", "return/*x*/", recorder)),
                         ("a // comment naming /* before the publish, a block comment after it",
                          recorder.replace(cas_line, "    // (a /* in a line comment)\n" + cas_line + "    /* after */\n")),
                         ("mode() reading with ::std::memory_order::acquire",
                          recorder.replace("const int m = g_mode.load(std::memory_order_acquire);",
                                           "const int m = g_mode.load(::std::memory_order::acquire);")),
                         ("another relaxed load, spelled memory_order::relaxed",
                          recorder.replace("} // namespace mkwvk::rec",
                                           "inline int peek_mode() { return g_mode.load(std::memory_order::relaxed); }\n"
                                           "} // namespace mkwvk::rec")),
                         ("a forward declaration of set_mode",
                          recorder.replace(from_env, "inline void set_mode(int m);\n" + from_env))):
        if edited == recorder or order_problems(edited):
            raise SystemExit("sources: the order check refuses %s: %s" % (what, order_problems(edited)))
    base = recorder_norm(recorder)   # (the controls edit the normalized code: a reformat of the header changes none of them)
    init = block(base, "inline int mode_init()", where="vk_recorder.h")
    branch = block(init, "if(m==THREAD){", where="mode_init")
    orders = "std::memory_order_release,std::memory_order_acquire))return was;"
    publish = norm("int was = -1;")
    thread_env = recorder_norm('if (!strcmp(e, "thread")) return THREAD;')
    declared = (norm(from_env), SETTER + ";" + norm(from_env))   # (set_mode declared before mode_from_env names it)
    for what, edits in (
            ("the mode published without release (acquire on both)",
             [(orders, "std::memory_order_acquire,std::memory_order_acquire))return was;")]),
            ("the mode read relaxed", [(norm("const int m = g_mode.load(std::memory_order_acquire);"),
                                        norm("const int m = g_mode.load(std::memory_order_relaxed);"))]),
            ("the losing mode_init not acquiring", [(orders, "std::memory_order_release,std::memory_order_relaxed))return was;")]),
            ("the switch stored after the publish", [(RETIRED_STORE, ""), (MODE_CAS, MODE_CAS + RETIRED_STORE)]),
            ("the THREAD branch moved after the publish", [(branch, ""), (MODE_CAS, MODE_CAS + branch)]),
            ("the value made THREAD after the THREAD branch",
             [(CANDIDATE, norm("int m = mode_from_env(&refused);")), (publish, "if(m==DEFER)m=THREAD;" + publish)]),
            ("the switch's store under #ifdef",   # ((void)0; ahead: a statement of the branch, the directive alone wrong)
             [(RETIRED_STORE, "#ifdef _WIN32 (void)0;" + RETIRED_STORE + "#endif ")]),
            ("a goto past the THREAD branch to the publish",
             [(branch, 'if(!getenv("RX_VK_RECORDER"))goto publish;' + branch), (publish, "publish:" + publish)]),
            ("the switch thread-local", [(norm(RETIRED_DECL), "constinit thread_local " + norm(RETIRED_DECL))]),
            ("the mode thread-local", [(MODE_DECL, "thread_local " + MODE_DECL)]),
            ("a relaxed mode() under #ifdef NDEBUG",
             [(MODE_FN, "#ifdef NDEBUG inline auto mode(){const int m=g_mode.load(std::memory_order_relaxed);"
               "return m>=0?m:mode_init();}#else " + MODE_FN + "#endif ")]),
            ("a local g_retired shadowing the shared one in the THREAD branch",
             [(RETIRED_STORE, norm("static std::atomic<bool> g_retired{false};") + RETIRED_STORE)]),
            ("the THREAD branch deferred to a lambda run after the publish",
             [(branch, "auto late=[&]{" + branch + "};"), (MODE_CAS, MODE_CAS + "late();")]),
            ("the THREAD branch under a condition", [(branch, 'if(getenv("RX_VK_RECORDER"))' + branch)]),
            ("the switch stored under a condition", [(RETIRED_STORE, 'if(getenv("RX_VK_RECORDER_RETIRED"))' + RETIRED_STORE)]),
            ("the publish nested", [(MODE_CAS, "if(m!=OFF){" + MODE_CAS + "}")]),
            ("a relaxed store over the publish", [(MODE_CAS, MODE_CAS + norm("g_mode.store(m, std::memory_order_relaxed);"))]),
            ("an extra publishing CAS", [(publish, publish + norm("{ int x = -1; g_mode.compare_exchange_strong(x, m); }"))]),
            ("a return before the publish", [(publish, "if(m==THREAD)return m;" + publish)]),
            ("a return after the publish", [(MODE_CAS, MODE_CAS + "if(m==OFF)return THREAD;")]),
            ("mode_init returning other than what it published",
             [(init, init[:-len("return m;}")] + "return m==OFF?THREAD:m;}")]),
            ("the mode named by an alias", [(publish, "auto&alias=g_mode;" + publish)]),
            ("mode() reading the mode again, relaxed",
             [(norm("return m >= 0 ? m : mode_init(); }"), norm("return m >= 0 ? g_mode.load(std::memory_order_relaxed) : mode_init(); }"))]),
            ("a relaxed store of the mode in another function",
             [(MODE_FN, MODE_FN + norm("inline void elsewhere() { g_mode.store(THREAD, std::memory_order_relaxed); }"))]),
            ("mode_from_env publishing THREAD",
             [(thread_env, norm('if (!strcmp(e, "thread")) { g_mode.store(THREAD, std::memory_order_relaxed); return THREAD; }'))]),
            ("mode_from_env publishing THREAD through set_mode",
             [declared, (thread_env, norm('if (!strcmp(e, "thread")) { set_mode(THREAD); return THREAD; }'))]),
            ("mode_from_env publishing THREAD through a pointer to set_mode",
             [declared, (thread_env, norm('if (!strcmp(e, "thread")) { auto f = &set_mode; f(THREAD); return THREAD; }'))]),
            ("the mode starting at THREAD", [(MODE_DECL, MODE_DECL.replace("{-1}", "{THREAD}"))])):
        broken = base
        for old, new in edits:
            if broken.count(old) != 1:
                raise SystemExit("sources: the control with %s: %r is not in vk_recorder.h once" % (what, old[:60]))
            broken = broken.replace(old, new, 1)
        if not order_problems_norm(broken):
            raise SystemExit("sources: the control with %s passed" % what)
    texture = (VK / "vk_texture.cpp").read_text(encoding="utf-8")
    others = {f.name: f.read_text(encoding="utf-8", errors="replace") for f in sorted(VK.glob("*.cpp")) + sorted(VK.glob("*.h"))
              if f.name not in ("vk_texture.cpp", "vk_recorder.h")}
    problems = retired_problems(texture, others)
    if problems:
        raise SystemExit("sources:\n  " + "\n  ".join(problems))
    take = block(texture, TAKE, where="vk_texture.cpp")
    put = block(texture, PUT, where="vk_texture.cpp")
    destroys = "        vkDestroyImage(dev.device, best->image, nullptr);\n    }"

    def in_take(old, new):
        return texture.replace(take, take.replace(old, new, 1), 1)

    controls = (
        ("a Retired in vk_menu.cpp", texture, dict(others, **{"vk_menu.cpp": "void f() { rec::Retired r(0); }"})),
        ("a buffer destroyed within the scope", in_take(destroys, destroys[:-1] + "    vkDestroyBuffer(dev.device, b, nullptr);\n    }"), others),
        ("the new image destroyed within the scope", in_take(destroys, destroys[:-1] + "    vkDestroyImage(dev.device, made, nullptr);\n    }"), others),
        ("the scope before the new image is bound", in_take("    VkImage made = VK_NULL_HANDLE;", "    { rec::Retired early(best->ring); }\n    VkImage made = VK_NULL_HANDLE;"), others),
        ("Retired given no mark", in_take("rec::Retired retired(best->ring);", "rec::Retired retired(0);"), others),
        ("pool_put without the mark", texture.replace(put, put.replace(MARK, "", 1), 1), others),
        ("pool_put's mark in the size-class branch only", texture.replace(put, put.replace(MARK, "", 1).replace(
            SIZE_CLASS, SIZE_CLASS + "\n        " + MARK, 1), 1), others),
        ("pool_put's mark under an if", texture.replace(put, put.replace(MARK, "if (!fit.dedicated) " + MARK, 1), 1), others),
        ("pool_put's mark past an early return", texture.replace(put, put.replace(MARK, "", 1).replace(
            SIZE_CLASS, "if (fit.dedicated) return;\n    " + MARK + "\n    " + SIZE_CLASS, 1), 1), others),
        ("another way into the pool", texture + "\nvoid g(Pooled q) { pool_by_age.push_back(q); }\n", others),
    )
    for what, t, o in controls:
        if t == texture and o is others:
            raise SystemExit("sources: the control with %s changed nothing" % what)
        if not retired_problems(t, o):
            raise SystemExit("sources: the control with %s passed" % what)
    print("PASS sources: rec::Retired only around pool_take_memory's destroys of the pooled image, with the ring's mark pool_put "
          "kept, after its memory is rebound; the present's source kept past its value and the sweep's reading; the mode "
          "published with release and read with acquire (controls)")


def queue_mutex(internal):
    """vk_internal.h's queue_lock_hook and QueueMutex"""
    return between(internal, "inline void (*queue_lock_hook)(int phase, bool settles) = nullptr;", "\nstruct Device {") + "\n"


def build(cxx, headers, out, recorder_text, name, replay=None):
    d = out / name
    d.mkdir()
    (d / "vk_loader.h").write_text(recsync.test_loader(), encoding="utf-8")
    work = (VK / "vk_work.h").read_text(encoding="utf-8")
    (d / "vk_work.h").write_text(work, encoding="utf-8")
    (d / "vk_recorder.h").write_text(recorder_text, encoding="utf-8")
    for h in ("gpu_wait_stats.h", "vk_new.h", "part_adaptive_fast.h"):
        shutil.copyfile(VK / h, d / h)
    (d / "queue_mutex.inc").write_text(queue_mutex((VK / "vk_internal.h").read_text(encoding="utf-8")), encoding="utf-8")
    if replay is None:
        replay = (VK / "vk_replay.cpp").read_text(encoding="utf-8")
    (d / "slot_begin.inc").write_text(block(replay, "struct SlotBegin {", where="vk_replay.cpp") + ";\n", encoding="utf-8")
    wait = "void recording_wait(Recording& r) {"
    (d / "recording_state.inc").write_text(between(replay, "struct Recording {", wait, where="vk_replay.cpp"), encoding="utf-8")
    (d / "recording_reuse.inc").write_text(
        "\n".join(block(replay, marker, where="vk_replay.cpp")
                  for marker in (wait, "Recording& begin_recording(uint64_t value) {")) + "\n", encoding="utf-8")
    exe = d / "recorder_parts_test.exe"
    cmd = [cxx, "-std=c++20", "-include", recsync.ENV_ON_H, "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
           "-Wno-missing-field-initializers", "-DVK_NO_PROTOTYPES", "-D_CRT_SECURE_NO_WARNINGS", "-DRX_REC_TEST_HOOKS",
           "-I" + str(d), "-I" + str(headers), str(ROOT / "tests" / "recorder_parts_test.cpp"), "-o", str(exe)]
    if os.name != "nt":
        cmd.append("-pthread")
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        raise SystemExit("%s: the build failed:\n%s" % (name, r.stdout))
    return exe


def run(exe, case):
    env = {k: v for k, v in os.environ.items() if not k.startswith("RX_VK_RECORDER")}
    env.update(CASE_ENV.get(case, {}))
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    try:
        r = subprocess.run([str(exe), case], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env, timeout=60,
                           creationflags=flags)
        return r.returncode, r.stdout
    except subprocess.TimeoutExpired as e:
        out = e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
        return None, out + "\nTIMEOUT"


def strip_comments(text):
    """the code with each comment a space, its string and character literals kept whole"""
    return re.sub(r'"(?:\\.|[^"\\\n])*"|(?<!\w)(?:u8|[uUL])?\'(?:\\.|[^\'\\\n])+\'|/\*.*?\*/|//[^\n]*',
                  lambda m: " " if m.group(0)[0] == "/" else m.group(0), text, flags=re.S)


def decl_problem(recorder):
    """RX_VK_RECORDER_SLOT_BEGIN's switch declared once, in the code (not a comment), off until mode_init reads it"""
    code = strip_comments(recorder)
    if code.count(SLOT_BEGIN_DECL) != 1 or len(re.findall(r"\bg_slot_begin\s*[{=(]", code)) != 1:
        return "vk_recorder.h: RX_VK_RECORDER_SLOT_BEGIN declared once, off until mode_init reads it: " + SLOT_BEGIN_DECL
    return None


def broken(text, old, new, what):
    if text.count(old) != 1:
        raise SystemExit("vk_recorder.h: the control %r's anchor must appear once: %r" % (what, old))
    return text.replace(old, new)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "clang++"))
    parser.add_argument("--headers", type=Path, required=True)
    args = parser.parse_args()
    cxx = shutil.which(args.cxx)
    if not cxx:
        raise SystemExit("C++ compiler not found: " + args.cxx)
    recorder = (VK / "vk_recorder.h").read_text(encoding="utf-8")
    if decl_problem(recorder):
        raise SystemExit(decl_problem(recorder))
    on_early = recorder.replace(SLOT_BEGIN_DECL, "// " + SLOT_BEGIN_DECL + "\ninline std::atomic<bool> g_slot_begin{true};", 1)
    if on_early == recorder or not decl_problem(on_early):
        raise SystemExit("vk_recorder.h: the control with the switch on before mode_init (the old declaration in a comment) "
                         "passed")
    # (each control breaks one piece of the hand-off; the case it names must fail)
    controls = (
        ("the producer drains at a part's end (the part's packet run on the producer after a wait)", "handoff",
         broken(recorder, "    if (!parts_wanted() || t_queue_held || t_recorder) return 0;",
                "    if (Recorder* g = t_prod) g->wait_idle(B_vkEndCommandBuffer);\n    if (!parts_wanted() || t_queue_held || t_recorder) return 0;",
                "drain")),
        ("a fence wait made without the parts submitted", "settle",
         broken(recorder, "        if (!t_settled) g_rec.settle_parts(k, kSettleNs);\n", "", "settle")),
        ("the queue's lock taken without the parts submitted", "queue",
         broken(recorder, "    if (settles && !t_recorder && !t_queue_held && !t_settled && parts_wanted()) g_rec.settle_parts(B_QUEUE_LOCK);\n", "",
                "queue settle")),
        ("a wait under the queue's lock not given up (the deadlock)", "queue",
         broken(recorder, "        return t_present_held || chain_waiters.load(std::memory_order_seq_cst) > 0;   // (the recorder waits for this thread)",
                "        return false;", "escape")),
        ("a wait for the parts that ends unmet owes no flush", "timeout",
         broken(recorder, "                while (want > was && !flush_owed_upto.compare_exchange_weak(was, want, std::memory_order_acq_rel)) {}\n",
                "                (void)want, (void)was;\n", "owed")),
        ("a poll owes a flush", "timeout",
         broken(recorder, "            if (timeout_ns) {\n                const uint64_t want", "            {\n                const uint64_t want", "poll")),
        ("the flush owed sent by the first part after it, not the waiter's", "target",
         broken(recorder, "    if (cur < upto) return false;\n", "    (void)cur;\n", "target")),
        ("a slot's reset waits for the recorder (slot_begin without the hand-off by part)", "slot",
         broken(recorder, "if ((!g_own && !g_parts.load(std::memory_order_relaxed)) ||", "if (!g_own ||", "slot")),
        ("every destroy one of Retired's", "retired",
         broken(recorder, "{ return k == B_vkDestroyImageView || k == B_vkDestroyImage; }", "{ return k != B_REPLAY_UNLOCK; }", "every destroy")),
        ("Retired not looked at by part", "retired",
         broken(recorder, "    if (t_retired && retired_call(k)) return;   // (a pooled target's destroys, the recorder past its mark: Retired)\n",
                "", "by part")),
        ("Retired not looked at without the hand-off by part", "retired_drain",
         broken(recorder, "        else if (t_retired && retired_call(k)) return;   // (a pooled target's destroys, the recorder past its mark: Retired)\n",
                "", "drain")),
        ("Retired ignoring RX_VK_RECORDER_RETIRED", "retired_off",
         broken(recorder, RETIRED_T, "t_retired = g && g->idle_at(mark);", "switch")),
        ("Retired ignoring its mark (a packet naming the image still in the ring)", "retired_unrun",
         broken(recorder, RETIRED_T, RETIRED_T.replace("g->idle_at(mark)", "mark"), "mark")),
        ("the mark the published position, not the written one", "retired_unpublished",
         broken(recorder, "return g ? g->w : UINT64_MAX;", "return g ? g->W.load() : UINT64_MAX;", "published")),
        ("retired_on with the recorder broken", "retired_on",
         broken(recorder, "!g_rec.broken.load(std::memory_order_relaxed); }", "true; }", "broken ring")),
        ("retired_on ignoring the switch", "retired_on",
         broken(recorder, "return mode() == THREAD && g_retired.load(std::memory_order_relaxed) &&",
                "return mode() == THREAD &&", "on switch")),
        ("Retired reading a producer that is not there", "retired_no_recorder",
         broken(recorder, RETIRED_T, RETIRED_T.replace("&& g &&", "&&"), "null")),
        ("the recorder's position published past a packet before it runs", "retired_unrun",
         broken(recorder, "        size_t len;\n        if (p->run == &fast_pod_sentinel) [[likely]] {",
                "        R.store(r + (p->run == &fast_pod_sentinel ? (size_t)p->size : (size_t)(reinterpret_cast<const uint8_t*>"
                "(p->next) - reinterpret_cast<const uint8_t*>(p))), std::memory_order_release);\n"
                "        size_t len;\n        if (p->run == &fast_pod_sentinel) [[likely]] {", "early R")),
        ("a view's destroy let through whenever the switch is on", "retired_unrun",
         broken(recorder, "    if (t_retired && retired_call(k)) return;   // (a pooled target's destroys, the recorder past its mark: Retired)\n",
                "    if ((t_retired || (g_retired && k == B_vkDestroyImageView)) && retired_call(k)) return;\n", "views")),
        ("a view's destroy let through without the hand-off by part", "retired_drain",
         broken(recorder, "        else if (t_retired && retired_call(k)) return;   // (a pooled target's destroys, the recorder past its mark: Retired)\n",
                "        else if ((t_retired || k == B_vkDestroyImageView) && retired_call(k)) return;\n", "views drain")),
        ("RX_VK_RECORDER_RETIRED not read from the environment", "env_retired_off",
         broken(recorder, 'g_retired.store(env_on_or("RX_VK_RECORDER_RETIRED", 1), std::memory_order_relaxed);',
                "g_retired.store(true, std::memory_order_relaxed);", "env")),
        ("Retired's scope not ended", "retired",
         broken(recorder, "    ~Retired() { t_retired = was; }", "    ~Retired() {}", "scope")),
    )
    slot_controls = (
        ("a slot's resets and begins posted with RX_VK_RECORDER_SLOT_BEGIN=0", "slot_begin_off",
         "posted with RX_VK_RECORDER_SLOT_BEGIN=0",
         broken(recorder, POST, POST.replace("!g_slot_begin.load(std::memory_order_relaxed) || ", ""), "slot_begin switch")),
        # (made there, the producer's own resets wait for the recorder held in the packet in flight: the case's watchdog)
        ("a slot's resets and begins made on the producer, ahead of the ring", "slot_begin",
         "watchdog: a slot's resets and begins waited for the recorder held in another packet",
         broken(recorder, POST, POST + "    if (g_slot_begin) return f(), true;\n", "slot_begin producer")),
        ("a slot's resets and begins not published at their post", "slot_begin",
         "the slot's packet not published at its post",
         broken(recorder, "    g->w += need;\n    g->flush();\n    return true;\n",
                "    g->w += need;\n    return true;\n", "slot_begin flush")),
        ("RX_VK_RECORDER_SLOT_BEGIN not read from the environment", "env_slot_begin_off",
         "RX_VK_RECORDER_SLOT_BEGIN not read as the renderer reads it",
         broken(recorder, 'g_slot_begin.store(env_on_or("RX_VK_RECORDER_SLOT_BEGIN", 1), std::memory_order_relaxed);',
                "g_slot_begin.store(true, std::memory_order_relaxed);", "slot_begin env")),
        ("a slot's resets and begins counted as a part", "slot_begin",
         "the slot's packet counted as a part",
         broken(recorder, "hdr->op = OP_SLOT_BEGIN", "hdr->op = OP_PART", "slot_begin part")),
        ("a slot's resets and begins counted as a part sent", "slot_begin",
         "the slot's packet counted as a part sent (a wait for it never met)",
         broken(recorder, "hdr->run = &thunk_at<F>, hdr->op = OP_SLOT_BEGIN",
                "g->parts_sent.fetch_add(1), hdr->run = &thunk_at<F>, hdr->op = OP_SLOT_BEGIN", "slot_begin sent")),
    )
    reuse_controls = (
        ("slot_reuse_fence", "if (!rec::wait_part(rec_ticket[r.slot]))",
         "if (false && !rec::wait_part(rec_ticket[r.slot]))",
         "recording started before the slot's GPU work completed"),
        ("slot_reuse_fence", "vkWaitForFences(dev.device, 1, &r.fence, VK_TRUE, UINT64_MAX);",
         "vkWaitForFences(dev.device, 1, &r.fence, VK_TRUE, 0);", "the slot's GPU wait was bounded"),
        ("slot_reuse_batch", "vkWaitSemaphores(dev.device, &wi, UINT64_MAX);",
         "vkWaitSemaphores(dev.device, &wi, 0);", "the slot's GPU wait was bounded"),
    )
    test_retired_sources()
    bad = []
    with tempfile.TemporaryDirectory(prefix="recorder-parts-") as tmp:
        out = Path(tmp)
        exe = build(cxx, args.headers, out, recorder, "real")
        for case in CASES:
            code, text = run(exe, case)
            print("---- %s\n%s" % (case, text.rstrip()))
            if code != 0 or ("PASS " + case) not in text:
                bad.append("%s failed" % case)
        for case, expected in SLOT_FAILURES:
            code, text = run(exe, case)
            print("---- %s\n%s" % (case, text.rstrip()))
            if code != 3 or expected not in text.splitlines():
                bad.append("%s expected exit 3 and %r, got exit %s" % (case, expected, code))
        for i, (what, case, text) in enumerate(controls):
            code, out_text = run(build(cxx, args.headers, out, text, "control%d" % i), case)
            if code in (0, None):
                bad.append("the control with %s did not fail %s as expected (exit %s)\n%s"
                           % (what, case, code, out_text))
            else:
                print("PASS control: %s fails %s" % (what, case))
        for i, (what, case, expected, text) in enumerate(slot_controls):
            code, out_text = run(build(cxx, args.headers, out, text, "slot_control%d" % i), case)
            if code != 1 or "FAIL: " + expected not in out_text.splitlines():
                bad.append("the control with %s expected %r in %s with exit 1, got exit %s\n%s"
                           % (what, expected, case, code, out_text))
            else:
                print("PASS control: %s fails %s" % (what, case))
        replay = (VK / "vk_replay.cpp").read_text(encoding="utf-8")
        wait = block(replay, "void recording_wait(Recording& r) {", where="vk_replay.cpp")
        for i, (case, old, new, expected) in enumerate(reuse_controls):
            if wait.count(old) != 1:
                raise SystemExit("recording_wait: the control anchor %r must appear once" % old)
            changed = replay.replace(wait, wait.replace(old, new), 1)
            code, out_text = run(build(cxx, args.headers, out, recorder, "reuse_control%d" % i, changed), case)
            if code != 1 or "FAIL: " + expected not in out_text.splitlines():
                bad.append("the control with %s expected %r in %s with exit 1, got exit %s\n%s"
                           % (new, expected, case, code, out_text))
            else:
                print("PASS control: %s fails with %s" % (case, new))
        # (a slot's startup posted before its GPU wait: the recorder makes the resets and begins while the wait is still
        # blocked, the fakes' gate closed, whatever order the log shows)
        begin = block(replay, "Recording& begin_recording(uint64_t value) {", where="vk_replay.cpp")
        old = "        recording_wait(r);\n"
        new = "        rec::post_slot_begin(SlotBegin{dev.device, r.pool, VK_NULL_HANDLE, r.cmd, VK_NULL_HANDLE});\n" + old
        if begin.count(old) != 1:
            raise SystemExit("begin_recording: the control anchor %r must appear once" % old)
        expected = "the slot's resets and begins reached the driver before its GPU work completed (a reset, a begin)"
        for case in ("slot_reuse_batch", "slot_reuse_fence"):
            changed = replay.replace(begin, begin.replace(old, new), 1)
            code, out_text = run(build(cxx, args.headers, out, recorder, "early_control_" + case, changed), case)
            if code != 1 or "FAIL: " + expected not in out_text.splitlines():
                bad.append("the control with the slot's startup posted before its GPU wait expected %r in %s with exit 1, "
                           "got exit %s\n%s" % (expected, case, code, out_text))
            else:
                print("PASS control: %s fails with the slot's startup posted before its GPU wait" % case)
    if bad:
        raise SystemExit("FAIL:\n  " + "\n  ".join(bad))
    print("PASS: the recorder takes whole parts and submits them; what needs a part submitted waits for that, and the queue's "
          "lock neither runs ahead of the parts nor deadlocks with the recorder")


if __name__ == "__main__":
    main()
