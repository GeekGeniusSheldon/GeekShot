"""Compile and run the GPU clock's rules and its thread's ticks (gpu/vk/gpu_clock.h choose, Adapt, Worker, no_worker, with a
made-up device; no game/GPU), and check the renderer's wiring to them: the device policy's Auto read, the device's render
node and power level read, the state asked through an amdgpu context of its own once the device is made, the rule's thread
started last, and the game's waits timed at the renderer's entries. The rules are built twice: with the system's
<drm/amdgpu_drm.h>, and with a copy of it that has no stable power states, as before Linux 5.18.

python -I -B tests/test_gpu_clock.py [--cxx g++]
"""
import argparse
import os
import re
import shlex
import shutil
import subprocess
import sys
import tomllib
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx_command}"]   # (CXX as configured, a launcher too)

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


def flat(text):
    """Code as squash gives it, a block of one statement read as that statement (`{return false;}` as `return false;`)"""
    code, done = squash(text), None
    while code != done:
        done, code = code, re.sub(r"\{((?:[^{};\"']|" + LITERAL.pattern + r")*;)\}", r"\1", code)
    return code


def token_find(code, needle, start=0):
    """Where needle is in code from start, as a whole token where it begins or ends with a word's character (`!= 0` is not
    in `!= 0x1`); -1 when it is not"""
    pattern = (r"(?<!\w)" if needle[:1].isalnum() or needle[:1] == "_" else "") + re.escape(needle) + \
        (r"(?!\w)" if needle[-1:].isalnum() or needle[-1:] == "_" else "")
    m = re.compile(pattern).search(code, start)
    return m.start() if m else -1


