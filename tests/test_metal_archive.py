"""macOS: MoltenVK's pipelines kept in Metal binary archives in the folder RX_VK_METAL_ARCHIVE_DIR names
(gpu/vk/metal_archive.h), without a GPU, Metal or game.

The real metal_archive.h runs against made-up Metal calls, a made-up folder and a made-up renderer (giant compiles in flight,
the game in play), on any OS. Checked:
- off (empty, 0, off, false, no; unset without HOME): nothing is looked at, replaced or logged; a relative or too long path, a missing folder, a nameless machine,
  a folder that cannot be made and calls that cannot be replaced are each logged once as NOT applied, with nothing kept;
- a first start adds every pipeline to a run archive (one compile each), hands it to MoltenVK's handler exactly once and saves
  the archive at the close; the next start finds every one in the saved archive and compiles none;
- each failure (no add, not found after the add, no run archive) still ends in exactly one call of the handler, through
  MoltenVK's own call with the descriptor as MoltenVK made it; the add path is given up after 4 failures with none added; a
  descriptor with archives of its own, a call that asked to fail on a miss, and every call after the close go to MoltenVK's
  call unchanged;
- run #21's defects (reports/2026-11-14-device-lost-21.md), each failing on the hook as it was:
  1. one save a run archive: it takes pipelines until estimated at 64 MiB (each kind's bytes a pipeline as this start's saves
     measured them, 64 KiB before), is saved once and let go; a pipeline added later goes to another archive and rewrites
     none; at most 16 take pipelines at once and those not saved yet hold an estimated 1 GiB at most, past which a pipeline is
     compiled without them;
  2. a failed save is logged with Metal's reason every time, tried once more 5 s later, and let go after the second failure;
     render pipelines without a fragment function have archives of their own, and once one of those is let go for Metal's
     "stage in pipeline no." they are compiled without the archives;
  3. Metal's gpuarchiver-* staging folder of each run archive (getArchiveIDWithError:) is removed after its save, the new one
     of a second try too; nothing outside Metal's archiver folder is removed, and one Metal does not name is left and logged;
  4. saves only on the saver (never on a compile's thread before the close), one at a time; it waits while a giant compiles or
     the game is in play unless 512 MiB or more wait; from the game's first frame pipelines are only looked up;
  5. the close line gives the time spent adding, making, looking up and saving;
- a leftover .tmp is removed, an unreadable archive is skipped and logged; two adds at once use two run archives; one still
  compiling at the close is saved when it ends; the saver's own thread saves what is due; every object made is released.
On macOS the same header's Objective-C binding is also run against made-up classes registered with libobjc (no Metal): the
two calls replaced on a device class that has them itself and on one that inherits them, MoltenVK's completion blocks called
through the blocks ABI, NSURL and NSArray made as CoreFoundation types, the original method reached for the fallback, a job at
its requester's QoS class, and the staging folder an archive names removed after its save by the saver's thread.
The source: the header is included and both calls are made on macOS only, begin() after create_device and the Metal cache
check with the renderer's gate (the compile board's giants, the game's presents), close() in mkwvk_close_asked after the
pipeline cache's save, and docs/dev/reference/switches.md has the switch's row.

    python -I -B tests/test_metal_archive.py --cxx clang++ [--source <tree>]

--source <tree> runs it on another checkout: on one from before the switch, or before these fixes, it fails.
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]
BEGIN = "metal_archive::begin(vkx::metal_archives, mkwvk::logf, vkx::metal_archive_gate);"
GATE = ("static const metal_archive::Gate metal_archive_gate{\n    [] { return mkwvk::compile_board().giants(); },\n"
        "    [] { return __atomic_load_n(&mkwvk::presents_now, __ATOMIC_RELAXED) > 0; }};")
CLOSE = "vkx::metal_archives.close();"
CACHE_CHECK = "host->metal_cache_check();"


def block(text, marker):
    start = text.index(marker)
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


def check_source(root):
    failures = []
    if not (root / "gpu/vk/metal_archive.h").is_file():
        return ["gpu/vk/metal_archive.h is missing"]
    main = (root / "gpu/vk/vk_main.cpp").read_text(encoding="utf-8")
    apple = select(main, True)
    if '#include "metal_archive.h"' not in apple:
        failures.append("vk_main.cpp does not include metal_archive.h on macOS")
    if any("metal_archive" in select(main, False, windows) for windows in (False, True)):
        failures.append("the Windows or Linux text of vk_main.cpp mentions metal_archive: it must be macOS only")
    if GATE not in apple:
        failures.append("vk_main.cpp has no archive gate of the compile board's giant compiles and the game's presents")
    init = select(block(main, "static const MkwVkRenderer* init_body(const MkwVkHost* h) {"), True)   # (main moved mkwvk_init's work here)
    if BEGIN not in init:
        failures.append("init_body does not call on macOS: " + BEGIN)
    elif not init.index("if (!create_device())") < init.index(CACHE_CHECK) < init.index(BEGIN):
        failures.append("init_body begins the archives before the device is made or before Metal's cache folder is checked")
    close = select(block(main, "void mkwvk_close_asked(void)"), True)
    if CLOSE not in close:
        failures.append("mkwvk_close_asked does not call on macOS: " + CLOSE)
    elif close.index(CLOSE) < close.index("pipeline_cache_close();"):
        failures.append("mkwvk_close_asked closes the archives before the pipeline cache's save")
    # (a --prepare-shaders run: begun whatever RX_VK_PRECOMPILE says, and closed once its pipeline cache is saved, as its windowless
    # end never reaches mkwvk_close_asked: BeanBot F9)
    if 'precompile_wanted() || env_on("LONGSHOT_PREPARE_ONLY")) metal_archive::begin(' not in init:
        failures.append("init_body does not begin the archives in a --prepare-shaders run")
    prep = select(block(main, "bool started_up() {"), True)
    if CLOSE not in prep:
        failures.append("started_up's preparation does not call on macOS: " + CLOSE)
    elif not prep.index("pipeline_cache_save(true);") < prep.index(CLOSE) < prep.index("prepare_end(0);"):
        failures.append("started_up's preparation closes the archives before the pipeline cache's save or after its end")
    docs = (root / "docs/dev/reference/switches.md").read_text(encoding="utf-8")
    row = re.search(r"^\| `RX_VK_METAL_ARCHIVE_DIR=<folder>` \| macOS only.*$", docs, re.M)
    if not row:
        failures.append("docs/dev/reference/switches.md has no RX_VK_METAL_ARCHIVE_DIR row")
    elif not all(w in row.group(0) for w in ("saved once", "gpuarchiver-", "giant", "in play")):
        failures.append("the docs row does not say how run archives are saved, their staging removed and the saver gated")
    return failures


FIXTURE = r'''
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "metal_archive.h"

namespace ma = metal_archive;
static std::atomic<int> failures{0};
static void expect(bool ok, const char* why) { if (!ok) { std::printf("FAIL: %s\n", why); failures++; } }
static void expect(bool ok, const std::string& why) { expect(ok, why.c_str()); }

// ---- the made-up log ----
static std::mutex log_mutex;
static std::vector<std::string> logs;
static void logf(const char* fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lock(log_mutex);
    logs.emplace_back(buf);
}
static int logged(const std::string& part) {
    std::lock_guard<std::mutex> lock(log_mutex);
    int n = 0;
    for (const std::string& l : logs) n += l.find(part) != std::string::npos;
    return n;
}
static void dump_logs() {
    std::lock_guard<std::mutex> lock(log_mutex);
    for (const std::string& l : logs) std::printf("  log: %s\n", l.c_str());
}

// ---- the made-up Metal ----
enum Type { kDesc, kArchive, kPipeline };
struct Obj { Type type; };
struct Desc : Obj { int key; bool own; bool nofrag; std::vector<int> archives; };
struct Archive : Obj { int id; std::set<int> keys; bool from_file; std::string staging; };
struct Pipeline : Obj { int key; };
struct Handler { std::atomic<int> calls{0}; std::atomic<int> key{-1}; std::atomic<int> by_metal{0}; };

static std::mutex world;   // (guards everything below)
static std::map<std::string, std::string> env;
static std::set<std::string> dirs;
static std::map<std::string, std::string> files;   // (path -> content: the keys, "k1,k2,", or "bad")
static std::map<std::string, int> saves_of;        // (archive path -> saves that wrote it)
static std::map<int, Archive*> archives_by_id;
static std::map<Obj*, bool> alive;
static int next_archive, next_staging, made[3], released[3], kept_handlers, dropped_handlers;
static int adds, makes_lookup, originals, saves, failed_saves, opens_from_file, installs, saves_in_job, removed_trees;
static double clock_s;
static uint64_t bytes_per_key = 1000;
static int originals_with_archives;   // (MoltenVK's calls that got a descriptor with archives on it: none should)
static std::vector<std::string> removed;   // (the folders remove_tree took)
// knobs
static bool fail_install, fail_make_dir, nameless, fail_open_empty, fail_add, lost_after_add, threaded;
static int fail_saves;                 // (the next saves that fail)
static std::string fail_reason = "made-up: disk full";
static int stage_mode;                 // (0: Metal names the folder; 1: it names none; 2: it names one outside its archiver folder)
static double add_seconds;
static std::atomic<unsigned> giants_now{0};
static std::atomic<bool> in_play_now{false};
static thread_local bool in_job = false;
// threads: the jobs, and a gate that holds adds until released
static std::vector<std::thread> jobs;
static std::mutex gate_mutex;
static std::condition_variable gate_cv;
static bool gate_closed;
static int in_add;
// the saver: started on a thread of its own only when a test asks for it (saver_threaded); else stepped with service()
static bool saver_threaded;
static std::thread saver_thread;
static int savers_started;

static const std::string kDir = "/runs/r/cache/metal-archive";
static const std::string kKey = kDir + "/25G241-Fake_GPU";
static const std::string kArchiver = "/runs/r/cache/metal";

template <class T> static T* make_obj(T* o, Type t) { o->type = t; made[t]++; alive[o] = true; return o; }

static std::string parent(const std::string& path) { return path.substr(0, path.rfind('/')); }
static bool under(const std::string& path, const std::string& folder) { return path.rfind(folder + "/", 0) == 0; }
static void erase_tree(const std::string& folder) {   // (under world)
    dirs.erase(folder);
    for (auto it = files.begin(); it != files.end();) it = under(it->first, folder) ? files.erase(it) : std::next(it);
    for (auto it = dirs.begin(); it != dirs.end();) it = under(*it, folder) ? dirs.erase(it) : std::next(it);
}
static int staging_folders() {
    std::lock_guard<std::mutex> l(world);
    int n = 0;
    for (const std::string& d : dirs) n += parent(d) == kArchiver && d.find("/gpuarchiver-") != std::string::npos;
    return n;
}

static ma::Calls fake_calls() {
    ma::Calls c{};
    c.env = [](const char* name) -> const char* {
        std::lock_guard<std::mutex> l(world);
        auto it = env.find(name);
        return it == env.end() ? nullptr : it->second.c_str();
    };
    c.is_dir = [](const char* p) { std::lock_guard<std::mutex> l(world); return dirs.count(p) > 0; };
    c.make_dir = [](const char* p) {
        std::lock_guard<std::mutex> l(world);
        if (fail_make_dir) return false;
        dirs.insert(p);
        return true;
    };
    c.list = [](const char* d) {
        std::lock_guard<std::mutex> l(world);
        std::vector<std::string> names;
        for (auto& f : files) if (parent(f.first) == d) names.push_back(f.first.substr(std::strlen(d) + 1));
        return names;
    };
    c.size = [](const char* p) -> uint64_t {
        std::lock_guard<std::mutex> l(world);
        auto it = files.find(p);
        if (it == files.end()) return 0;
        uint64_t keys = 0;
        for (char ch : it->second) keys += ch == ',';
        return keys * bytes_per_key;
    };
    c.rename = [](const char* from, const char* to) {
        std::lock_guard<std::mutex> l(world);
        auto it = files.find(from);
        if (it == files.end()) return false;
        files[to] = it->second;
        files.erase(from);
        saves_of[to]++;
        return true;
    };
    c.remove = [](const char* p) { std::lock_guard<std::mutex> l(world); return files.erase(p) > 0; };
    c.running = [](long long pid) { return pid == 4242; };   // (the one other start still running)
    c.now = [] { std::lock_guard<std::mutex> l(world); return clock_s; };
    c.stamp = [] { return std::string("100-7"); };
    c.spawn = [](void (*fn)(void*), void* arg) {
        if (!threaded) { in_job = true; fn(arg); in_job = false; return; }
        std::lock_guard<std::mutex> l(world);
        jobs.emplace_back([fn, arg] { in_job = true; fn(arg); });
    };
    c.saver = [](void (*fn)(void*), void* arg) {
        savers_started++;
        if (saver_threaded) saver_thread = std::thread(fn, arg);
    };
    c.key = [](void*) { return nameless ? std::string() : std::string("25G241-Fake_GPU"); };
    c.open = [](void*, const char* path, std::string* why) -> void* {
        std::lock_guard<std::mutex> l(world);
        if (!path && fail_open_empty) { *why = "made-up: no archive"; return nullptr; }
        Archive* a = new Archive{};
        a->id = next_archive++;
        a->from_file = path != nullptr;
        if (path) {
            opens_from_file++;
            auto it = files.find(path);
            if (it == files.end() || it->second == "bad") { delete a; *why = "made-up: not an archive"; return nullptr; }
            size_t at = 0;
            const std::string& s = it->second;
            while (at < s.size()) { size_t comma = s.find(',', at); a->keys.insert(std::stoi(s.substr(at, comma - at))); at = comma + 1; }
        }
        archives_by_id[a->id] = a;
        return make_obj(a, kArchive);
    };
    c.add = [](ma::Kind, void* archive, void* desc, std::string* why) {
        {
            std::unique_lock<std::mutex> g(gate_mutex);
            in_add++;
            gate_cv.notify_all();
            gate_cv.wait(g, [] { return !gate_closed; });
        }
        std::lock_guard<std::mutex> l(world);
        adds++;
        clock_s += add_seconds;
        Desc* d = static_cast<Desc*>(desc);
        expect(d->archives.empty(), "a pipeline is added with no archives on its descriptor");
        if (fail_add) { *why = "made-up: no add"; return false; }
        Archive* a = static_cast<Archive*>(archive);
        if (a->staging.empty()) {   // (as Metal's first add: the compiler service makes the archive's writer folder)
            a->staging = kArchiver + "/gpuarchiver-" + std::to_string(next_staging++);
            dirs.insert(a->staging);
        }
        files[a->staging + "/descriptor/descriptor-" + std::to_string(d->key) + ".airp"] = "dd";
        a->keys.insert(d->key);
        return true;
    };
    c.save = [](void* archive, const char* path, std::string* why) {
        std::lock_guard<std::mutex> l(world);
        expect(std::string(path).size() > 4 && std::string(path).substr(std::strlen(path) - 4) == ".tmp", "saved through a .tmp");
        saves_in_job += in_job;
        Archive* a = static_cast<Archive*>(archive);
        const std::string staged = a->staging;
        a->staging.clear();   // (made-up Metal: after a save the archive names a new staging folder)
        if (fail_saves > 0) {   // (made-up Metal: a failed save leaves no staging folder; the saver copes either way)
            fail_saves--, failed_saves++;
            if (!staged.empty()) erase_tree(staged);
            files[path] = "partial";
            *why = fail_reason;
            return false;
        }
        if (!staged.empty()) files[staged + "/applegpu_g16s/default-0.metallib"] = "packedpacked";   // (and leaves it)
        std::string s;
        for (int k : a->keys) s += std::to_string(k) + ",";
        files[path] = s;
        saves++;
        return true;
    };
    c.make = [](ma::Kind, void*, void* desc, uint64_t options, std::string* why) -> void* {
        std::lock_guard<std::mutex> l(world);
        expect((options & ma::kFailOnMiss) != 0, "a pipeline is made from the archives only with FailOnBinaryArchiveMiss");
        makes_lookup++;
        Desc* d = static_cast<Desc*>(desc);
        for (int id : d->archives) {
            Archive* a = archives_by_id[id];
            if (lost_after_add && !a->from_file) continue;
            if (a->keys.count(d->key)) { Pipeline* p = new Pipeline{}; p->key = d->key; return make_obj(p, kPipeline); }
        }
        *why = "made-up: not in the archives";
        return nullptr;
    };
    c.original = [](ma::Kind, void*, void* desc, uint64_t, void* handler) {
        Desc* d = static_cast<Desc*>(desc);
        {
            std::lock_guard<std::mutex> l(world);
            originals++;
            originals_with_archives += !d->archives.empty();
        }
        Handler* h = static_cast<Handler*>(handler);   // (Metal compiles it and calls the handler)
        h->by_metal++;
        h->key = d->key;
        h->calls++;
    };
    c.finish = [](ma::Kind, void* handler, void* pipeline) {
        Handler* h = static_cast<Handler*>(handler);
        h->key = static_cast<Pipeline*>(pipeline)->key;
        h->calls++;
    };
    c.copy = [](ma::Kind, void* desc) -> void* {
        std::lock_guard<std::mutex> l(world);
        Desc* d = new Desc(*static_cast<Desc*>(desc));
        return make_obj(d, kDesc);
    };
    c.plain = [](ma::Kind, void* desc) { return !static_cast<Desc*>(desc)->own; };
    c.fragmentless = [](void* desc) { return static_cast<Desc*>(desc)->nofrag; };
    c.attach = [](ma::Kind, void* desc, void* const* list, size_t count) {
        std::lock_guard<std::mutex> l(world);
        Desc* d = static_cast<Desc*>(desc);
        d->archives.clear();
        for (size_t i = 0; i < count; i++) d->archives.push_back(static_cast<Archive*>(list[i])->id);
    };
    c.keep = [](void* h) { std::lock_guard<std::mutex> l(world); kept_handlers++; return h; };
    c.drop = [](void*) { std::lock_guard<std::mutex> l(world); dropped_handlers++; };
    c.release = [](void* o) {
        std::lock_guard<std::mutex> l(world);
        Obj* obj = static_cast<Obj*>(o);
        expect(alive.count(obj) > 0, "released only what was made, once");
        if (!alive.count(obj)) return;
        alive.erase(obj);
        released[obj->type]++;
        if (obj->type == kArchive) { archives_by_id.erase(static_cast<Archive*>(obj)->id); delete static_cast<Archive*>(obj); }
        else if (obj->type == kDesc) delete static_cast<Desc*>(obj);
        else delete static_cast<Pipeline*>(obj);
    };
    c.install = [](std::string* why) {
        if (fail_install) { *why = "made-up: no method"; return false; }
        installs++;
        return true;
    };
    c.archiver = [] { return kArchiver; };
    c.stage = [](void* archive, std::string* why) -> std::string {
        std::lock_guard<std::mutex> l(world);
        if (stage_mode == 1) { *why = "made-up: no getArchiveIDWithError:"; return std::string(); }
        if (stage_mode == 2) return std::string("/elsewhere/gpuarchiver-9");
        Archive* a = static_cast<Archive*>(archive);
        if (a->staging.empty()) {   // (made now, the one its adds stage in)
            a->staging = kArchiver + "/gpuarchiver-" + std::to_string(next_staging++);
            dirs.insert(a->staging);
            files[a->staging + "/PersistentState"] = "pspsps";
        }
        return a->staging;
    };
    c.tree_bytes = [](const char* p) -> uint64_t {
        std::lock_guard<std::mutex> l(world);
        uint64_t n = 0;
        for (auto& f : files) if (under(f.first, p)) n += f.second.size();
        return n;
    };
    c.remove_tree = [](const char* p) {
        std::lock_guard<std::mutex> l(world);
        expect(under(p, kArchiver) && std::string(p).find("/gpuarchiver-") != std::string::npos,
               std::string("only Metal's own staging folders are removed (") + p + ")");
        removed.push_back(p);
        removed_trees++;
        erase_tree(p);
        return true;
    };
    return c;
}
static const ma::Gate fake_gate{[] { return giants_now.load(); }, [] { return in_play_now.load(); }};
static bool begin(ma::Archives& a) { return a.start(fake_calls(), fake_gate, (void*)0x1, logf); }

static void reset_counts() {
    std::lock_guard<std::mutex> l(world);
    adds = makes_lookup = originals = saves = failed_saves = opens_from_file = installs = originals_with_archives = 0;
    saves_in_job = removed_trees = savers_started = 0;
    kept_handlers = dropped_handlers = 0;
    std::fill(std::begin(made), std::end(made), 0);
    std::fill(std::begin(released), std::end(released), 0);
    fail_install = fail_make_dir = nameless = fail_open_empty = fail_add = lost_after_add = threaded = saver_threaded = false;
    fail_saves = stage_mode = 0;
    fail_reason = "made-up: disk full";
    add_seconds = 0;
    bytes_per_key = 1000;
    giants_now = 0;
    in_play_now = false;
    removed.clear();
    saves_of.clear();
    logs.clear();
}
static void reset_world() {
    reset_counts();
    std::lock_guard<std::mutex> l(world);
    env.clear(), dirs.clear(), files.clear();
    next_staging = 0;
    clock_s = 1000;
    env[ma::kSwitch] = kDir;
    dirs.insert(kDir);
    dirs.insert(kArchiver);
}
static void join_jobs() {
    for (;;) {
        std::vector<std::thread> now;
        {
            std::lock_guard<std::mutex> l(world);
            now.swap(jobs);
        }
        if (now.empty()) return;
        for (std::thread& t : now) t.join();
    }
}
static std::vector<std::string> run_files() {
    std::lock_guard<std::mutex> l(world);
    std::vector<std::string> out;
    for (auto& f : files) if (parent(f.first) == kKey) out.push_back(f.first.substr(kKey.size() + 1));
    return out;
}
static void balanced(const char* what) {
    std::lock_guard<std::mutex> l(world);
    char buf[256];
    std::snprintf(buf, sizeof buf, "%s: every descriptor copy and pipeline made is released (desc %d/%d, pipeline %d/%d)", what,
                  made[kDesc], released[kDesc], made[kPipeline], released[kPipeline]);
    expect(made[kDesc] == released[kDesc] && made[kPipeline] == released[kPipeline], buf);
    std::snprintf(buf, sizeof buf, "%s: every handler kept is dropped (%d/%d)", what, kept_handlers, dropped_handlers);
    expect(kept_handlers == dropped_handlers, buf);
}
static void archives_released(const char* what) {
    std::lock_guard<std::mutex> l(world);
    char buf[256];
    std::snprintf(buf, sizeof buf, "%s: every run archive is let go (%d made, %d released, %d from files)", what, made[kArchive],
                  released[kArchive], opens_from_file);
    expect(made[kArchive] - released[kArchive] <= opens_from_file, buf);
}

// MoltenVK's calls: n pipelines with keys first.., half compute, half render; returns the handlers
static std::vector<Handler*> ask(ma::Archives& a, int first, int n, uint64_t options = 0, bool own = false) {
    std::vector<Handler*> hs;
    for (int i = 0; i < n; i++) {
        Desc d{};
        d.type = kDesc;   // (MoltenVK's own descriptor: never released by the archives)
        d.key = first + i, d.own = own;
        Handler* h = new Handler;
        hs.push_back(h);
        a.request(i % 2 ? ma::kRender : ma::kCompute, (void*)0x1, &d, options, h);
    }
    return hs;
}
// n pipelines of one kind (nofrag: render pipelines without a fragment function)
static std::vector<Handler*> ask_kind(ma::Archives& a, ma::Kind kind, int first, int n, bool nofrag = false) {
    std::vector<Handler*> hs;
    for (int i = 0; i < n; i++) {
        Desc d{};
        d.type = kDesc;
        d.key = first + i, d.nofrag = nofrag;
        Handler* h = new Handler;
        hs.push_back(h);
        a.request(kind, (void*)0x1, &d, 0, h);
    }
    return hs;
}
static void each_once(const std::vector<Handler*>& hs, int first, const char* what) {
    bool ok = true;
    for (size_t i = 0; i < hs.size(); i++) ok = ok && hs[i]->calls == 1 && hs[i]->key == first + (int)i;
    char buf[256];
    std::snprintf(buf, sizeof buf, "%s: MoltenVK's handler is called exactly once per pipeline, with that pipeline", what);
    expect(ok, buf);
    for (Handler* h : hs) delete h;
}
static int by_metal(const std::vector<Handler*>& hs) {
    int n = 0;
    for (Handler* h : hs) n += h->by_metal;
    return n;
}
static int max_saves_of_one() {
    std::lock_guard<std::mutex> l(world);
    int m = 0;
    for (auto& s : saves_of) m = std::max(m, s.second);
    return m;
}

static void refused(const char* what, const char* reason) {
    ma::Archives a;
    const bool on = begin(a);
    char buf[512];
    std::snprintf(buf, sizeof buf, "%s: start() refuses", what);
    expect(!on && !a.on(), buf);
    const std::string want = std::string("vk: RX_VK_METAL_ARCHIVE_DIR NOT applied: ") + env[ma::kSwitch] + " " + reason +
                             "; MoltenVK's pipelines are compiled as without it";
    std::snprintf(buf, sizeof buf, "%s: logged once as NOT applied (%s)", what, reason);
    if (!(logs.size() == 1 && logs[0] == want)) dump_logs();
    expect(logs.size() == 1 && logs[0] == want, buf);
    std::snprintf(buf, sizeof buf, "%s: nothing kept, no saver (archives %d/%d)", what, made[kArchive], released[kArchive]);
    expect(made[kArchive] == released[kArchive] && savers_started == 0, buf);
    // the calls stay MoltenVK's
    auto hs = ask(a, 1, 2);
    std::snprintf(buf, sizeof buf, "%s: pipelines go to MoltenVK's call", what);
    expect(originals == 2 && adds == 0, buf);
    each_once(hs, 1, what);
}

@@MAC_HELPERS@@
int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // (every line out, even if a check crashes)
    const uint64_t full = ma::kRunBytes / ma::kGuess;   // (pipelines a run archive takes before a save measured them: 1024)
    // off (and unset with no HOME for the default folder): nothing at all
    for (const char* value : {(const char*)nullptr, "", "0", "off", "false", "no"}) {
        reset_world();
        if (value) env[ma::kSwitch] = value; else env.erase(ma::kSwitch);
        ma::Archives a;
        expect(!begin(a), "unset/empty: start() is off");
        expect(logs.empty() && installs == 0 && made[kArchive] == 0 && savers_started == 0,
               "unset/empty: nothing is looked at, replaced, started or logged");
        a.close();
        expect(logs.empty(), "unset/empty: the close logs nothing");
    }

    // unset: the default folder under HOME (or XDG_CACHE_HOME), made when missing
    for (const char* xdg : {(const char*)nullptr, "/x/cache"}) {
        reset_world();
        env.erase(ma::kSwitch);
        env["HOME"] = "/home/u";
        if (xdg) env["XDG_CACHE_HOME"] = xdg;
        const std::string want = std::string(xdg ? xdg : "/home/u/.cache") + "/longshot/metal-archive";
        ma::Archives a;
        expect(begin(a) && a.on(), "unset: on in the default folder");
        expect(dirs.count(want) == 1 && dirs.count(want + "/25G241-Fake_GPU") == 1, "unset: the default folder is made");
        expect(logged("in " + want + "/25G241-Fake_GPU (RX_VK_METAL_ARCHIVE_DIR)") == 1, "unset: the start line names it");
        a.close();
        join_jobs();
    }

    // refusals
    reset_world(); env[ma::kSwitch] = "runs/relative"; refused("relative", "is not an absolute path of at most 1023 bytes");
    reset_world(); env[ma::kSwitch] = "/" + std::string(1023, 'x'); refused("1024 bytes", "is not an absolute path of at most 1023 bytes");
    reset_world(); env[ma::kSwitch] = "/" + std::string(1022, 'x'); dirs.insert(env[ma::kSwitch]); fail_install = true;
    refused("1023 bytes (accepted, then the install fails)", "made-up: no method");
    reset_world(); dirs.clear(); refused("no folder", "is not an existing folder (whoever sets the switch makes it)");
    reset_world(); nameless = true; refused("nameless", "cannot name this macOS build and GPU");
    reset_world(); fail_make_dir = true; refused("no subfolder", "cannot have its folder 25G241-Fake_GPU made");
    reset_world(); files[kKey + "/run-1-1-0.metallib"] = "1,"; dirs.insert(kKey); fail_install = true;
    refused("install fails with an archive loaded", "made-up: no method");

    // a first start: every pipeline added to a run archive, made from it, saved at the close
    reset_world();
    {
        ma::Archives a;
        expect(begin(a) && a.on(), "first start: on");
        expect(savers_started == 1, "first start: one saver is started");
        expect(dirs.count(kKey) == 1, "first start: the <build>-<GPU> folder is made");
        expect(logged("vk: Metal binary archives: 0 from earlier starts (0 MB) in " + kKey + " (RX_VK_METAL_ARCHIVE_DIR)") == 1,
               "first start: the start line names the folder and no earlier archives");
        expect(logged("saved once at 64 MB or at the close (at most 16 taking pipelines, 1024 MB not saved yet") == 1 &&
                   logged("staging for it in " + kArchiver + " removed after the save") == 1,
               "first start: the start line says how run archives are saved and their staging removed");
        auto hs = ask(a, 1, 8);
        expect(adds == 8 && originals == 0 && makes_lookup == 8, "first start: one add and one make from the run archive each");
        each_once(hs, 1, "first start");
        expect(!a.service(), "first start: nothing due before the archives are full");
        expect(run_files().empty() && saves == 0, "first start: nothing saved before an archive is full or the close");
        a.close();
        auto f = run_files();
        expect(f.size() == 2 && files[kKey + "/run-100-7-0.metallib"] == "1,3,5,7," && files[kKey + "/run-100-7-1.metallib"] == "2,4,6,8,",
               "first start: the close saves the compute and the render run archive, each with its own");
        expect(saves == 2 && saves_in_job == 0, "first start: two saves, none on a compile's thread");
        expect(logged("vk: Metal binary archives: 0 pipelines from the archives, 8 compiled and added, 0 compiled without them (0 past "
                      "the bounds, 0 after a failure, 0 missed in play), 0 in play with nothing to look up, 0 as MoltenVK asked; 2 run "
                      "archives saved once each (0 MB), 0 saves failed, 0 archives let go unsaved (0 pipelines) in " + kKey +
                      "; 0 still compiling at the close") == 1,
               "first start: the close line counts them");
        expect(logged("vk: Metal binary archives: time in all: ") == 1 && logged("s adding, ") == 1 && logged("s saving; Metal's staging: 2 folders removed") == 1,
               "first start: the close says the time spent and the staging removed");
        a.close();
        expect(logged("pipelines from the archives") == 1, "a second close logs nothing");
        auto after = ask(a, 50, 2);
        expect(originals == 2 && adds == 8, "after the close: pipelines go to MoltenVK's call");
        each_once(after, 50, "after the close");
        balanced("first start");
        archives_released("first start");
        expect(staging_folders() == 0, "first start: no gpuarchiver-* folder is left");
    }
    // the next start: every pipeline found, none compiled
    reset_counts();
    {
        ma::Archives a;
        expect(begin(a), "next start: on");
        expect(logged("vk: Metal binary archives: 2 from earlier starts") == 1, "next start: the saved archives are loaded");
        auto hs = ask(a, 1, 8);
        expect(adds == 0 && originals == 0, "next start: no pipeline is compiled");
        each_once(hs, 1, "next start");
        auto more = ask(a, 9, 2);   // (two new ones: added to new run archives)
        expect(adds == 2, "next start: new pipelines are added");
        each_once(more, 9, "next start, new ones");
        a.close();
        expect(logged("8 pipelines from the archives, 2 compiled and added, 0 compiled without them") == 1, "next start: counted");
        auto names = run_files();
        expect(names.size() == 4 && names[2] == "run-100-7.2-0.metallib" && names[3] == "run-100-7.2-1.metallib",
               "next start: new run archives beside the old ones, never under an earlier start's name");
        expect(files[kKey + "/run-100-7-0.metallib"] == "1,3,5,7,", "next start: the earlier archive is left as it was");
        balanced("next start");
    }

    // failures: each pipeline still made, through MoltenVK's call with its own descriptor
    reset_world();
    {
        ma::Archives a;
        fail_add = true;
        begin(a);
        auto hs = ask(a, 1, 6);
        expect(originals == 6, "no add: every pipeline goes to MoltenVK's call");
        expect(originals_with_archives == 0, "no add: MoltenVK's call gets the descriptor as MoltenVK made it (no archives)");
        expect(adds == 4, "no add: given up after 4 with none added");
        expect(logged("a compute pipeline is compiled without them (not added: made-up: no add)") +
                   logged("a render pipeline is compiled without them (not added: made-up: no add)") == 3,
               "no add: the first 3 logged");
        expect(logged("pipelines are not added to a run archive (4 times, none added yet): this start adds no more") == 1,
               "no add: the give-up is logged once");
        for (Handler* h : hs) expect(h->by_metal == 1, "no add: Metal made each one");
        each_once(hs, 1, "no add");
        a.close();
        expect(run_files().empty(), "no add: nothing saved");
        expect(staging_folders() == 0, "no add: the empty run archives' staging folders are removed too");
        balanced("no add");
        archives_released("no add");
    }
    reset_world();
    {
        ma::Archives a;
        lost_after_add = true;
        begin(a);
        auto hs = ask(a, 1, 5);
        expect(originals == 5 && adds == 4, "not found after the add: MoltenVK's call for each, given up after 4");
        expect(originals_with_archives == 0, "not found after the add: MoltenVK's call gets the descriptor as MoltenVK made it");
        expect(logged("not found in its run archive after it was added: made-up: not in the archives") == 3,
               "not found after the add: the first 3 logged");
        each_once(hs, 1, "not found after the add");
        a.close();
        balanced("not found after the add");
    }
    reset_world();
    {
        ma::Archives a;
        fail_open_empty = true;
        begin(a);
        auto hs = ask(a, 1, 2);
        expect(originals == 2 && adds == 0, "no run archive: MoltenVK's call");
        expect(logged("(no run archive: made-up: no archive)") == 2, "no run archive: logged");
        each_once(hs, 1, "no run archive");
        a.close();
        balanced("no run archive");
    }
    reset_world();
    {
        ma::Archives a;   // (archives of its own, or asked to fail on a miss: as MoltenVK asked, at once)
        begin(a);
        threaded = true;
        auto own = ask(a, 1, 2, 0, true);
        auto fom = ask(a, 3, 2, ma::kFailOnMiss);
        expect(originals == 4 && jobs.empty() && made[kDesc] == 0, "own archives / fail on miss: MoltenVK's call at once, no copy");
        each_once(own, 1, "own archives");
        each_once(fom, 3, "fail on miss");
        a.close();
        expect(logged("4 as MoltenVK asked") == 1, "own archives / fail on miss: counted");
    }

    // defect 1: one save a run archive, at its estimated 64 MiB, then let go; later pipelines rewrite none
    reset_world();
    {
        ma::Archives a;
        begin(a);
        auto first = ask_kind(a, ma::kCompute, 1, (int)full - 1);
        expect(!a.service() && saves == 0, "1: a run archive one pipeline short of 64 MiB is not due");
        auto last = ask_kind(a, ma::kCompute, (int)full, 1);
        expect(saves == 0 && saves_in_job == 0, "1: the full one is not saved on the compile's thread");
        expect(a.service() && saves == 1, "1: the saver saves the full one");
        expect(files[kKey + "/run-100-7-0.metallib"].size() > 0 && saves_of[kKey + "/run-100-7-0.metallib"] == 1,
               "1: written once");
        expect(released[kArchive] == 1, "1: a saved run archive is let go, its memory with it");
        bytes_per_key = 1000;   // (the file measured: 1024 pipelines at 1000 bytes; the next archive's estimate follows it)
        auto later = ask_kind(a, ma::kCompute, 5000, 10);
        expect(adds == (int)full + 10 && max_saves_of_one() == 1, "1: pipelines added later go to another archive and rewrite none");
        expect(!a.service(), "1: the second archive, estimated at 10 KB now, is not due");
        a.close();
        expect(saves == 2 && max_saves_of_one() == 1 && run_files().size() == 2, "1: two archives, each written once");
        each_once(first, 1, "1"), each_once(last, (int)full, "1"), each_once(later, 5000, "1");
        balanced("1: save once");
        archives_released("1: save once");
    }
    reset_world();
    {
        ma::Archives a;   // (the estimate learns each kind's bytes from its saves: 128 KiB a pipeline makes the next full at half)
        begin(a);
        bytes_per_key = 128 << 10;
        auto one = ask_kind(a, ma::kCompute, 1, (int)full);
        expect(a.service() && saves == 1, "1: the first compute archive saved at 1024");
        auto two = ask_kind(a, ma::kCompute, 2000, (int)full / 2);
        expect(a.service() && saves == 2, "1: measured at 128 KiB a pipeline, the next is full at 512");
        auto renders = ask_kind(a, ma::kRender, 4000, (int)full / 2);
        expect(!a.service(), "1: render pipelines keep their own estimate (64 KiB until a render archive is saved)");
        a.close();
        each_once(one, 1, "1 learn"), each_once(two, 2000, "1 learn"), each_once(renders, 4000, "1 learn");
        balanced("1: learn");
    }
    reset_world();
    {
        ma::Archives a;   // (bounded: 16 run archives taking pipelines at once; a 17th add at the same time is compiled without them)
        begin(a);
        threaded = true;
        { std::lock_guard<std::mutex> g(gate_mutex); gate_closed = true; in_add = 0; }
        auto hs = ask_kind(a, ma::kCompute, 1, 17);
        {
            std::unique_lock<std::mutex> g(gate_mutex);
            expect(gate_cv.wait_for(g, std::chrono::seconds(10), [] { return in_add == 16; }), "1: 16 adds at once");
        }
        for (int i = 0; i < 1000 && originals < 1; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        expect(originals == 1 && by_metal(hs) == 1, "1: the 17th is compiled without them, by MoltenVK's call");
        expect(logged("a compute pipeline is compiled without them (16 run archives take pipelines already (at most 16))") == 1,
               "1: the bound is logged");
        { std::lock_guard<std::mutex> g(gate_mutex); gate_closed = false; gate_cv.notify_all(); }
        join_jobs();
        a.close();
        expect(saves == 16 && logged("(1 past the bounds, 0 after a failure, 0 missed in play)") == 1, "1: 16 saved, 1 counted past the bounds");
        each_once(hs, 1, "1: 16 at once");
        balanced("1: 16 at once");
    }
    reset_world();
    {
        ma::Archives a;   // (bounded: 1 GiB estimated not saved yet; past 512 MiB the saver saves while a giant compiles)
        begin(a);
        giants_now = 1;
        bytes_per_key = ma::kGuess;   // (the saves measure 64 KiB a pipeline: the estimate stays where it began)
        auto seven = ask_kind(a, ma::kCompute, 1, 7 * (int)full);
        expect(!a.service() && saves == 0, "1/4: seven full archives (448 MiB) wait while a giant compiles");
        auto eighth = ask_kind(a, ma::kCompute, 100000, (int)full);
        expect(a.service() && saves == 1, "1/4: at 512 MiB the saver saves one while a giant compiles");
        expect(logged("the run archives not saved yet hold about 512 MB (512 or more): saved while a giant compiles") == 1,
               "1/4: the pressure is logged");
        expect(!a.service(), "1/4: below 512 MiB again it waits");
        auto more = ask_kind(a, ma::kCompute, 200000, 9 * (int)full);   // (16 not saved: 1 GiB)
        auto past = ask_kind(a, ma::kCompute, 900000, 1);
        expect(by_metal(past) == 1, "1: past 1 GiB not saved yet no run archive opens: compiled without them");
        expect(logged("(the run archives not saved yet hold about 1024 MB (at most 1024))") == 1, "1: the bytes bound is logged");
        giants_now = 0;
        while (a.service()) {
        }
        expect(saves == 17 && saves_in_job == 0, "1/4: the giant done, the saver saves the rest (16 more)");
        a.close();
        each_once(seven, 1, "1 bytes"), each_once(eighth, 100000, "1 bytes"), each_once(more, 200000, "1 bytes");
        each_once(past, 900000, "1 bytes");
        balanced("1: bytes bound");
        archives_released("1: bytes bound");
    }

    // defect 2: a failed save is logged with its reason, tried once more 5 s later, let go after the second
    reset_world();
    {
        ma::Archives a;
        begin(a);
        fail_saves = 1;
        auto hs = ask_kind(a, ma::kCompute, 1, (int)full);
        expect(a.service() && saves == 0 && failed_saves == 1, "2: the first save fails");
        expect(logged("vk: Metal binary archives: " + kKey + "/run-100-7-0.metallib (1024 compute pipelines) NOT saved, try 1 of 2: "
                      "made-up: disk full; tried again in 5 s") == 1,
               "2: the failure is logged with Metal's reason");
        expect(run_files().empty(), "2: its .tmp is removed, nothing else written");
        auto later = ask_kind(a, ma::kCompute, 5000, 3);
        expect(failed_saves == 1 && saves == 0, "2: later adds do not save it again");
        expect(!a.service(), "2: not tried again before 5 s");
        clock_s += 5;
        expect(a.service() && saves == 1 && run_files().size() == 1, "2: tried again 5 s later, saved");
        a.close();
        expect(logged("1 saves failed, 0 archives let go unsaved") == 1, "2: counted");
        each_once(hs, 1, "2"), each_once(later, 5000, "2");
        balanced("2: one failure");
        archives_released("2: one failure");
    }
    reset_world();
    {
        ma::Archives a;
        begin(a);
        fail_saves = 100;
        auto hs = ask_kind(a, ma::kCompute, 1, 2 * (int)full);
        a.service();
        a.service();
        clock_s += 5;
        a.service();
        a.service();
        expect(failed_saves == 4 && saves == 0, "2: two archives, two failed tries each");
        expect(logged("NOT saved, try 1 of 2") == 2 && logged("NOT saved, try 2 of 2: made-up: disk full; let go: the next start compiles them again") == 2,
               "2: every failure logged, past the first 3 too");
        expect(released[kArchive] == 2, "2: both let go after their second failure");
        clock_s += 60;
        expect(!a.service() && failed_saves == 4, "2: never tried again");
        a.close();
        expect(failed_saves == 4 && logged("4 saves failed, 2 archives let go unsaved (2048 pipelines)") == 1, "2: counted at the close");
        each_once(hs, 1, "2 let go");
        balanced("2: let go");
    }
    reset_world();
    {
        ma::Archives a;   // (render pipelines without a fragment function: archives of their own; once one is let go for Metal's
                          // "stage in pipeline no." the rest are compiled without them)
        begin(a);
        auto with = ask_kind(a, ma::kRender, 1, 3);
        auto without = ask_kind(a, ma::kRender, 100, (int)full, true);
        fail_saves = 2;
        fail_reason = "Failed to generate machO:error: cannot pack '/x/gpuarchiver-1/applegpu_g16s': expecting 'fragment' stage in pipeline no. '62'";
        a.service();
        clock_s += 5;
        a.service();
        expect(failed_saves == 2, "2: the vertex-only archive failed twice");
        expect(logged("(1024 render pipelines without a fragment function) NOT saved, try 2 of 2: Failed to generate machO") == 1,
               "2: logged with its class and Metal's reason");
        expect(logged("Metal could not pack render pipelines without a fragment function") == 1, "2: the exclusion is logged once");
        auto after = ask_kind(a, ma::kRender, 5000, 2, true);
        expect(by_metal(after) == 2, "2: later render pipelines without a fragment function are compiled without them");
        auto still = ask_kind(a, ma::kRender, 6000, 2);
        expect(by_metal(still) == 0, "2: render pipelines with one are still added");
        a.close();
        auto names = run_files();
        expect(saves == 1 && files[kKey + "/run-100-7-0.metallib"] == "1,2,3,6000,6001,", "2: the render archive with fragments is saved");
        each_once(with, 1, "2 vertex-only"), each_once(without, 100, "2 vertex-only"), each_once(after, 5000, "2 vertex-only");
        each_once(still, 6000, "2 vertex-only");
        balanced("2: vertex-only");
    }

    // defect 3: Metal's staging folder of each run archive removed after its save, a second try's too
    reset_world();
    {
        ma::Archives a;
        begin(a);
        bytes_per_key = ma::kGuess;   // (the saves measure 64 KiB a pipeline: each archive full at 1024)
        auto hs = ask_kind(a, ma::kCompute, 1, (int)full);
        expect(staging_folders() == 1, "3: the run archive's staging folder is made at its open");
        a.service();
        expect(staging_folders() == 0 && removed_trees == 1 && removed[0] == kArchiver + "/gpuarchiver-0",
               "3: removed after the save");
        fail_saves = 1;
        auto two = ask_kind(a, ma::kCompute, 5000, (int)full);
        a.service();   // (the failed save: Metal deleted its folder itself)
        expect(staging_folders() == 0 && removed_trees == 1, "3: a failed save's folder is gone (Metal deleted it)");
        clock_s += 5;
        a.service();   // (the second try: Metal makes a new folder for it, removed after)
        expect(saves == 2 && staging_folders() == 0 && removed_trees == 2 && removed[1] == kArchiver + "/gpuarchiver-2",
               "3: the second try's own folder is removed after it");
        a.close();
        expect(logged("Metal's staging: 2 folders removed after the saves") == 1, "3: counted");
        each_once(hs, 1, "3"), each_once(two, 5000, "3");
        balanced("3");
    }
    for (int mode : {1, 2}) {
        reset_world();
        ma::Archives a;   // (Metal names no folder, or one outside its archiver folder: nothing removed, said once)
        begin(a);
        stage_mode = mode;
        auto hs = ask_kind(a, ma::kCompute, 1, 3);
        a.close();
        expect(removed_trees == 0 && staging_folders() == 1, "3: a folder Metal does not name is left");
        expect(logged("Metal names no staging folder for a run archive (") == 1 && logged("left as Metal leaves it") == 1,
               "3: said once");
        each_once(hs, 1, "3 unnamed");
    }

    // defect 4: the saver waits while a giant compiles or the game is in play; in play pipelines are only looked up
    reset_world();
    {
        ma::Archives a;
        begin(a);
        giants_now = 2;
        auto hs = ask_kind(a, ma::kRender, 1, (int)full);
        expect(!a.service() && saves == 0, "4: a full archive waits while giants compile");
        giants_now = 0;
        expect(a.service() && saves == 1, "4: saved once they are done");
        auto open = ask_kind(a, ma::kRender, 5000, 5);
        in_play_now = true;
        auto miss = ask_kind(a, ma::kRender, 6000, 3);
        expect(adds == (int)full + 5 && by_metal(miss) == 3, "4: in play a pipeline is not added");
        expect(logged("vk: Metal binary archives: the game is in play: pipelines are only looked up from now on; 1 run archives (5 "
                      "pipelines, about 0 MB) wait for their save") == 1,
               "4: the first frame is said once");
        giants_now = 1;
        expect(!a.service() && saves == 1, "4: in play the open archive waits while a giant compiles");
        giants_now = 0;
        expect(a.service() && saves == 2 && saves_in_job == 0, "4: in play it is saved then, not left for the close");
        a.close();
        expect(saves == 2, "4: the close has nothing left to save");
        expect(logged("3 in play with nothing to look up") == 1, "4: counted");
        each_once(hs, 1, "4"), each_once(open, 5000, "4"), each_once(miss, 6000, "4");
        balanced("4: in play");
    }
    reset_counts();
    {
        ma::Archives a;   // (in play with the archives of earlier starts: looked up, a miss compiled without them)
        begin(a);
        in_play_now = true;
        auto found = ask_kind(a, ma::kRender, 1, 3);
        auto miss = ask_kind(a, ma::kRender, 7000, 2);
        expect(by_metal(found) == 0 && by_metal(miss) == 2 && adds == 0, "4: in play, found ones made from the archives, misses by Metal");
        a.close();
        expect(logged("(0 past the bounds, 0 after a failure, 2 missed in play)") == 1, "4: misses in play counted");
        each_once(found, 1, "4 found"), each_once(miss, 7000, "4 found");
        balanced("4: look-ups in play");
    }
    reset_world();
    {
        ma::Archives a;   // (the saver's own thread saves what is due; the close ends it)
        saver_threaded = true;
        begin(a);
        auto hs = ask_kind(a, ma::kCompute, 1, (int)full);
        for (int i = 0; i < 400 && saves < 1; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        expect(saves == 1 && saves_in_job == 0, "4: the saver's thread saves the full archive");
        a.close();
        saver_thread.join();
        each_once(hs, 1, "4 saver");
        balanced("4: saver thread");
    }

    // the folder: a leftover .tmp removed, an unreadable archive skipped and logged, other files and folders left alone
    reset_world();
    {
        dirs.insert(kKey);
        files[kKey + "/run-1-1-0.metallib"] = "5,";
        files[kKey + "/run-1-1-1.metallib.tmp"] = "partial";
        files[kKey + "/run-1-1-2.metallib"] = "bad";
        files[kKey + "/notes.txt"] = "x";
        files[kDir + "/24A1-Other_GPU/run-9-9-0.metallib"] = "1,";
        ma::Archives a;
        expect(begin(a), "the folder: on");
        expect(files.count(kKey + "/run-1-1-1.metallib.tmp") == 0, "the folder: a leftover .tmp is removed");
        expect(logged("vk: Metal binary archives: " + kKey + "/run-1-1-2.metallib is not used: made-up: not an archive") == 1,
               "the folder: an unreadable archive is logged");
        expect(logged("1 from earlier starts (0 MB, some not used: see above)") == 1, "the folder: the readable one is kept");
        expect(opens_from_file == 2, "the folder: only this machine's archives are opened");
        expect(files.count(kKey + "/notes.txt") && files.count(kDir + "/24A1-Other_GPU/run-9-9-0.metallib"),
               "the folder: other files and folders are left alone");
        a.close();
    }

    // another start's save under way: its .tmp (its pid running) left alone, one whose writer is gone removed (BeanBot F7)
    reset_world();
    {
        dirs.insert(kKey);
        files[kKey + "/run-5-4242-0.metallib.tmp"] = "partial";
        files[kKey + "/run-5-4243-0.metallib.tmp"] = "partial";
        files[kKey + "/run-5-4242.2-1.metallib.tmp"] = "partial";
        ma::Archives a;
        expect(begin(a), "a running writer: on");
        expect(files.count(kKey + "/run-5-4242-0.metallib.tmp") == 1 && files.count(kKey + "/run-5-4242.2-1.metallib.tmp") == 1,
               "a running writer: its .tmp is removed");
        expect(files.count(kKey + "/run-5-4243-0.metallib.tmp") == 0, "a running writer: a gone writer's .tmp is kept");
        a.close();
    }

    // the retention bounds (BeanBot F8): the newest archives kept up to kKeepBytes and kKeepFiles, the oldest removed, unopened
    reset_world();
    {
        dirs.insert(kKey);
        bytes_per_key = ma::kKeepBytes / 3;   // (each archive a third of the bound: three fit)
        for (int t = 10; t < 15; t++) files[kKey + "/run-" + std::to_string(t) + "-1-0.metallib"] = "1,";
        // (files this code did not name, in a configured folder: never removed or opened, BeanBot's review of 7bc4aa304)
        files[kKey + "/zz-mine.metallib"] = "1,";
        files[kKey + "/zz-mine.metallib.tmp"] = "1,";
        files[kKey + "/run-backup.metallib"] = "1,";   // (run- names this code never makes, BeanBot F7 on b49264b33)
        files[kKey + "/run-backup.metallib.tmp"] = "1,";
        files[kKey + "/run-1-2-3.metallib.old"] = "1,";
        ma::Archives a;
        expect(begin(a), "retention: on");
        expect(files.count(kKey + "/zz-mine.metallib") && files.count(kKey + "/zz-mine.metallib.tmp") &&
                   files.count(kKey + "/run-backup.metallib") && files.count(kKey + "/run-backup.metallib.tmp") &&
                   files.count(kKey + "/run-1-2-3.metallib.old"),
               "retention: a file this code did not name was removed");
        expect(files.count(kKey + "/run-10-1-0.metallib") == 0 && files.count(kKey + "/run-11-1-0.metallib") == 0,
               "retention: the oldest past the bytes bound are kept");
        expect(files.count(kKey + "/run-12-1-0.metallib") && files.count(kKey + "/run-13-1-0.metallib") &&
                   files.count(kKey + "/run-14-1-0.metallib") && opens_from_file == 3,
               "retention: the newest are not the ones opened");
        expect(logged("2 of the oldest removed") == 1, "retention: not logged");
        a.close();
    }
    reset_world();
    {
        dirs.insert(kKey);
        for (size_t t = 0; t < ma::kKeepFiles + 4; t++) files[kKey + "/run-" + std::to_string(1000 + t) + "-1-0.metallib"] = "1,";
        ma::Archives a;
        expect(begin(a), "retention by count: on");
        expect(opens_from_file == (int)ma::kKeepFiles && files.count(kKey + "/run-1000-1-0.metallib") == 0 &&
                   files.count(kKey + "/run-" + std::to_string(1000 + ma::kKeepFiles + 3) + "-1-0.metallib") == 1,
               "retention by count: not the newest kKeepFiles");
        a.close();
    }

    // two at once: two run archives; one still compiling at the close is saved when it ends
    reset_world();
    {
        ma::Archives a;
        begin(a);
        threaded = true;
        { std::lock_guard<std::mutex> g(gate_mutex); gate_closed = true; in_add = 0; }
        auto hs = ask_kind(a, ma::kCompute, 1, 2);
        {
            std::unique_lock<std::mutex> g(gate_mutex);
            expect(gate_cv.wait_for(g, std::chrono::seconds(10), [] { return in_add == 2; }), "two at once: both are in their add");
            gate_closed = false;
            gate_cv.notify_all();
        }
        join_jobs();
        each_once(hs, 1, "two at once");
        a.close();
        expect(run_files().size() == 2, "two at once: two run archives, each saved");
        balanced("two at once");
    }
    reset_world();
    {
        ma::Archives a;
        begin(a);
        threaded = true;
        { std::lock_guard<std::mutex> g(gate_mutex); gate_closed = true; in_add = 0; }
        auto hs = ask(a, 1, 1);
        {
            std::unique_lock<std::mutex> g(gate_mutex);
            gate_cv.wait_for(g, std::chrono::seconds(10), [] { return in_add == 1; });
        }
        a.close();
        expect(logged("0 run archives saved once each (0 MB), 0 saves failed, 0 archives let go unsaved (0 pipelines) in " + kKey +
                      "; 1 still compiling at the close") == 1,
               "busy at the close: counted");
        { std::lock_guard<std::mutex> g(gate_mutex); gate_closed = false; gate_cv.notify_all(); }
        join_jobs();
        each_once(hs, 1, "busy at the close");
        expect(run_files().size() == 1 && staging_folders() == 0, "busy at the close: saved when its compile ends, its staging removed");
        balanced("busy at the close");
    }
@@MAC@@
    if (!failures) std::puts("PASS: RX_VK_METAL_ARCHIVE_DIR: found pipelines are not compiled, new ones are added once and each run "
                             "archive saved once by one gated saver, a failed save let go after two, Metal's staging removed; every "
                             "refusal and failure leaves MoltenVK's call, each handler called once, nothing leaked");
    return failures != 0;
}
'''

# The Objective-C binding (macOS only): made-up classes registered with libobjc, no Metal loaded
MAC = r'''
    {
        reset_world();
        std::string dir = mac_dir();
        setenv(ma::kSwitch, dir.c_str(), 1);
        mac_archiver = mac_dir();
        for (int inherited = 0; inherited < 2; inherited++) {
            mac_reset();
            const size_t objects_before = mac_live_objects();
            void* device = mac_device(inherited);
            std::string why;
            void* objc = dlopen(ma::kObjc, RTLD_NOW | RTLD_LOCAL);
            void* cf = dlopen(ma::kCoreFoundation, RTLD_NOW | RTLD_LOCAL);
            expect(ma::mac::load(objc, cf, nullptr, device, &why), "mac: the runtime's calls are found");
            ma::mac::rt.archive_descriptor = (void*)objc_getClass("FakeArchiveDescriptor");   // (made up: no Metal here)
            ma::mac::rt.archiver_path = &mac_archiver_path;
            ma::Archives& first = *new ma::Archives;   // (never destroyed, as the renderer's: its saver's thread may outlive a close)
            ma::mac::live = &first;
            logs.clear();
            const bool on = first.start(ma::mac::calls(), fake_gate, device, logf);
            if (!on) dump_logs();
            expect(on, inherited ? "mac: on (inherited methods)" : "mac: on (the class's own methods)");
            pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);   // (as a precompile worker behind the game)
            mac_compute(device, 1);
            pthread_set_qos_class_self_np(QOS_CLASS_DEFAULT, 0);
            mac_render(device, 2);
            mac_wait(2);
            expect(mac_handled[1] == 1 && mac_handled[2] == 1, "mac: each block called once");
            expect(mac_adds == 2 && mac_originals == 0, "mac: added to a run archive, not compiled by the original method");
            expect(mac_qos[1] == QOS_CLASS_UTILITY && mac_qos[2] == QOS_CLASS_DEFAULT, "mac: each job compiles at its requester's QoS class");
            expect(mac_staging_dirs() == 2, "mac: each run archive's staging folder (getArchiveIDWithError:) is made at its open");
            first.close();
            const size_t saved = mac_saved(dir);
            expect(saved == 2, "mac: the close saves the compute and the render run archive");
            expect(mac_staging_dirs() == 0, "mac: their staging folders are removed after the saves");
            // the next start (the calls replaced already): both found
            mac_reset_counts();
            ma::Archives& next = *new ma::Archives;
            ma::mac::live = &next;
            expect(next.start(ma::mac::calls(), fake_gate, device, logf), "mac: the next start is on");
            mac_compute(device, 1);
            mac_render(device, 2);
            mac_wait(2);
            expect(mac_handled[1] == 1 && mac_handled[2] == 1 && mac_adds == 0 && mac_originals == 0,
                   "mac: the next start finds both in the saved archives");
            // a failing add: the original method makes it, its block called once
            mac_reset_counts();
            mac_fail_add = true;
            mac_compute(device, 3);
            mac_render(device, 4);
            mac_wait(2);
            expect(mac_originals == 2 && mac_handled[3] == 1 && mac_handled[4] == 1, "mac: a failing add goes to the original method");
            mac_fail_add = false;
            // a full run archive saved by the saver's own thread, at utility QoS, its staging removed
            mac_reset_counts();
            for (int k = 0; k < (int)(ma::kRunBytes / ma::kGuess); k++) {   // (one after another: all into one run archive)
                mac_compute(device, 100 + k);
                mac_settle();
            }
            for (int i = 0; i < 400 && mac_saved(dir) < saved + 1; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            expect(mac_saved(dir) == saved + 1 && mac_save_qos == QOS_CLASS_UTILITY, "mac: the saver's thread saves the full one at utility QoS");
            next.close();
            expect(mac_staging_dirs() == 0, "mac: no staging folder is left");
            expect(mac_live_objects() == objects_before + saved,
                   "mac: every descriptor, archive and pipeline is released but the archives the next start keeps");
            remove_tree(dir);
            mkdir(dir.c_str(), 0700);
        }
        unsetenv(ma::kSwitch);
        rmdir(dir.c_str());
        remove_tree(mac_archiver);
    }
'''

MAC_HELPERS = r'''
#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <CoreFoundation/CoreFoundation.h>
#include <ftw.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <sys/stat.h>
#include <unistd.h>

// made-up Metal classes: a device (with its own methods, or a subclass inheriting them), descriptors, archives, pipelines
static std::mutex mac_m;
static std::map<void*, int> mac_desc_key;            // (descriptor -> pipeline key)
static std::map<void*, void*> mac_desc_archives;     // (descriptor -> its NSArray, retained)
static std::map<void*, std::set<int>> mac_archive;   // (archive -> keys)
static std::map<void*, std::string> mac_url;          // (archive descriptor -> path)
static std::map<void*, CFStringRef> mac_archive_id;  // (archive -> its staging folder's path, as getArchiveIDWithError: gives it)
static std::set<void*> mac_objects;
static std::map<int, int> mac_handled;
static std::map<int, qos_class_t> mac_qos;           // (key -> the QoS class its add ran at)
static qos_class_t mac_save_qos = QOS_CLASS_UNSPECIFIED;
static int mac_adds, mac_originals, mac_ids, mac_transient;
static bool mac_fail_add;
static std::string mac_archiver;

static void* mac_archiver_path() {
    static CFStringRef s = nullptr;
    if (!s) s = CFStringCreateWithCString(nullptr, mac_archiver.c_str(), kCFStringEncodingUTF8);
    return (void*)s;
}
static id mac_new(const char* cls) {
    id o = ((id (*)(id, SEL))objc_msgSend)(((id (*)(id, SEL))objc_msgSend)((id)objc_getClass(cls), sel_registerName("alloc")),
                                           sel_registerName("init"));
    std::lock_guard<std::mutex> l(mac_m);
    mac_objects.insert(o);
    mac_transient += !std::strcmp(cls, "FakeDescriptor") || !std::strcmp(cls, "FakePipeline");
    return o;
}
static void mac_dealloc(id self, SEL) {
    {
        std::lock_guard<std::mutex> l(mac_m);
        mac_objects.erase(self);
        const char* name = object_getClassName(self);
        mac_transient -= !std::strcmp(name, "FakeDescriptor") || !std::strcmp(name, "FakePipeline");
        mac_desc_key.erase(self);
        mac_archive.erase(self);
        mac_url.erase(self);
        auto it = mac_desc_archives.find(self);
        if (it != mac_desc_archives.end()) { if (it->second) CFRelease(it->second); mac_desc_archives.erase(it); }
        auto id_it = mac_archive_id.find(self);
        if (id_it != mac_archive_id.end()) { CFRelease(id_it->second); mac_archive_id.erase(id_it); }
    }
    struct objc_super s = {self, class_getSuperclass(object_getClass(self))};
    ((void (*)(struct objc_super*, SEL))objc_msgSendSuper)(&s, sel_registerName("dealloc"));
}
static id desc_copy(id self, SEL) {
    id d = mac_new(object_getClassName(self));
    std::lock_guard<std::mutex> l(mac_m);
    mac_desc_key[d] = mac_desc_key[self];
    void* a = mac_desc_archives[self];
    mac_desc_archives[d] = a ? (void*)CFRetain(a) : nullptr;
    return d;
}
static id desc_archives(id self, SEL) { std::lock_guard<std::mutex> l(mac_m); return (id)mac_desc_archives[self]; }
static void desc_set_archives(id self, SEL, id array) {
    std::lock_guard<std::mutex> l(mac_m);
    void*& slot = mac_desc_archives[self];
    if (slot) CFRelease(slot);
    slot = array ? (void*)CFArrayCreateCopy(nullptr, (CFArrayRef)array) : nullptr;
}
static id desc_fragment(id self, SEL) { return self; }   // (every made-up render pipeline has a fragment function)
static void archive_desc_set_url(id self, SEL, id url) {
    char path[1024] = {};
    CFURLGetFileSystemRepresentation((CFURLRef)url, true, (UInt8*)path, sizeof path);
    std::lock_guard<std::mutex> l(mac_m);
    mac_url[self] = path;
}
static id device_new_archive(id, SEL, id d, id* error) {
    std::string path;
    {
        std::lock_guard<std::mutex> l(mac_m);
        auto it = mac_url.find(d);
        if (it != mac_url.end()) path = it->second;
    }
    std::set<int> keys;
    if (!path.empty()) {
        FILE* f = std::fopen(path.c_str(), "r");
        if (!f) { if (error) *error = nil; return nil; }
        int k;
        while (std::fscanf(f, "%d,", &k) == 1) keys.insert(k);
        std::fclose(f);
    }
    id a = mac_new("FakeArchive");
    std::lock_guard<std::mutex> l(mac_m);
    mac_archive[a] = keys;
    return a;
}
// getArchiveIDWithError: the archive's staging folder in Metal's archiver folder, made when it has none (+0, as Metal's)
static id archive_id(id self, SEL, id* error) {
    if (error) *error = nil;
    std::lock_guard<std::mutex> l(mac_m);
    auto it = mac_archive_id.find(self);
    if (it != mac_archive_id.end()) return (id)it->second;
    const std::string folder = mac_archiver + "/gpuarchiver-" + std::to_string(mac_ids++);
    mkdir(folder.c_str(), 0700);
    if (FILE* f = std::fopen((folder + "/PersistentState").c_str(), "w")) { std::fputs("ps", f); std::fclose(f); }
    CFStringRef s = CFStringCreateWithCString(nullptr, folder.c_str(), kCFStringEncodingUTF8);
    mac_archive_id[self] = s;
    return (id)s;
}
static BOOL archive_add(id self, SEL, id desc, id* error) {
    if (error) *error = nil;
    std::lock_guard<std::mutex> l(mac_m);
    mac_adds++;
    mac_qos[mac_desc_key[desc]] = qos_class_self();
    if (mac_fail_add) return NO;
    mac_archive[self].insert(mac_desc_key[desc]);
    return YES;
}
static BOOL archive_serialize(id self, SEL, id url, id* error) {
    if (error) *error = nil;
    char path[1024] = {};
    CFURLGetFileSystemRepresentation((CFURLRef)url, true, (UInt8*)path, sizeof path);
    std::lock_guard<std::mutex> l(mac_m);
    mac_save_qos = qos_class_self();
    FILE* f = std::fopen(path, "w");
    if (!f) return NO;
    for (int k : mac_archive[self]) std::fprintf(f, "%d,", k);
    std::fclose(f);
    auto it = mac_archive_id.find(self);   // (Metal hands the writer over and forgets it: the folder stays, packed)
    if (it != mac_archive_id.end()) {
        char folder[1024] = {};
        CFStringGetCString(it->second, folder, sizeof folder, kCFStringEncodingUTF8);
        if (FILE* p = std::fopen((std::string(folder) + "/default.metallib").c_str(), "w")) { std::fputs("packed", p); std::fclose(p); }
        CFRelease(it->second);
        mac_archive_id.erase(it);
    }
    return YES;
}
static id device_make(id, SEL, id desc, unsigned long options, id* reflection, id* error) {
    if (reflection) *reflection = nil;
    if (error) *error = nil;
    expect((options & 4) != 0, "mac: made from the archives only with FailOnBinaryArchiveMiss");
    int key;
    CFArrayRef list;
    {
        std::lock_guard<std::mutex> l(mac_m);
        key = mac_desc_key[desc];
        list = (CFArrayRef)mac_desc_archives[desc];
    }
    for (CFIndex i = 0; list && i < CFArrayGetCount(list); i++) {
        void* a = (void*)CFArrayGetValueAtIndex(list, i);
        bool has;
        {
            std::lock_guard<std::mutex> l(mac_m);
            has = mac_archive[a].count(key) > 0;
        }
        if (has) {
            id p = mac_new("FakePipeline");
            std::lock_guard<std::mutex> l(mac_m);
            mac_desc_key[p] = key;
            return p;
        }
    }
    return nil;
}
static void device_compute_async(id, SEL, id desc, unsigned long, void (^handler)(id, id, id)) {
    id p = mac_new("FakePipeline");
    {
        std::lock_guard<std::mutex> l(mac_m);
        mac_originals++;
        mac_desc_key[p] = mac_desc_key[desc];
    }
    handler(p, nil, nil);
    ((void (*)(id, SEL))objc_msgSend)(p, sel_registerName("release"));
}
static void device_render_async(id, SEL, id desc, void (^handler)(id, id)) {
    id p = mac_new("FakePipeline");
    {
        std::lock_guard<std::mutex> l(mac_m);
        mac_originals++;
        mac_desc_key[p] = mac_desc_key[desc];
    }
    handler(p, nil);
    ((void (*)(id, SEL))objc_msgSend)(p, sel_registerName("release"));
}
static id device_name(id, SEL) { return (id)CFSTR("Fake GPU"); }

static Class mac_class(const char* name, Class super) {
    Class c = objc_allocateClassPair(super, name, 0);
    class_addMethod(c, sel_registerName("dealloc"), (IMP)mac_dealloc, "v@:");
    return c;
}
static void mac_classes() {
    static bool done = false;
    if (done) return;
    done = true;
    Class root = objc_getClass("NSObject");
    Class desc = mac_class("FakeDescriptor", root);
    class_addMethod(desc, sel_registerName("copy"), (IMP)desc_copy, "@@:");
    class_addMethod(desc, sel_registerName("binaryArchives"), (IMP)desc_archives, "@@:");
    class_addMethod(desc, sel_registerName("setBinaryArchives:"), (IMP)desc_set_archives, "v@:@");
    class_addMethod(desc, sel_registerName("fragmentFunction"), (IMP)desc_fragment, "@@:");
    objc_registerClassPair(desc);
    Class ad = mac_class("FakeArchiveDescriptor", root);
    class_addMethod(ad, sel_registerName("setUrl:"), (IMP)archive_desc_set_url, "v@:@");
    objc_registerClassPair(ad);
    Class ar = mac_class("FakeArchive", root);
    class_addMethod(ar, sel_registerName("addComputePipelineFunctionsWithDescriptor:error:"), (IMP)archive_add, "B@:@^@");
    class_addMethod(ar, sel_registerName("addRenderPipelineFunctionsWithDescriptor:error:"), (IMP)archive_add, "B@:@^@");
    class_addMethod(ar, sel_registerName("serializeToURL:error:"), (IMP)archive_serialize, "B@:@^@");
    class_addMethod(ar, sel_registerName("getArchiveIDWithError:"), (IMP)archive_id, "@@:^@");
    objc_registerClassPair(ar);
    objc_registerClassPair(mac_class("FakePipeline", root));
    for (int inherited = 0; inherited < 2; inherited++) {
        Class dev = mac_class(inherited ? "FakeDeviceBase" : "FakeDevice", root);
        class_addMethod(dev, sel_registerName("newComputePipelineStateWithDescriptor:options:completionHandler:"),
                        (IMP)device_compute_async, "v@:@Q@?");
        class_addMethod(dev, sel_registerName("newRenderPipelineStateWithDescriptor:completionHandler:"), (IMP)device_render_async,
                        "v@:@@?");
        class_addMethod(dev, sel_registerName("newComputePipelineStateWithDescriptor:options:reflection:error:"), (IMP)device_make,
                        "@@:@Q^@^@");
        class_addMethod(dev, sel_registerName("newRenderPipelineStateWithDescriptor:options:reflection:error:"), (IMP)device_make,
                        "@@:@Q^@^@");
        class_addMethod(dev, sel_registerName("newBinaryArchiveWithDescriptor:error:"), (IMP)device_new_archive, "@@:@^@");
        class_addMethod(dev, sel_registerName("name"), (IMP)device_name, "@@:");
        objc_registerClassPair(dev);
        if (inherited) objc_registerClassPair(mac_class("FakeDevice2", dev));
    }
}
static void* mac_device(int inherited) {
    mac_classes();
    static void* devices[2] = {};
    if (!devices[inherited]) {
        devices[inherited] = mac_new(inherited ? "FakeDevice2" : "FakeDevice");
        std::lock_guard<std::mutex> l(mac_m);
        mac_objects.erase(devices[inherited]);   // (kept, like Metal's device)
    }
    return devices[inherited];
}
static void mac_reset_counts() {
    std::lock_guard<std::mutex> l(mac_m);
    mac_handled.clear();
    mac_qos.clear();
    mac_adds = mac_originals = 0;
}
static void mac_reset() { mac_reset_counts(); mac_fail_add = false; }
static void mac_call(void* device, int key, bool compute) {
    id d = mac_new("FakeDescriptor");
    {
        std::lock_guard<std::mutex> l(mac_m);
        mac_desc_key[d] = key;
    }
    if (compute) {
        void (^h)(id, id, id) = ^(id p, id, id err) {
            std::lock_guard<std::mutex> l(mac_m);
            expect(p && !err && mac_desc_key[p] == key, "mac: the compute block gets its pipeline and no error");
            mac_handled[key]++;
        };
        ((void (*)(id, SEL, id, unsigned long, id))objc_msgSend)((id)device,
            sel_registerName("newComputePipelineStateWithDescriptor:options:completionHandler:"), d, 0, (id)(void*)h);
    } else {
        void (^h)(id, id) = ^(id p, id err) {
            std::lock_guard<std::mutex> l(mac_m);
            expect(p && !err && mac_desc_key[p] == key, "mac: the render block gets its pipeline and no error");
            mac_handled[key]++;
        };
        ((void (*)(id, SEL, id, id))objc_msgSend)((id)device, sel_registerName("newRenderPipelineStateWithDescriptor:completionHandler:"),
                                                  d, (id)(void*)h);
    }
    ((void (*)(id, SEL))objc_msgSend)(d, sel_registerName("release"));   // (MoltenVK lets its descriptor go at once)
}
static void mac_compute(void* device, int key) { mac_call(device, key, true); }
static void mac_render(void* device, int key) { mac_call(device, key, false); }
static void mac_wait(int n) {
    for (int i = 0; i < 2000; i++) {
        {
            std::lock_guard<std::mutex> l(mac_m);
            int done = 0;
            for (auto& h : mac_handled) done += h.second;
            if (done >= n) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // (the jobs' releases after the blocks)
}
static size_t mac_live_objects() { std::lock_guard<std::mutex> l(mac_m); return mac_objects.size(); }
// (a job's end: its descriptor copies and pipelines are released after it gave its run archive back)
static void mac_settle() {
    for (int i = 0; i < 200000; i++) {
        {
            std::lock_guard<std::mutex> l(mac_m);
            if (!mac_transient) return;
        }
        std::this_thread::yield();
    }
    expect(false, "mac: a job ends");
}
// (the run archives saved under <dir>/<build>-<GPU>/)
static size_t mac_saved(const std::string& dir) {
    size_t n = 0;
    if (DIR* top = opendir(dir.c_str())) {
        while (dirent* e = readdir(top)) {
            if (e->d_name[0] == '.') continue;
            if (DIR* sub = opendir((dir + "/" + e->d_name).c_str())) {
                while (dirent* f = readdir(sub)) {
                    const std::string name = f->d_name;
                    n += name.size() > 9 && name.compare(name.size() - 9, 9, ".metallib") == 0;
                }
                closedir(sub);
            }
        }
        closedir(top);
    }
    return n;
}
static size_t mac_staging_dirs() {
    size_t n = 0;
    if (DIR* d = opendir(mac_archiver.c_str())) {
        while (dirent* e = readdir(d)) n += std::strncmp(e->d_name, "gpuarchiver-", 12) == 0;
        closedir(d);
    }
    return n;
}
static std::string mac_dir() {
    char t[] = "/private/tmp/metal-archive-XXXXXX";
    return mkdtemp(t);
}
static void remove_tree(const std::string& dir) {
    nftw(dir.c_str(), [](const char* p, const struct stat*, int, struct FTW*) { return ::remove(p); }, 16, FTW_DEPTH | FTW_PHYS);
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
    darwin = sys.platform == "darwin"
    fixture = FIXTURE.replace("@@MAC@@", MAC if darwin else "")
    if darwin:
        fixture = fixture.replace("@@MAC_HELPERS@@", MAC_HELPERS)
    else:
        fixture = fixture.replace("@@MAC_HELPERS@@", "")
    with tempfile.TemporaryDirectory(prefix="metal-archive-") as folder:
        tmp = Path(folder)
        src, exe = tmp / "fixture.cpp", tmp / "fixture"
        src.write_text(fixture, encoding="utf-8")
        command = [args.cxx, "-std=c++20", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                   "-Wno-missing-field-initializers", "-I" + str(root / "gpu/vk"), str(src), "-o", str(exe)]
        if sys.platform != "win32":
            command.append("-pthread")
        if darwin:
            command += ["-mmacosx-version-min=14.4", "-fblocks", "-lobjc", "-framework", "CoreFoundation", "-framework", "Foundation"]
        r = subprocess.run(command, capture_output=True, text=True, timeout=300)
        if r.returncode:
            print(r.stdout + r.stderr)
            raise SystemExit("FAIL: the fixture did not build")
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=180)
        print(r.stdout, end="")
        if r.returncode:
            print(r.stderr, end="")
            raise SystemExit("FAIL: the fixture reported failures")
    print("ok: source: macOS only, begun after create_device and the Metal cache check with the renderer's gate, closed after the "
          "pipeline cache's save, the docs row" + ("; the Objective-C binding against made-up classes" if darwin else ""))


if __name__ == "__main__":
    main()
