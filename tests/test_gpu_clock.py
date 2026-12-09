"""Compile and run the GPU clock's rules and its thread's ticks (gpu/vk/gpu_clock.h choose, Adapt, Worker, no_worker, with a
made-up device; no game/GPU), and check the renderer's wiring to them: the device policy's Auto read, the device's render
node and power level read, the state asked through an amdgpu context of its own once the device is made, the rule's thread
started last, and the game's waits timed at the renderer's entries. The rules are built twice: with the system's
<drm/amdgpu_drm.h>, and with a copy of it that has no stable power states, as before Linux 5.18.

python -I -B tests/test_gpu_clock.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tomllib
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "g++"]

ROOT = Path(__file__).resolve().parents[1]


LITERAL = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'')   # (a string or character literal, escapes kept)


def strip_comments(text):
    """C or C++ source without its comments (// and /* */, each a space), its string and character literals as written"""
    out, i = [], 0
    while i < len(text):
        m = LITERAL.match(text, i) if text[i] in "\"'" else None
        if m:
            out.append(m.group())
            i = m.end()
        elif text.startswith("//", i):
            end = text.find("\n", i)
            while end > 0 and text[:end].rstrip(" \t\r\f\v").endswith("\\"):   # (a line splice, spaces after its backslash
                # as compilers take them: the comment goes on)
                end = text.find("\n", end + 1)
            out.append(" ")
            i = len(text) if end < 0 else end
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            out.append(" ")
            i = len(text) if end < 0 else end + 2
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def drop_logs(code):
    """Code (comments out: source) without its logf(...) statements, logf as a name with any spaces before its parenthesis
    (the parentheses matched, literals skipped)"""
    out, i = [], 0
    while True:
        found = re.compile(r"(?<![\w])logf\s*\(").search(code, i)
        if not found:
            return "".join(out) + code[i:]
        at = found.start()
        out.append(code[i:at])
        j, depth = found.end(), 1
        while depth:
            m = LITERAL.match(code, j) if code[j] in "\"'" else None
            if m:
                j = m.end()
                continue
            depth += (code[j] == "(") - (code[j] == ")")
            j += 1
        while code[j] in " \t\n":
            j += 1
        assert code[j] == ";", code[at:j + 1]
        i = j + 1


def source(path):
    """A source file as the checks read it: its code, without its comments"""
    return strip_comments((ROOT / path).read_text(encoding="utf-8"))


def squash(text):
    """Code with no spaces outside its literals (inside them, kept): a pin and the source compared so, a correct reformatting
    keeps the pin and a changed literal does not"""
    out, at = [], 0
    for m in LITERAL.finditer(text):
        out += ["".join(text[at:m.start()].split()), m.group()]
        at = m.end()
    return "".join(out) + "".join(text[at:].split())


def need(where, text, needles):
    """Each needle in text: as written, or as code (squash; a needle that is part of a literal is matched as written)"""
    for needle in needles:
        if needle not in text and squash(needle) not in squash(text):
            raise SystemExit(where + " no longer has: " + needle)


def body(text, marker):
    """The definition that marker begins in text (comments out: source), to its brace's match, braces in literals skipped;
    the marker found whatever the spaces between its characters (a brace on the next line)"""
    found = re.search(r"\s*".join(re.escape(c) for c in squash(marker)), text)
    if not found:
        raise SystemExit("not found: " + marker)
    start = found.start()
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        m = LITERAL.match(text, end) if text[end] in "\"'" else None
        if m:
            end = m.end()
            continue
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def in_order(where, text, *needles):
    """Each needle in text, each after the one before it"""
    need(where, text, needles)
    at, flat = 0, squash(text)
    for n in needles:
        at = flat.find(squash(n), at)
        if at < 0:
            raise SystemExit(where + ": not in this order: " + " < ".join(needles) + " (from: " + n + ")")
        at += len(squash(n))


def check_source():
    """The wiring only: what the rules decide, and what the rule's thread does with what the device answers, are run in
    tests/test_gpu_clock.cpp (gpu_clock.h choose, Adapt, start, Worker, no_worker, with a made-up device)"""
    main = source("gpu/vk/vk_main.cpp")
    create = body(main, "bool create_device() {")
    in_order("create_device", create, "vkCreateDevice(",
             "gpu_clock_device_created(has_extension(exts, VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME));")
    # (the Deck as auto_profile tells it: the one name test, gpu_clock.h's deck_variant, given both answers a Deck gives -
    # the machine's own model name read once, and the name the GPU reports - plus Steam's flag. The names themselves are
    # checked once, in gpu_clock.h and host/deck_identity.h below, so auto_profile cannot grow a second list that forgets one)
    profile = body(main, "void auto_profile() {")
    need("auto_profile", profile, ["gpu_clock::deck_variant(deck_identity(), p.deviceName)", 'getenv("SteamDeck")',
                                   "hw.integrated"])
    need("the model name read once, not per card", main, ["static const DeckIdentity id = deck_identity_read();"])
    rules = source("gpu/vk/gpu_clock.h")
    # (the two names, as the calls that read them: a comment quoting a Deck is not a Deck being detected, so the arm below
    # and the C++ arms are what prove it)
    need("gpu_clock.h", rules, ['if (name_says(p, "custom gpu 0405")) return kDeckLcd;', 'if (name_says(p, "custom gpu 0932")) return kDeckOled;',
                                "return !name_word(*at);",
                                "if (p != device_name && name_word(p[-1])) continue;",
                                "inline bool name_word(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }",
                                '#include "../../host/deck_identity.h"', "if (identity == DECK_ID_LCD) return kDeckLcd;",
                                "if (identity == DECK_ID_OLED) return kDeckOled;", "return deck_variant(device_name);"])
    ident = source("host/deck_identity.h")
    need("host/deck_identity.h", ident, ['deck_word_is(product, "Jupiter")', 'deck_word_is(product, "Galileo")',
                                         'deck_word_is(vendor, "Valve")',
                                         "if (!deck_vendor_is_valve()) return DECK_ID_UNKNOWN;",
                                         '"/sys/devices/virtual/dmi/id/product_name"',
                                         '"/sys/devices/virtual/dmi/id/sys_vendor"',
                                         '"/sys/devices/virtual/dmi/id/board_vendor"'])
    # (the model name matched whole, not as a substring: a desktop board sold as "Jupiter X300" is not a Deck, and the
    # maker written on the firmware has to say Valve, which is the pair Valve's own Deck updater asks)
    for gone in ('strstr(product, "Jupiter")', 'strstr(product, "Galileo")'):
        if gone in ident:
            raise SystemExit("host/deck_identity.h: the model name is matched as a substring again (%s), so a board whose "
                             "name only carries the word is read as a Deck" % gone)
    # (WaitSpan: one swap of the word, then the total written by one atomic add and nothing else, comments aside; a load and
    # a store in its place loses another thread's add, which tests/test_gpu_clock.cpp's threads find only where the
    # scheduler interleaves them)
    span = body(rules, "struct WaitSpan {")
    need("WaitSpan", span, ["} while (!word.compare_exchange_weak(old, next, std::memory_order_relaxed, std::memory_order_relaxed));",
                            "if (counted) total.fetch_add(counted, std::memory_order_relaxed);"])
    if squash(span).count("total") != 2 or "#" in span:   # (its declaration and its add; nothing hidden from the compiler)
        raise SystemExit("WaitSpan: its total is named other than in its declaration and its one atomic add")
    # (gpu_clock_timed, whole: the span's begin, the wait, its end, and nothing else; a count of each wait's own time beside
    # them, by any name, counts nested waits twice, which the timed checks find only where no thread pauses inside the outer
    # call)
    # (the waits' clock, whole: ns from the process's start; the rule's thread settles, spans and compares in ns, so a
    # clock in any other unit stretches or shrinks each of its times by as much)
    need("vk_gpu_clock.h", source("gpu/vk/vk_gpu_clock.h"), [
        "inline const std::chrono::steady_clock::time_point gpu_clock_origin = std::chrono::steady_clock::now();",
        "inline int64_t gpu_clock_now() { const auto since = std::chrono::steady_clock::now() - gpu_clock_origin;"
        " return (int64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(since).count(); }"])
    timed = body(source("gpu/vk/vk_gpu_clock.h"), "int gpu_clock_timed(uint64_t timeout_ns,")
    whole = """{ if (!timeout_ns || !gpu_clock_adapting.load(std::memory_order_relaxed)) return wait();
                  if (gpu_clock_waits.begin(gpu_clock_now()) < 0) return wait();
                  const int r = wait();
                  gpu_clock_waits.end(gpu_clock_now());
                  return r; }"""
    if squash(timed[timed.index("{"):]) != squash(whole):
        raise SystemExit("gpu_clock_timed: no longer the span's begin, the wait and its end alone: " + timed)

    clock = source("gpu/vk/vk_gpu_clock.cpp")
    need("vk_gpu_clock.cpp", clock, ["static_assert(sizeof(Ctx) == 16", "kOpAllocCtx = 1;", "kOpSetStablePstate = 6;",
                                     "_IOWR('d', 0x40 + 0x02, Ctx)", "O_RDWR | O_CLOEXEC", "std::atomic<bool> gpu_clock_adapting{false};"])
    # (the request's fields in the kernel's order, which tests/test_gpu_clock.cpp checks against <drm/amdgpu_drm.h>)
    if squash("struct CtxIn { uint32_t op, flags, ctx_id; int32_t priority; };") not in squash(clock):
        raise SystemExit("vk_gpu_clock.cpp: CtxIn is no longer op, flags, ctx_id, priority, the kernel's order")

    # (the start: gpu_clock::start, which tests/test_gpu_clock.cpp runs with a made-up device, given the device's facts, the
    # device policy's Auto among them, and DrmStart, the device as the system has it)
    created = body(clock, "void gpu_clock_device_created(bool drm) {")
    wiring = """void gpu_clock_device_created(bool drm) {
        const VkPhysicalDeviceProperties& p = dev.props;
        gpu_clock::Facts f;
        f.amd = p.vendorID == 0x1002;
        f.deck = gpu_clock::steam_deck(p.deviceName, getenv("SteamDeck"), p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
        f.auto_adapt = dev.policy.gpu_clock_adapt;
        f.env = setting_word(settings_start().gpu_clock, {nullptr, "0", "peak", "standard", "adaptive"});
        DrmStart io{drm};
        gpu_clock::start(io, f); }"""
    if squash(created) != squash(wiring):
        raise SystemExit("gpu_clock_device_created: no longer the device's facts handed to gpu_clock::start with DrmStart: " + created)
    # (DrmStart: the system's calls, which no test here can make, as written but for what they log: the render node from
    # VK_EXT_physical_device_drm and both paths made from it, the level's read, the node's file checked to be that node,
    # closed where it is not, amdgpu's context made and the state asked on it)
    calls = drop_logs(body(clock, "struct DrmStart {"))
    system = """struct DrmStart {
        bool drm;
        VkPhysicalDeviceDrmPropertiesEXT props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT};
        char path[kLevelPath] = "", node_path[kNodePath] = "";
        bool node() {
            if (drm) {
                VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
                p2.pNext = &props;
                vkGetPhysicalDeviceProperties2(dev.physical, &p2);
            }
            if (!props.hasRender) { return false; }
            snprintf(path, sizeof path, "/sys/dev/char/%lld:%lld/device/power_dpm_force_performance_level", (long long)props.renderMajor,
                     (long long)props.renderMinor);
            snprintf(node_path, sizeof node_path, "/dev/dri/renderD%lld", (long long)props.renderMinor);
            return true;
        }
        bool level(char* out, size_t n) const { return read_line(path, out, n); }
        static bool render_thread() { return replay_render_thread_on(); }
        static void own(const gpu_clock::Choice& c, const char* level) { }
        int open() const {
            const int fd = ::open(node_path, O_RDWR | O_CLOEXEC);
            struct stat st{};
            if (fd < 0 || fstat(fd, &st) != 0 || !S_ISCHR(st.st_mode) ||
                st.st_rdev != makedev((unsigned)props.renderMajor, (unsigned)props.renderMinor)) {
                if (fd >= 0) ::close(fd);
                return -1;
            }
            return fd;
        }
        bool context(int fd, uint32_t& id) const {
            Ctx a{};
            a.in.op = kOpAllocCtx;
            if (ioctl(fd, kIoctlAmdgpuCtx, &a) != 0) { return false; }
            id = a.out.alloc.ctx_id;
            return true;
        }
        static bool state(int fd, uint32_t id, unsigned pstate) {
            Ctx a{};
            a.in.op = kOpSetStablePstate, a.in.ctx_id = id, a.in.flags = pstate;
            if (ioctl(fd, kIoctlAmdgpuCtx, &a) != 0) { return false; }
            return true;
        }
        static void close(int fd) { ::close(fd); }
        void held(const gpu_clock::Choice& c, const char* level) const {
            char now[48] = "";
            read_line(path, now, sizeof now);
        }
        void adapt(int fd, uint32_t id, unsigned pstate) const { adapt_start(fd, id, path, pstate); }
    }"""
    if squash(calls) != squash(system):
        mine, theirs = squash(calls), squash(system)
        at = next((k for k, (x, y) in enumerate(zip(mine, theirs)) if x != y), min(len(mine), len(theirs)))
        raise SystemExit("DrmStart: no longer the system's calls as reviewed, from: " + mine[max(0, at - 60):at + 60])

    # (the rule's thread: gpu_clock::Worker ticked every half second until it ends, the waits timed from before it starts
    # until it ends; no thread: gpu_clock::no_worker, the waits no longer timed)
    # (whole, its logs out, as reviewed: the level's path handed to the thread's Io by value before the thread (an empty
    # one would read no level, ever); the file and the context left open for the thread (closed, the clock goes back to
    # the driver and the thread asks on nothing); no thread: gpu_clock::no_worker)
    adapt = drop_logs(body(clock, "void adapt_start("))
    whole_adapt = """void adapt_start(int fd, uint32_t id, const char* path, unsigned start) {
        gpu_clock_adapting.store(true, std::memory_order_relaxed);
        DrmIo io{fd, id, {}};
        snprintf(io.path.data(), io.path.size(), "%s", path);
        try {
            std::thread([io, start]() mutable {
                gpu_clock::Worker<DrmIo> w(io, start);
                do std::this_thread::sleep_for(std::chrono::milliseconds(500));
                while (w.tick());
                gpu_clock_adapting.store(false, std::memory_order_relaxed);
            }).detach();
        } catch (const std::exception& e) {
            gpu_clock_adapting.store(false, std::memory_order_relaxed);
            switch (gpu_clock::no_worker(io, start)) {
            case gpu_clock::NoWorker::peak: break;
            case gpu_clock::NoWorker::unread: break;
            case gpu_clock::NoWorker::theirs: break;
            case gpu_clock::NoWorker::refused: break;
            }
        }
    }"""
    if squash(adapt) != squash(whole_adapt):
        mine, theirs = squash(adapt), squash(whole_adapt)
        at = next((k for k, (x, y) in enumerate(zip(mine, theirs)) if x != y), min(len(mine), len(theirs)))
        raise SystemExit("adapt_start: no longer as reviewed, from: " + mine[max(0, at - 60):at + 60])
    io = body(clock, "struct DrmIo {")
    # (the paths' room, for any render node's numbers: a level's path cut short in the thread's copy reads no level, ever)
    need("vk_gpu_clock.cpp", clock, ["constexpr size_t kLevelPath = 96, kNodePath = 48;",
                                     'static_assert(kLevelPath >= sizeof "/sys/dev/char/4294967295:4294967295/device/'
                                     'power_dpm_force_performance_level" && kNodePath >= sizeof "/dev/dri/renderD4294967295",'])
    # (whole, its logs out, as reviewed: the thread's clock and the waits' total in ns, 64 bits; the level read from the
    # thread's own copy of its path; the state asked whole, on the file and context start left open, nothing before
    # the ioctl; its errno kept for the log)
    whole_io = """struct DrmIo {
        int fd;
        uint32_t id;
        std::array<char, kLevelPath> path;
        int err = 0;
        static int64_t now() { return gpu_clock_now(); }
        static int64_t waited() { return gpu_clock_waits.total.load(std::memory_order_relaxed); }
        bool level(char* out, size_t n) const { return read_line(path.data(), out, n); }
        bool set(unsigned state) {
            Ctx q{};
            q.in.op = kOpSetStablePstate, q.in.ctx_id = id, q.in.flags = state;
            if (ioctl(fd, kIoctlAmdgpuCtx, &q) == 0) return true;
            err = errno;
            return false;
        }
        static void unread(unsigned held) {}
        static void theirs(const char* level, unsigned held) {}
        void refused(unsigned want, unsigned held) const {}
        static void changed(unsigned want, const gpu_clock::Adapt& a, int changes) {
            if (want == gpu_clock::PEAK) else
        }
    }"""
    if squash(drop_logs(io)) != squash(whole_io):
        mine, theirs = squash(drop_logs(io)), squash(whole_io)
        at = next((k for k, (x, y) in enumerate(zip(mine, theirs)) if x != y), min(len(mine), len(theirs)))
        raise SystemExit("DrmIo: no longer as reviewed, from: " + mine[max(0, at - 60):at + 60])

    # (its documentation is the gpu_clock setting's help (system/renderer-settings, RX_VK_GPU_CLOCK's SETTING row in
    # gpu/vk/switches.def), which names the values that hold a clock, and its switch values map to them)
    toml = (ROOT / "game/mods/renderer-settings/mod.toml").read_text(encoding="utf-8")
    setting = next((b for b in toml.split("[[settings]]") if 'id = "gpu_clock"' in b), "")
    need("renderer-settings: the gpu_clock setting", setting,
         ['switch = "RX_VK_GPU_CLOCK"', 'options = ["Auto", "Off", "Peak", "Standard", "Adaptive"]',
          'switchValues = ["", "0", "peak", "standard", "adaptive"]', "Peak or Standard",
          "Adaptive: Standard, and Peak while the game waits for the GPU", "Peak throughout with the render thread",
          "Auto: Adaptive on the Steam Deck's APU"])
    # (and as the game reads it, not only as text: each option's switch value, Adaptive's "adaptive")
    parsed = next(s for s in tomllib.loads(toml)["settings"] if s["id"] == "gpu_clock")
    if (parsed.get("switch") != "RX_VK_GPU_CLOCK" or parsed.get("options") != ["Auto", "Off", "Peak", "Standard", "Adaptive"]
            or parsed.get("switchValues") != ["", "0", "peak", "standard", "adaptive"]):
        raise SystemExit("renderer-settings: gpu_clock's options and switch values, as parsed, are not Auto Off Peak Standard Adaptive")
    # (and nothing else that changes how a choice becomes its value, an offset or a default: the setting as reviewed)
    rest = {k: v for k, v in parsed.items() if k not in ("label", "help")}
    if rest != {"id": "gpu_clock", "switch": "RX_VK_GPU_CLOCK", "switchValues": ["", "0", "peak", "standard", "adaptive"],
                "type": "choice", "options": ["Auto", "Off", "Peak", "Standard", "Adaptive"], "store": "options", "restart": True,
                "presetExempt": True, "hidden": True, "abi": ["renderer"]}:
        raise SystemExit("renderer-settings: gpu_clock's keys are not the reviewed ones: " + repr(rest))
    if any(type(parsed[k]) is not bool for k in ("restart", "presetExempt", "hidden")):   # (1 == True in Python; not to the game)
        raise SystemExit("renderer-settings: gpu_clock's restart, presetExempt and hidden are booleans")
    rows = source("gpu/vk/switches.def")
    need("gpu/vk/switches.def", rows, ['SETTING(RX_VK_GPU_CLOCK, "system/renderer-settings:gpu_clock")'])

    # (the game's waits timed at the renderer's entries the host calls them through, each set once with no #if, on every
    # platform; the timing itself is vk_gpu_clock.h's, run in tests/test_gpu_clock.cpp)
    replay = source("gpu/vk/vk_replay.cpp")
    table = body(replay, "void fill_replay_table(MkwVkRenderer& t) {")
    if any(ln.lstrip().startswith("#") for ln in table.splitlines()):
        raise SystemExit("fill_replay_table: every entry set on every platform, no #if in it")
    lines = [squash(ln) for ln in table[table.index("{") + 1:].splitlines() if ln.strip()]
    for slot, fn in (("t.nvn_wait = ", "game_wait;"), ("t.nvn_skip_tail_wait = ", "game_skip_tail_wait;")):
        if squash(replay).count(squash(slot)) != 1 or squash(slot + fn) not in lines:
            raise SystemExit("fill_replay_table: " + slot + fn + " once, nothing else")
    # (and nothing before the two but entries set, a line each: no return or condition can skip them)
    upto = lines[:lines.index(squash("t.nvn_skip_tail_wait = game_skip_tail_wait;"))]
    if not all(re.fullmatch(r"t\.\w+=[\w:]+;", ln) for ln in upto):
        raise SystemExit("fill_replay_table: only entries set before t.nvn_wait and t.nvn_skip_tail_wait")
    for entry, inner in (("int game_wait(uint64_t f, uint64_t timeout_ns) {", "wait(f, timeout_ns)"),
                         ("int game_skip_tail_wait(uint64_t f, uint64_t timeout_ns) {", "skip_tail_wait(f, timeout_ns)")):
        if squash(body(replay, entry)) != squash(entry + " return gpu_clock_timed(timeout_ns, [&] { return " + inner + "; }); }"):
            raise SystemExit(entry + " is no longer its wait through gpu_clock_timed alone")


STABLE_PSTATE_DEFINE = re.compile(r"^#define\s+AMDGPU_CTX_(?:OP_(?:GET|SET)_STABLE_PSTATE|STABLE_PSTATE_\w+)\b.*$",
                                  re.MULTILINE)


def system_drm_dir(cxx):
    """The folder of the <drm/amdgpu_drm.h> the compiler finds, or None"""
    found = subprocess.run([cxx, "-std=c++20", "-x", "c++", "-M", "-"], input="#include <drm/amdgpu_drm.h>\n",
                           capture_output=True, text=True)
    if found.returncode:
        return None
    for path in found.stdout.replace("\\\n", " ").split():
        if path.endswith("/drm/amdgpu_drm.h"):
            return Path(path).parent
    return None


def old_header(drm_dir, into):
    """A copy of the system's drm headers without the stable power states, as an amdgpu_drm.h from before Linux 5.18
    (Ubuntu 22.04's linux-libc-dev 5.15) has them: the folder to put first on the include path"""
    old = into / "old-drm-headers"
    (old / "drm").mkdir(parents=True)
    for header in drm_dir.glob("*.h"):
        text = header.read_text(encoding="utf-8")
        if header.name == "amdgpu_drm.h":
            text = STABLE_PSTATE_DEFINE.sub("", text)
            if "STABLE_PSTATE_PEAK" in text or "OP_SET_STABLE_PSTATE" in text:
                raise SystemExit("test_gpu_clock.py: the stable power states were not taken out of the old header's copy")
        (old / "drm" / header.name).write_text(text, encoding="utf-8")
    return old


def build_and_run(cxx, exe, extra=()):
    subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", *extra,
                    str(ROOT / "tests/test_gpu_clock.cpp"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="gpu-clock-") as tmp:
        build_and_run(args.cxx, Path(tmp) / "gpu-clock")
        # (the same with an amdgpu_drm.h from before the stable power states: the check must still build there)
        drm_dir = system_drm_dir(args.cxx)
        if drm_dir is None:
            print("gpu clock: no <drm/amdgpu_drm.h> here, so no older one to make from it")
            return
        old = old_header(drm_dir, Path(tmp))
        build_and_run(args.cxx, Path(tmp) / "gpu-clock-old-header", ["-isystem", str(old)])


if __name__ == "__main__":
    main()