def need(where, text, needles):
    """Each needle in text, a whole token at its ends: as written, or as code (flat; a needle that is part of a literal is
    matched as written)"""
    for needle in needles:
        if token_find(text, needle) < 0 and token_find(flat(text), flat(needle)) < 0:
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
    at, code = 0, flat(text)
    for n in needles:
        at = token_find(code, flat(n), at)
        if at < 0:
            raise SystemExit(where + ": not in this order: " + " < ".join(needles) + " (from: " + n + ")")
        at += len(flat(n))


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

    # (vk_gpu_clock.cpp, the units that talk to the system: their behaviour is tests/test_gpu_clock_device.cpp's, which builds
    # the file itself against a made-up device and system and checks every call each unit makes, in each case, with its
    # arguments: the request's number and layout, the files opened and closed, each answer heeded, the paths whole for any
    # render node, the rule's thread asking on the start's file and context. Here only that it is still the file that test
    # builds, gpu_clock_adapting the flag the renderer reads)
    clock = source("gpu/vk/vk_gpu_clock.cpp")
    need("vk_gpu_clock.cpp", clock, ['#include "vk_internal.h"', "std::atomic<bool> gpu_clock_adapting{false};",
                                     "void gpu_clock_device_created(bool drm) {"])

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
    if not 0 < len(parsed.get("help", "").encode("utf-8")) <= 1024:   # (the manifest's HELP_MAX: the game's build refuses more)
        raise SystemExit("renderer-settings: gpu_clock's help is 1 to 1,024 bytes (game/crates/api HELP_MAX)")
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
    found = subprocess.run([*cxx, "-std=c++20", "-x", "c++", "-M", "-"], input="#include <drm/amdgpu_drm.h>\n",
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
    subprocess.run([*cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", *extra,
                    str(ROOT / "tests/test_gpu_clock.cpp"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


# (the system's calls tests/test_gpu_clock_device.cpp records: each reference to one goes to its __wrap_)
WRAPPED = ("open", "fstat", "ioctl", "close", "fopen", "fgets", "fclose", "openat", "open64", "creat", "read", "write",
           "pread", "pwrite", "dup", "dup2", "dup3", "fcntl", "syscall", "fopen64", "fdopen", "freopen", "fread", "fgetc",
           "getc", "getline", "fstatat", "stat", "lstat", "access", "faccessat", "euidaccess", "eaccess", "statx", "readlink",
           "readlinkat", "opendir", "realpath", "lseek", "lseek64", "fsync", "fdatasync", "ftruncate", "readv", "writev",
           "flock", "stat64", "lstat64", "fstat64", "fstatat64", "__xstat", "__xstat64", "__lxstat", "__lxstat64",
           "__fxstat", "__fxstat64", "__fxstatat", "__fxstatat64", "clock_nanosleep", "usleep", "sleep", "pthread_create",
           "clock_gettime", "nanosleep")


def device_tree(tmp):
    """gpu/vk/vk_gpu_clock.cpp as it is, beside tests/gpu_clock_device's made-up renderer headers (so that its includes
    find them): its folder"""
    vk = tmp / "device" / "gpu" / "vk"   # (as in the tree, so gpu_clock.h's "../../host/deck_identity.h" is found)
    (vk / "settings").mkdir(parents=True)
    (tmp / "device" / "host").mkdir()
    for name in ("vk_gpu_clock.cpp", "vk_gpu_clock.h", "gpu_clock.h", "setting_text.h"):
        (vk / name).write_bytes((ROOT / "gpu/vk" / name).read_bytes())
    (tmp / "device" / "host" / "deck_identity.h").write_bytes((ROOT / "host/deck_identity.h").read_bytes())
    for name in ("vk_internal.h", "settings/settings.h"):
        (vk / name).write_bytes((ROOT / "tests/gpu_clock_device" / name).read_bytes())
    return vk


def device_run(cxx, tmp):
    """Build and run tests/test_gpu_clock_device.cpp: the device tree's vk_gpu_clock.cpp, its calls to the system linked
    to the test's recorder"""
    vk = device_tree(tmp)
    exe = tmp / "gpu-clock-device"
    # (warnings shown, not refused: the renderer's source is built here as its behaviour is checked, not under flags stricter
    # than its own build's)
    # (libstdc++ linked into the test: std::thread calls pthread_create from inside it, which --wrap reaches only there;
    # the test checks that it does)
    subprocess.run([*cxx, "-std=c++20", "-Wall", "-O0", "-U_FORTIFY_SOURCE", "-pthread", "-static-libstdc++", "-static-libgcc",
                    "-I", str(vk),
                    str(ROOT / "tests/test_gpu_clock_device.cpp"), "-o", str(exe),
                    "-Wl," + ",".join("--wrap=" + w for w in WRAPPED)], check=True)
    subprocess.run([str(exe)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX") or "g++")   # (run_all gives its own: RUN_ALL_ARGS)
    args = parser.parse_args()
    # (a command, as CXX may be: "ccache clang++"; a path to one compiler, spaces and backslashes kept, is taken whole)
    args.cxx = [args.cxx] if Path(args.cxx).exists() or shutil.which(args.cxx) else shlex.split(args.cxx, posix=os.name != "nt")
    check_source()
    with tempfile.TemporaryDirectory(prefix="gpu-clock-") as tmp:
        build_and_run(args.cxx, Path(tmp) / "gpu-clock")
        if sys.platform.startswith("linux"):   # (the device code is Linux's alone: vk_gpu_clock.cpp's #ifdef __linux__)
            device_run(args.cxx, Path(tmp))
        else:
            print("gpu clock: the device code's run is Linux's alone (vk_gpu_clock.cpp); not run here")
        # (the same with an amdgpu_drm.h from before the stable power states: the check must still build there)
        drm_dir = system_drm_dir(args.cxx)
        if drm_dir is None:
            print("gpu clock: no <drm/amdgpu_drm.h> here, so no older one to make from it")
            return
        old = old_header(drm_dir, Path(tmp))
        build_and_run(args.cxx, Path(tmp) / "gpu-clock-old-header", ["-isystem", str(old)])
        if sys.platform.startswith("linux"):   # (the renderer's own file too, its device code with that header first)
            subprocess.run([*args.cxx, "-std=c++20", "-fsyntax-only", "-isystem", str(old), "-I", str(device_tree(Path(tmp) / "old")),
                            str(Path(tmp) / "old" / "device" / "gpu" / "vk" / "vk_gpu_clock.cpp")], check=True)


if __name__ == "__main__":
    main()
