"""macOS: Metal's shader cache in the folder RX_VK_METAL_CACHE_DIR names (host/posix/darwin_metal_cache.h), without a GPU,
Metal or game.

The host's own ask and check (host/posix/darwin_vulkan.c) and the real header are compiled against made-up Metal and
CoreFoundation calls, on any OS; the header and those functions are also compiled as C, as the host builds them. Checked:
- the folder is handed to MTLSetShaderCachePath with a CFString that is released, and the check says whether Metal took it;
- unset or empty: nothing is looked at, loaded, called or logged;
- a relative or too long path, a folder that does not exist, Metal or CoreFoundation not loading, each missing symbol, and a
  folder Metal had already chosen are each logged as NOT applied;
- the source: main() asks after longshot_env.txt and the driver's choice and before SDL's display or any thread (Metal fixes
  its folder on first use, and with a window that came before the renderer: start #35), on macOS only; the renderer no
  longer asks, and has the host check after create_device through MkwVkHost.metal_cache_check, which
  host/rx_backend.c wires; docs/dev/reference/switches.md has the switch's row.

    python -I -B tests/test_metal_cache_dir.py --cxx clang++ [--source <tree>]

--source <tree> runs it on another checkout: on one from before the host asked (79e2e006) it fails.
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]
ASK = "hos_darwin_metal_cache_ask();"
CHECK = "host->metal_cache_check();"
SLOT = "void (*metal_cache_check)(void);"
HOST_START = "static DarwinMetalCacheAsked metal_cache_asked;"


def block(text, marker, last=False):
    start = text.rindex(marker) if last else text.index(marker)
    at = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[at] == "{") - (text[at] == "}")
        at += 1
    return text[start:at]


def select(text, apple, windows=False):
    """Keeps one side of each `#if defined(__APPLE__)` and `#ifdef _WIN32` / `#ifndef _WIN32`; every other directive stays."""
    out, stack, active = [], [], True
    for line in text.splitlines(keepends=True):
        directive = line.strip().split("//", 1)[0].split("/*", 1)[0].strip()
        if re.match(r"#\s*(if|ifdef|ifndef)\b", directive):
            value = {"#if defined(__APPLE__)": apple, "#ifdef _WIN32": windows, "#ifndef _WIN32": not windows}.get(directive)
            stack.append((active, value))
            if value is None:
                if active:
                    out.append(line)
            else:
                active = active and value
        elif directive == "#else" and stack:
            outer, value = stack[-1]
            if value is None:
                if active:
                    out.append(line)
            else:
                active = outer and not value
        elif directive == "#endif" and stack:
            outer, value = stack.pop()
            if value is None and active:
                out.append(line)
            active = outer
        elif active:
            out.append(line)
    if stack:
        raise SystemExit("FAIL: unbalanced platform guards")
    return "".join(out)


def host_code(root):
    """The host's ask and check, as host/posix/darwin_vulkan.c has them"""
    text = (root / "host/posix/darwin_vulkan.c").read_text(encoding="utf-8")
    start = text.index(HOST_START)
    end = text.index("void hos_darwin_metal_cache_check(void) {")
    return text[start:end] + block(text[end:], "void hos_darwin_metal_cache_check(void) {") + "\n"


def check_source(root):
    failures = []
    if not (root / "host/posix/darwin_metal_cache.h").is_file():
        return ["host/posix/darwin_metal_cache.h is missing"]
    vulkan = (root / "host/posix/darwin_vulkan.c").read_text(encoding="utf-8")
    if '#include "darwin_metal_cache.h"' not in vulkan or HOST_START not in vulkan:
        failures.append("host/posix/darwin_vulkan.c does not keep what it asked (darwin_metal_cache.h)")
    host = (root / "host/hos_main.c").read_text(encoding="utf-8")
    main = block(host, "int main(int argc, char **argv)", last=True)   # (the POSIX one: Windows' comes first)
    apple = select(main, True)
    if ASK not in apple:
        failures.append("main() does not call on macOS: " + ASK)
    else:
        at = apple.index(ASK)
        # (main reads no longshot_env.txt of its own any more: the builder gives its lines in the environment)
        if not apple.index("hos_darwin_vulkan_choose_driver();") < at:
            failures.append("main() asks Metal before the driver's choice")
        for later in ("hos_display_init()", "CreateThread(", "hos_display_loop()"):
            if later in apple and apple.index(later) < at:
                failures.append("main() asks Metal after " + later + ": SDL's window or another thread may have used Metal")
    if any("metal_cache" in select(main, False, windows) for windows in (False, True)):
        failures.append("main()'s Windows or Linux text mentions metal_cache: it must be macOS only")
    vk = (root / "gpu/vk/vk_main.cpp").read_text(encoding="utf-8")
    if "metal_cache.h" in vk or "metal_cache::" in vk or "metal_cache_asked" in vk:
        failures.append("vk_main.cpp still asks Metal itself: the host asks, before SDL's window")
    if (root / "gpu/vk/metal_cache.h").exists():
        failures.append("gpu/vk/metal_cache.h is still there: the host's header is host/posix/darwin_metal_cache.h")
    init = block(vk, "static const MkwVkRenderer* init_body(const MkwVkHost* h) {")   # (main moved mkwvk_init's work here)
    init_apple = select(init, True)
    if CHECK not in init_apple:
        failures.append("init_body does not call on macOS: " + CHECK)
    elif not init_apple.index("if (!create_device())") < init_apple.index(CHECK):
        failures.append("init_body checks Metal's folder before the device is made")
    if "metal_cache" in select(init, False):
        failures.append("init_body's non-macOS text mentions metal_cache")
    api = (root / "gpu/vk/vk_api.h").read_text(encoding="utf-8")
    interface = block(re.sub(r"/\*.*?\*/", "", api, flags=re.S), "typedef struct MkwVkHost {")
    if SLOT not in select(interface, True) or any(SLOT in select(interface, False, windows) for windows in (False, True)):
        failures.append("vk_api.h has no macOS-only MkwVkHost slot: " + SLOT)
    # Builder hashes this header, including the slot, and supplies the same version to the host and renderer.
    if not re.search(r"(?m)^#ifndef MKWVK_API_VERSION\n#define MKWVK_API_VERSION 0u\n#endif\b", api):
        failures.append("vk_api.h does not let Builder provide the computed MKWVK_API_VERSION")
    init_code = re.sub(r"/\*.*?\*/|//[^\n]*", "", init_apple, flags=re.S)
    before_host = init_code.split("host_storage = *h;", 1)[0].split(CHECK, 1)[0]
    mismatch = "if (h->version != MKWVK_API_VERSION) {"
    if mismatch not in before_host or not re.search(r"\breturn nullptr;\s*\}$", block(before_host, mismatch)):
        failures.append("init_body does not reject a mismatched host version before using the host interface")
    backend = (root / "host/rx_backend.c").read_text(encoding="utf-8")
    table = block(backend, "static const MkwVkHost vk_host =")
    if ".version = MKWVK_API_VERSION," not in table:
        failures.append("host/rx_backend.c does not advertise the computed MKWVK_API_VERSION")
    if "hos_darwin_metal_cache_check" not in select(table, True) or "metal_cache" in select(table, False):
        failures.append("host/rx_backend.c does not give the renderer hos_darwin_metal_cache_check on macOS only")
    docs = (root / "docs/dev/reference/switches.md").read_text(encoding="utf-8")
    row = re.search(r"^\| `RX_VK_METAL_CACHE_DIR=<folder>` \| macOS only.*$", docs, re.M)
    if not row:
        failures.append("docs/dev/reference/switches.md has no RX_VK_METAL_CACHE_DIR row")
    elif "before SDL is loaded and makes the window" not in row.group(0):
        failures.append("the docs row does not say the folder is asked for before SDL makes the window")
    return failures


FIXTURE = r'''
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "darwin_metal_cache.h"

static int failures;
static void expect(bool ok, const char* why) { if (!ok) { std::printf("FAIL: %s\n", why); failures++; } }

// ---- the made-up process ----
static std::vector<std::string> events, logs;
static std::map<std::string, std::string> env;
static std::set<std::string> dirs, missing;
static bool metal_loads = true, cf_loads = true, metal_locked = false;
static std::string metal_folder;   // (what Metal uses; empty: none)
static int strings_made, strings_released;
struct FakeString { std::string text; };
static FakeString metal_string;

static void fake_set(const void* s) {
    const std::string text = static_cast<const FakeString*>(s)->text;
    events.push_back("set:" + text);
    if (!metal_locked) metal_folder = text;   // (Metal ignores a call once it has chosen its folder)
}
static const void* fake_get() {
    events.emplace_back("get");
    if (metal_folder.empty()) return nullptr;
    metal_string.text = metal_folder;
    return &metal_string;
}
static const void* fake_make(const void* allocator, const char* path) {
    events.emplace_back("make");
    expect(allocator == nullptr, "the string is made with the default allocator");
    strings_made++;
    return new FakeString{path};
}
static unsigned char fake_text(const void* s, char* buffer, long size, uint32_t encoding) {
    const std::string& text = static_cast<const FakeString*>(s)->text;
    if (encoding != 0x08000100u || (long)text.size() + 1 > size) return 0;
    std::memcpy(buffer, text.c_str(), text.size() + 1);
    return 1;
}
static void fake_release(const void* s) {
    events.emplace_back("release");
    strings_released++;
    delete static_cast<const FakeString*>(s);
}
static int metal_token, cf_token;
static const char* fake_env(const char* name) {
    auto it = env.find(name);
    return it == env.end() ? nullptr : it->second.c_str();
}
static int fake_is_dir(const char* path) { events.push_back(std::string("is_dir:") + path); return dirs.count(path) != 0; }
static void* fake_open(const char* path) {
    events.push_back(std::string("open:") + path);
    if (!std::strcmp(path, DARWIN_METAL_CACHE_METAL)) return metal_loads ? &metal_token : nullptr;
    if (!std::strcmp(path, DARWIN_METAL_CACHE_CF)) return cf_loads ? &cf_token : nullptr;
    return nullptr;
}
static void* fake_symbol(void* library, const char* name) {
    events.push_back(std::string("symbol:") + name);
    if (missing.count(name)) return nullptr;
    struct S { const char* name; void* library; void* fn; };
    const S known[] = {{"MTLSetShaderCachePath", &metal_token, (void*)fake_set}, {"MTLGetShaderCachePath", &metal_token, (void*)fake_get},
                       {"CFStringCreateWithFileSystemRepresentation", &cf_token, (void*)fake_make},
                       {"CFStringGetCString", &cf_token, (void*)fake_text}, {"CFRelease", &cf_token, (void*)fake_release}};
    for (const S& s : known)
        if (!std::strcmp(s.name, name)) return s.library == library ? s.fn : nullptr;
    return nullptr;
}
static DarwinMetalCacheCalls fake_calls() { return DarwinMetalCacheCalls{fake_env, fake_is_dir, fake_open, fake_symbol}; }
static void hos_log(const char* fmt, ...) {
    char b[4096]; va_list a; va_start(a, fmt); std::vsnprintf(b, sizeof b, fmt, a); va_end(a); logs.emplace_back(b);
}

// ---- the host's own code (host/posix/darwin_vulkan.c) ----
@@HOST@@

// ---- the cases ----
static const std::string kDir = "/runs/r1/cache/metal";
static void reset() {
    events.clear(), logs.clear(), env.clear(), dirs.clear(), missing.clear();
    metal_loads = cf_loads = true, metal_locked = false, metal_folder.clear();
    strings_made = strings_released = 0;
    std::memset(&metal_cache_asked, 0, sizeof metal_cache_asked);
}
static long at(const std::string& event) {
    auto it = std::find(events.begin(), events.end(), event);
    return it == events.end() ? -1 : (long)(it - events.begin());
}
static bool any(const char* prefix) {
    return std::any_of(events.begin(), events.end(), [&](const std::string& e) { return e.rfind(prefix, 0) == 0; });
}
static bool logged(const std::string& text) { return std::find(logs.begin(), logs.end(), text) != logs.end(); }
static const std::string kNot = "vk: RX_VK_METAL_CACHE_DIR NOT applied: ";
static const std::string kStays = "; Metal's shader cache stays where Metal puts it";

static void untouched(const char* what) {   // (as without the switch: nothing of Metal's touched)
    char why[256];
    std::snprintf(why, sizeof why, "%s: MTLSetShaderCachePath is not called", what);
    expect(!any("set:"), why);
    std::snprintf(why, sizeof why, "%s: every string made is released", what);
    expect(strings_made == strings_released, why);
    std::snprintf(why, sizeof why, "%s: the check after the device does nothing", what);
    const size_t before = logs.size();
    hos_darwin_metal_cache_check();
    expect(logs.size() == before && !any("get"), why);
}

static void refused(const char* what, const std::string& reason) {
    char why[256];
    std::snprintf(why, sizeof why, "%s: logged as NOT applied, once", what);
    const bool ok = logs.size() == 1 && logs[0] == kNot + reason + kStays;
    if (!ok) for (const std::string& l : logs) std::printf("  log: %s\n", l.c_str());
    expect(ok, why);
}

int main() {
    // unset, then empty: nothing at all
    for (const char* value : {static_cast<const char*>(nullptr), ""}) {
        reset();
        if (value) env["RX_VK_METAL_CACHE_DIR"] = value;
        hos_darwin_metal_cache_ask();
        expect(events.empty() && logs.empty(),
               value ? "empty: nothing is looked at, loaded or logged" : "unset: nothing is looked at, loaded or logged");
        untouched(value ? "empty" : "unset");
    }

    // set, an existing folder, Metal takes it
    reset();
    env["RX_VK_METAL_CACHE_DIR"] = kDir;
    dirs.insert(kDir);
    hos_darwin_metal_cache_ask();
    expect(at("set:" + kDir) >= 0, "set: MTLSetShaderCachePath gets the folder");
    expect(at("open:" + std::string(DARWIN_METAL_CACHE_METAL)) >= 0 && at("open:" + std::string(DARWIN_METAL_CACHE_METAL)) < at("set:" + kDir),
           "set: Metal is opened before the call");
    expect(at("make") < at("set:" + kDir) && at("set:" + kDir) < at("release"), "set: the CFString is made, handed over, released");
    expect(strings_made == 1 && strings_released == 1, "set: one string, released");
    expect(!any("get"), "set: the ask does not read Metal's folder (MTLGetShaderCachePath keeps its first answer)");
    expect(logs.size() == 1 && logs[0] == "vk: Metal shader cache: asked for " + kDir +
                                              " (RX_VK_METAL_CACHE_DIR, before the Vulkan library is loaded)",
           "set: the ask is logged");
    logs.clear();
    hos_darwin_metal_cache_check();
    expect(logs.size() == 1 && logged("vk: Metal shader cache: " + kDir + " (MTLGetShaderCachePath, as RX_VK_METAL_CACHE_DIR asked)"),
           "set: the check logs the folder in use");
    expect(strings_released == 1, "set: Metal's own string is not released");

    // refused before Metal is touched
    struct Before { const char* what; std::string value; bool exists; std::string reason; };
    const std::string long_dir = "/" + std::string(1023, 'd');
    const Before before[] = {
        {"relative", "cache/metal", true, "cache/metal is not an absolute path of at most 1023 bytes"},
        {"too long", long_dir, true, long_dir + " is not an absolute path of at most 1023 bytes"},
        {"no folder", kDir, false, kDir + " is not an existing folder (whoever sets the switch makes it)"},
    };
    for (const Before& b : before) {
        reset();
        env["RX_VK_METAL_CACHE_DIR"] = b.value;
        if (b.exists) dirs.insert(b.value);
        hos_darwin_metal_cache_ask();
        refused(b.what, b.reason);
        expect(!any("open:") && !any("symbol:"), "refused before Metal: nothing is loaded");
        untouched(b.what);
    }
    reset();   // (1023 bytes is Metal's limit, and allowed; the check compares all of it)
    const std::string longest = "/" + std::string(1022, 'd');
    env["RX_VK_METAL_CACHE_DIR"] = longest;
    dirs.insert(longest);
    hos_darwin_metal_cache_ask();
    expect(at("set:" + longest) >= 0, "1023 bytes: asked");
    logs.clear();
    hos_darwin_metal_cache_check();
    expect(logs.size() == 1 && logged("vk: Metal shader cache: " + longest + " (MTLGetShaderCachePath, as RX_VK_METAL_CACHE_DIR asked)"),
           "1023 bytes: the check finds Metal took it");

    // Metal or CoreFoundation not loading, a symbol missing
    struct Lib { const char* what; bool metal, cf; const char* gone; std::string reason; };
    const Lib libs[] = {
        {"Metal does not load", false, true, nullptr, kDir + " cannot load Metal"},
        {"CoreFoundation does not load", true, false, nullptr, kDir + " cannot load CoreFoundation"},
        {"no MTLSetShaderCachePath", true, true, "MTLSetShaderCachePath", kDir + " this macOS's Metal has no MTLSetShaderCachePath or MTLGetShaderCachePath"},
        {"no MTLGetShaderCachePath", true, true, "MTLGetShaderCachePath", kDir + " this macOS's Metal has no MTLSetShaderCachePath or MTLGetShaderCachePath"},
        {"no CFStringCreateWithFileSystemRepresentation", true, true, "CFStringCreateWithFileSystemRepresentation", kDir + " this macOS's CoreFoundation lacks a string call"},
        {"no CFStringGetCString", true, true, "CFStringGetCString", kDir + " this macOS's CoreFoundation lacks a string call"},
        {"no CFRelease", true, true, "CFRelease", kDir + " this macOS's CoreFoundation lacks a string call"},
    };
    for (const Lib& l : libs) {
        reset();
        env["RX_VK_METAL_CACHE_DIR"] = kDir;
        dirs.insert(kDir);
        metal_loads = l.metal, cf_loads = l.cf;
        if (l.gone) missing.insert(l.gone);
        hos_darwin_metal_cache_ask();
        refused(l.what, l.reason);
        untouched(l.what);
    }

    // Metal had chosen its folder already (start #35: SDL's window first): the call is ignored, and the check says so
    for (const char* chosen : {"/var/folders/xx/yy/C//com.apple.metal", ""}) {
        reset();
        env["RX_VK_METAL_CACHE_DIR"] = kDir;
        dirs.insert(kDir);
        metal_locked = true, metal_folder = chosen;
        hos_darwin_metal_cache_ask();
        expect(at("set:" + kDir) >= 0, "already chosen: still asked");
        logs.clear();
        hos_darwin_metal_cache_check();
        const std::string used = *chosen ? chosen : "(none)";
        const std::string want = kNot + "Metal's shader cache is " + used + ", not " + kDir +
                                 " (Metal chose its folder before the switch was applied): this start compiles without it";
        if (!(logs.size() == 1 && logs[0] == want)) for (const std::string& l : logs) std::printf("  log: %s\n", l.c_str());
        expect(logs.size() == 1 && logs[0] == want, "already chosen: logged as NOT applied with the folder Metal uses");
        expect(strings_made == strings_released, "already chosen: every string made is released");
    }

    if (!failures) std::puts("PASS: RX_VK_METAL_CACHE_DIR: asked by the host, checked after the device; unset, refused, missing and "
                             "mismatched cases each leave the start as without it");
    return failures != 0;
}
'''

C_FIXTURE = r'''
#include <stdarg.h>
#include <string.h>
void hos_log(const char *format, ...);
#include "darwin_metal_cache.h"
@@SYSTEM@@
@@HOST@@
'''

C_SYSTEM = r'''
static const char *no_env(const char *name) { (void)name; return NULL; }
static DarwinMetalCacheCalls fake_calls(void) {
    DarwinMetalCacheCalls c;
    memset(&c, 0, sizeof c);
    c.env = no_env;
    return c;
}
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, default=ROOT)
    ap.add_argument("--cxx", default="clang++")
    args = ap.parse_args()
    root = args.source.resolve()
    failures = check_source(root)
    if failures:
        raise SystemExit("FAIL:\n  " + "\n  ".join(failures))
    host = host_code(root)
    fake_host = host.replace("darwin_metal_cache_system()", "fake_calls()")
    with tempfile.TemporaryDirectory(prefix="metal-cache-dir-") as folder:
        tmp = Path(folder)
        target = ["-mmacosx-version-min=14.4"] if sys.platform == "darwin" else []
        # (as C, the way the host builds it; on macOS with the real Metal and CoreFoundation lookups)
        c_src = tmp / "host.c"
        apple = sys.platform == "darwin"
        c_src.write_text(C_FIXTURE.replace("@@SYSTEM@@", "" if apple else C_SYSTEM)
                         .replace("@@HOST@@", host if apple else fake_host), encoding="utf-8")
        command = [args.cxx, "-x", "c", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsyntax-only",
                   "-I" + str(root / "host/posix"), str(c_src)] + target
        r = subprocess.run(command, capture_output=True, text=True, timeout=120)
        if r.returncode:
            print(r.stdout + r.stderr)
            raise SystemExit("FAIL: the header and the host's ask and check do not compile as C")
        src, exe = tmp / "fixture.cpp", tmp / "fixture"
        src.write_text(FIXTURE.replace("@@HOST@@", fake_host), encoding="utf-8")
        command = [args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                   "-Wno-missing-field-initializers", "-I" + str(root / "host/posix"), str(src), "-o", str(exe)] + target
        r = subprocess.run(command, capture_output=True, text=True, timeout=300)
        if r.returncode:
            print(r.stdout + r.stderr)
            raise SystemExit("FAIL: the fixture did not build")
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        print(r.stdout, end="")
        if r.returncode:
            raise SystemExit("FAIL: the fixture reported failures")
    print("ok: source: asked in main() after the driver's choice, before SDL's display and any thread, "
          "macOS only; checked through MkwVkHost.metal_cache_check after create_device; the docs row")


if __name__ == "__main__":
    main()
