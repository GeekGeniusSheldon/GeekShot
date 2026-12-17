// (longshot) macOS: MoltenVK's pipelines kept in Metal binary archives in a folder the caller chooses (RX_VK_METAL_ARCHIVE_DIR;
// unset, ~/.cache/longshot/metal-archive: folder() below),
// so that a warm start compiles no pipeline an earlier start compiled. Apart from Vulkan, so that tests/test_metal_archive.py
// can run it with made-up Metal calls.
//
// Why: Metal's own shader cache (RX_VK_METAL_CACHE_DIR, darwin_metal_cache.h) is two files, functions.data and libraries.data,
// each capped at about 1 GiB; MTL_SHADER_CACHE_SIZE and FS_CACHE_SIZE can only lower that (public developer notes). The game
// needs more than that: on an M4 Max (macOS 26.7.1 25G241, MoltenVK 1.4.2) every run since #17 left both files at the same
// sizes, a warm start stopped writing them within a minute of the hand-off at the latest and kept nothing it compiled later,
// so the large compute programs, compiled last, were compiled again on every start (reports/2026-11-15-metal-cache-cap.md).
//
// A binary archive (MTLBinaryArchive, public since macOS 11) is a file of compiled pipelines that the app owns, with no size
// limit (WWDC20 10615), looked up through a descriptor's binaryArchives and written with serializeToURL:. MoltenVK 1.4.2 makes
// none, so this file adds them beneath it: on the class of Metal's device it replaces the two calls with which MoltenVK makes
// every pipeline, newComputePipelineStateWithDescriptor:options:completionHandler: and
// newRenderPipelineStateWithDescriptor:completionHandler: (MVKPipeline.mm). MoltenVK makes them inside @synchronized(device),
// so the replacement only copies the descriptor and returns; on a thread of its own, at the requester's QoS class, it then:
//   1. looks the pipeline up in the archives earlier starts saved, with MTLPipelineOptionFailOnBinaryArchiveMiss (no compile),
//      and hands what it finds to MoltenVK's completion handler;
//   2. otherwise, until the game shows its first frame, adds it to a run archive that only this thread uses meanwhile (the one
//      compile) and makes it from there; in play pipelines are only looked up;
//   3. if any of that fails, makes the call MoltenVK made, unchanged: the pipeline is compiled as without the switch.
// MoltenVK's handler is called exactly once either way, so no pipeline is left out. An archive serves one GPU and one macOS
// build: they live in <folder>/<macOS build>-<GPU name>/, so another machine or a system update starts with none. Not kept
// here: the libraries (MSL to AIR, which MoltenVK compiles before the pipeline call) stay in Metal's library cache.
//
// Saves (reports/2026-11-14-device-lost-21.md, run #21: 1,042 saves of 42 archives, each a whole rewrite, 12 GB of staging left):
// - a run archive takes pipelines until it is estimated at 64 MiB (each kind's bytes a pipeline as this start's saves of that
//   kind measured them, 64 KiB before the first), and is then saved once, serializeToURL: to a .tmp renamed in place, and let go;
//   the ones still taking pipelines when the game starts are saved at the close. At most 16 run archives take pipelines at once
//   (the precompile's 16 workers on an M4 Max) and those not saved yet hold an estimated 1 GiB at most; past either a pipeline
//   is compiled without them (counted at the close);
// - one saver thread, at utility QoS, saves them one at a time, never on a compile's own thread; it waits while a giant compile
//   is in flight (in play too, once the hand-off has closed the run archives: a crash in play would
//   lose them), unless the archives not saved yet hold an estimated 512 MiB or more; the close saves
//   the rest;
// - a save that fails is logged with Metal's reason and tried once more 5 s later; after two failures the archive is let go and
//   its pipelines are compiled again by the next start;
// - Metal stages each archive's code in a folder of its own, gpuarchiver-XXXXXX in MTLGetGPUArchiverCachePath() (the shader
//   cache folder when RX_VK_METAL_CACHE_DIR set it), and leaves it there after a save: run #21's saves left 1,042 of them,
//   12 GB. The archive names it (getArchiveIDWithError:, its path), and the saver removes it after the save;
// - at a start a .tmp whose writer (the pid in its name) no longer runs is removed, and the saved archives past 4 GiB or 96 files,
//   the oldest first, are removed before any is opened: each start can add more, and Metal holds several times their size;
// - render pipelines without a fragment function (a Vulkan pipeline without a fragment shader, or with rasterization off) go
//   to run archives of their own, so that a save Metal refuses with "expecting 'fragment' stage in pipeline no. N" (three
//   saves of run #21) loses none of the others: if such an archive is let go for that reason, they are compiled without the
//   archives for the rest of the start.
// Off (empty, 0, off, false or no), nothing is loaded, replaced or logged. Every refusal is logged and the start goes on as without the switch.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#if defined(__APPLE__)
#include <cerrno>
#include <cstdlib>
#include <ctime>
#include <dirent.h>
#include <dlfcn.h>
#include <ftw.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <removefile.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include "thread_stack.h"
#endif

namespace metal_archive {

constexpr const char* kSwitch = "RX_VK_METAL_ARCHIVE_DIR";
constexpr size_t kMaxPath = 1023;
constexpr uint64_t kFailOnMiss = uint64_t{1} << 2;   // (MTLPipelineOptionFailOnBinaryArchiveMiss)
constexpr uint64_t kRunBytes = uint64_t{64} << 20;   // (a run archive estimated this large takes no more pipelines: saved once)
constexpr uint64_t kGuess = uint64_t{64} << 10;      // (a pipeline's bytes until a save of its kind measured them: #21, 2.68 GB/~40k)
constexpr unsigned kOpen = 16;                       // (run archives taking pipelines at once, each from one job at a time)
constexpr uint64_t kHeld = uint64_t{1} << 30;        // (estimated bytes of the run archives not saved yet: none opens past it)
constexpr uint64_t kPress = kHeld / 2;               // (past it the saver saves while a giant compiles or in play too)
constexpr int kSaveTries = 2;                        // (saves of a run archive that fail before it is let go unsaved)
constexpr double kRetryAfter = 5.0;                  // (s from a failed save to its next try)
constexpr int kReasons = 3;                          // (pipelines compiled without the archives, logged as they happen)
constexpr uint64_t kKeepBytes = uint64_t{4} << 30;  // (saved archives kept across starts, the newest first: past it the oldest go.
                                                     // A whole game's are about 2.7 GB (#21); Metal held 42 GB for 6 GB of them, run #6)
constexpr size_t kKeepFiles = 96;                    // (and at most this many of them opened at a start)
constexpr int kGiveUp = 4;                           // (add-path failures, with none added yet, after which a start stops adding)

enum Kind { kCompute = 0, kRender = 1 };
// What a run archive holds: compute pipelines, render pipelines, and render pipelines without a fragment function
enum Class { kComputes = 0, kRenders = 1, kVertexOnly = 2, kClasses = 3 };
using Log = void (*)(const char* fmt, ...);

// The process's and Metal's calls, made up by the test. Metal's objects are opaque; a call that makes one returns it retained.
struct Calls {
    const char* (*env)(const char* name);
    bool (*is_dir)(const char* path);
    bool (*make_dir)(const char* path);                    // (one level)
    std::vector<std::string> (*list)(const char* dir);     // (the names in a folder)
    uint64_t (*size)(const char* path);                    // (a file's bytes; 0: none)
    bool (*rename)(const char* from, const char* to);
    bool (*remove)(const char* path);
    double (*now)();                                       // (seconds, steady)
    std::string (*stamp)();                                // (unique to this start: the run archives' names)
    void (*spawn)(void (*fn)(void*), void* arg);           // (fn(arg) on a thread of its own at the caller's QoS, not waited for)
    void (*saver)(void (*fn)(void*), void* arg);           // (fn(arg) on the saver's thread, at utility QoS, not waited for)
    std::string (*key)(void* device);                      // ("<macOS build>-<GPU name>", made fit for a folder name)
    void* (*open)(void* device, const char* path, std::string* why);   // (a binary archive from the file; null path: empty)
    bool (*add)(Kind kind, void* archive, void* desc, std::string* why);
    bool (*save)(void* archive, const char* path, std::string* why);
    void* (*make)(Kind kind, void* device, void* desc, uint64_t options, std::string* why);   // (the pipeline, synchronously)
    void (*original)(Kind kind, void* device, void* desc, uint64_t options, void* handler);  // (MoltenVK's call, as Metal makes it)
    void (*finish)(Kind kind, void* handler, void* pipeline);   // (MoltenVK's completion handler, with the pipeline, no error)
    void* (*copy)(Kind kind, void* desc);
    bool (*plain)(Kind kind, void* desc);                  // (no binary archives of its own)
    bool (*fragmentless)(void* desc);                      // (a render descriptor without a fragment function)
    void (*attach)(Kind kind, void* desc, void* const* archives, size_t count);   // (count 0: none)
    void* (*keep)(void* handler);                          // (Block_copy)
    void (*drop)(void* handler);                           // (Block_release)
    void (*release)(void* object);
    bool (*install)(std::string* why);                     // (the two calls replaced on the device's class)
    std::string (*archiver)();                             // (the folder Metal stages archives in: MTLGetGPUArchiverCachePath; "": unknown)
    std::string (*stage)(void* archive, std::string* why); // (the archive's staging folder, made if it has none: getArchiveIDWithError:)
    uint64_t (*tree_bytes)(const char* path);              // (the bytes of the files in a folder and below it)
    bool (*remove_tree)(const char* path);                 // (a folder and everything in it)
    bool (*running)(long long pid) = nullptr;              // (a process of that id runs: another start's save may be under way)
};

// What the renderer is doing, for the adds and the saver (vk_main.cpp)
struct Gate {
    unsigned (*giants)();   // (giant compiles in flight: precompile_handoff.h Board)
    bool (*in_play)();      // (the game has shown a frame: from then on pipelines are only looked up)
};

inline const char* kind_name(Kind k) { return k == kCompute ? "compute" : "render"; }
inline const char* class_name(Class c) {
    return c == kComputes ? "compute pipelines" : c == kRenders ? "render pipelines" : "render pipelines without a fragment function";
}
inline unsigned long long mb(uint64_t bytes) { return (unsigned long long)((bytes + (uint64_t{1} << 19)) >> 20); }

// The archives' folder: the switch's; unset, $XDG_CACHE_HOME/longshot/metal-archive (~/.cache/longshot/metal-archive without
// it, beside the shader store), made here when missing, since without archives every start compiles again what Metal's cache
// dropped (the Why above: 15 to 40 min a start on an M4 Max). Empty, 0, off, false or no: none (the archives off)
inline std::string folder(const Calls& c) {
    if (const char* s = c.env(kSwitch)) {
        for (const char* off : {"", "0", "off", "false", "no"})
            if (std::strcmp(s, off) == 0) return {};
        return s;
    }
    std::string base;
    if (const char* x = c.env("XDG_CACHE_HOME"); x && x[0] == '/') base = x;
    else if (const char* h = c.env("HOME"); h && h[0] == '/') base = std::string(h) + "/.cache";
    else return {};
    for (const char* part : {"", "/longshot", "/longshot/metal-archive"}) {
        const std::string p = base + part;
        if (!c.is_dir(p.c_str()) && !c.make_dir(p.c_str())) return {};
    }
    return base + "/longshot/metal-archive";
}

class Archives {
public:
    // After the device is made, before any pipeline: false (and nothing is replaced) when unset, refused or failing
    bool start(const Calls& c, const Gate& g, void* device, Log log) {
        const std::string where = folder(c);
        if (where.empty()) return false;   // (off, or no folder for the default: nothing is looked at, replaced or logged)
        const char* dir = where.c_str();
        c_ = c, gate_ = g, log_ = log;
        std::string why;
        if (dir[0] != '/' || std::strlen(dir) > kMaxPath) why = "is not an absolute path of at most 1023 bytes";
        else if (!c.is_dir(dir)) why = "is not an existing folder (whoever sets the switch makes it)";
        else if (!device) why = "has no Metal device to keep pipelines for";
        std::string key;
        if (why.empty() && (key = c.key(device)).empty()) why = "cannot name this macOS build and GPU";
        if (why.empty()) {
            dir_ = std::string(dir) + "/" + key;
            if (!c.is_dir(dir_.c_str()) && !c.make_dir(dir_.c_str())) why = "cannot have its folder " + key + " made";
        }
        if (why.empty()) {
            std::vector<std::string> names = c.list(dir_.c_str());
            // (the newest first, by their names' start time: those past the retention bounds are the oldest)
            std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) { return a > b; });
            uint64_t kept_on_disk = 0;
            size_t kept_files = 0, retired = 0;
            uint64_t retired_bytes = 0;
            for (const std::string& n : names) {
                const std::string path = dir_ + "/" + n;
                // (only the archives this code names, run-<time>-<pid>[.n]-<k>.metallib(.tmp): anything else in a configured
                // folder is left alone, never removed or counted)
                if (!own_name(n)) continue;
                if (ends(n, ".metallib.tmp")) {
                    // (a save cut short: the archive it was replacing is still there. One whose writer still runs is another
                    // start's save under way: left to it, whose rename would fail without it)
                    if (!tmp_writer_alive(c, n)) c.remove(path.c_str());
                    continue;
                }
                if (!ends(n, ".metallib")) continue;
                const uint64_t bytes = c.size(path.c_str());
                if (kept_files >= kKeepFiles || kept_on_disk + bytes > kKeepBytes) {   // (past the retention bounds: removed)
                    if (c.remove(path.c_str())) retired++, retired_bytes += bytes;
                    continue;
                }
                kept_files++, kept_on_disk += bytes;
                std::string w;
                if (void* a = c.open(device, path.c_str(), &w)) {
                    kept_.push_back(a);
                    kept_bytes_ += c.size(path.c_str());
                } else if (unused_++ < kReasons) {
                    log("vk: Metal binary archives: %s is not used: %s", path.c_str(), w.c_str());
                }
            }
            if (retired)
                log("vk: Metal binary archives: %zu of the oldest removed (%llu MB): the ones kept are at most %zu and %llu MB",
                    retired, mb(retired_bytes), kKeepFiles, mb(kKeepBytes));
            const std::string stamp = "run-" + c.stamp();
            run_ = stamp;
            for (int n = 2; std::any_of(names.begin(), names.end(), [&](const std::string& f) { return f.rfind(run_ + "-", 0) == 0; });
                 n++)
                run_ = stamp + "." + std::to_string(n);   // (never a name an earlier start's archive has)
            if (!c.install(&why) && why.empty()) why = "could not replace Metal's pipeline calls";
        }
        if (!why.empty()) {
            log("vk: %s NOT applied: %s %s; MoltenVK's pipelines are compiled as without it", kSwitch, dir, why.c_str());
            for (void* a : kept_) c.release(a);
            kept_.clear();
            return false;
        }
        archiver_ = c.archiver();
        kept_live_ = !kept_.empty();   // (nothing to look up without them)
        on_ = true;
        log("vk: Metal binary archives: %zu from earlier starts (%llu MB%s) in %s (%s): MoltenVK's pipelines are looked up there "
            "first, and until the game shows its first frame each one compiled is added to a run archive, saved once at %llu MB "
            "or at the close (at most %u taking pipelines, %llu MB not saved yet; one saver, waiting while a giant compiles or the "
            "game is in play below %llu MB), Metal's staging for it in %s removed after the save",
            kept_.size(), mb(kept_bytes_), unused_ ? ", some not used: see above" : "", dir_.c_str(), kSwitch, mb(kRunBytes), kOpen,
            mb(kHeld), mb(kPress), archiver_.empty() ? "(a folder Metal does not name)" : archiver_.c_str());
        c.saver(saver_main, this);
        return true;
    }

    // The replaced call: returns at once; MoltenVK's handler is called exactly once, here or on the job's thread
    void request(Kind k, void* device, void* desc, uint64_t options, void* handler) {
        void* work = nullptr;
        void* pristine = nullptr;
        bool asked = true;   // (as MoltenVK asked: off, closed, archives of its own, asked to fail on a miss, or no copy)
        if (on_ && !closed_.load() && !(options & kFailOnMiss) && c_.plain(k, desc)) {
            asked = false;
            if (kept_live_.load() || may_add()) {
                work = c_.copy(k, desc);
                pristine = work ? c_.copy(k, desc) : nullptr;
                asked = !pristine;
            }
        }
        if (!pristine) {
            if (work) c_.release(work);
            if (asked) passed_++;
            else if (gate_.in_play()) played_++, say_play();   // (in play with no archive of an earlier start: nothing to look up)
            else fallback_++;   // (the add path given up, and nothing to look up)
            c_.original(k, device, desc, options, handler);
            return;
        }
        c_.spawn(run_job, new Job{this, k, device, work, pristine, options, c_.keep(handler)});
    }

    // The saver's step, on its thread or the close's: the next run archive due saved, one at a time, when the renderer lets it
    // (closing: always). True when it saved one or tried
    bool service(bool closing = false) {
        std::lock_guard<std::mutex> one(save_mu_);
        Shard* s = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_);
            closing = closing || closed_.load();
            if (!may_add_locked() && !free_.empty()) {   // (no adds will come: the ones still open are due)
                due_.insert(due_.end(), free_.begin(), free_.end());
                free_.clear();
            }
            if (due_.empty()) return false;
            const bool pressed = held_locked() >= kPress;
            // (in play too: no pipeline is added then, and a start that ends without its close (a crash, device lost)
            // would lose them all, so its next start compiles them again)
            if (!closing && !pressed && gate_.giants() > 0) return false;
            const double now = c_.now();
            for (auto it = due_.begin(); it != due_.end(); ++it)
                if (closing || (*it)->retry_at <= now) {
                    s = *it;
                    due_.erase(it);
                    break;
                }
            if (!s) return false;
            if (pressed && !closing && (gate_.in_play() || gate_.giants() > 0) && !pressed_said_) {
                pressed_said_ = true;
                log_("vk: Metal binary archives: the run archives not saved yet hold about %llu MB (%llu or more): saved while a giant "
                     "compiles or the game is in play too",
                     mb(held_locked()), mb(kPress));
            }
        }
        const bool ok = save(*s);
        bool gone = ok || s->failures >= kSaveTries;
        {
            std::lock_guard<std::mutex> lock(m_);
            if (!gone) {
                s->retry_at = c_.now() + kRetryAfter;
                due_.push_back(s);
            } else {
                unsaved_[s->cls] -= s->pipelines;
                if (ok && s->pipelines) {
                    const uint64_t bytes = c_.size(s->path.c_str());
                    saved_bytes_[s->cls] += bytes, saved_pipelines_[s->cls] += s->pipelines, saved_++, saved_total_ += bytes;
                } else if (!ok) {
                    lost_++, lost_pipelines_ += s->pipelines;
                }
            }
        }
        if (gone) {
            c_.release(s->archive);
            delete s;
        }
        cv_.notify_all();
        return true;
    }

    // The close: no more adds; every run archive not in use saved here, one at a time; one still compiling is saved when it
    // ends, if the process lasts
    void close() {
        {
            std::lock_guard<std::mutex> lock(m_);
            if (!on_ || closed_.exchange(true)) return;
            due_.insert(due_.end(), free_.begin(), free_.end());
            free_.clear();
        }
        cv_.notify_all();
        while (service(true)) {
        }
        { std::lock_guard<std::mutex> one(save_mu_); }   // (a save the saver had begun ends first)
        // (the counters a late save updates under m_: a job still compiling can hand its run archive back and save it now)
        int still;
        uint64_t saved, saved_total, lost, lost_pipelines;
        {
            std::lock_guard<std::mutex> lock(m_);
            still = busy_;
            saved = saved_, saved_total = saved_total_, lost = lost_, lost_pipelines = lost_pipelines_;
        }
        log_("vk: Metal binary archives: %llu pipelines from the archives, %llu compiled and added, %llu compiled without them (%llu "
             "past the bounds, %llu after a failure, %llu missed in play), %llu in play with nothing to look up, %llu as MoltenVK "
             "asked; %llu run archives saved once each (%llu MB), %llu saves failed, %llu archives let go unsaved (%llu pipelines) "
             "in %s; %d still compiling at the close",
             (unsigned long long)found_.load(), (unsigned long long)added_.load(),
             (unsigned long long)(fallback_.load() + bounded_.load() + misses_in_play_.load()), (unsigned long long)bounded_.load(),
             (unsigned long long)fallback_.load(), (unsigned long long)misses_in_play_.load(), (unsigned long long)played_.load(),
             (unsigned long long)passed_.load(), (unsigned long long)saved, mb(saved_total), (unsigned long long)save_failed_.load(),
             (unsigned long long)lost, (unsigned long long)lost_pipelines, dir_.c_str(), still);
        log_("vk: Metal binary archives: time in all: %.1f s adding, %.1f s making from the run archives, %.1f s looking up, %.1f s "
             "saving; Metal's staging: %llu folders removed after the saves (%llu MB), %llu not named by Metal",
             ns_add_.load() / 1e9, ns_make_.load() / 1e9, ns_look_.load() / 1e9, ns_save_.load() / 1e9,
             (unsigned long long)staged_removed_.load(), mb(staged_bytes_.load()), (unsigned long long)unnamed_.load());
    }

    bool on() const { return on_; }

private:
    struct Shard {
        void* archive = nullptr;
        std::string path, staging;   // (staging: the folder Metal stages this archive's code in, "" when it named none)
        Class cls = kComputes;
        uint64_t pipelines = 0;      // (added: under m_)
        int failures = 0;            // (saves that failed)
        double retry_at = 0;
    };
    struct Job {
        Archives* self;
        Kind kind;
        void* device;
        void* work;       // (the copy that is looked up and added)
        void* pristine;   // (the copy as MoltenVK made it, for the call as without the switch)
        uint64_t options;
        void* handler;
    };

    // Whether a run archive's .tmp (run-<time>-<pid>[.n]-<k>.metallib.tmp, Calls::stamp's) has a writer still running: unknown
    // (no call for it, or no pid in its name) counts as gone
    static bool tmp_writer_alive(const Calls& c, const std::string& name) {
        if (!c.running || name.compare(0, 4, "run-") != 0) return false;
        size_t i = 4;
        while (i < name.size() && name[i] >= '0' && name[i] <= '9') i++;
        if (i == 4 || i >= name.size() || name[i] != '-') return false;
        long long pid = 0;
        const size_t from = ++i;
        while (i < name.size() && name[i] >= '0' && name[i] <= '9' && pid < (1ll << 40)) pid = pid * 10 + (name[i++] - '0');
        return i > from && pid > 0 && c.running(pid);
    }

    // Whether a name is one this code writes, exactly: run-<time>-<pid>[.<n>]-<k>.metallib, or that with .tmp (each part
    // decimal digits). Anything else in the folder (run-backup.metallib, a user's file) is never opened, counted or removed
    static bool own_name(const std::string& name) {
        size_t i = 0;
        const auto digits = [&] {
            const size_t from = i;
            while (i < name.size() && name[i] >= '0' && name[i] <= '9') i++;
            return i > from;
        };
        const auto lit = [&](const char* s) {
            const size_t n = std::strlen(s);
            if (name.compare(i, n, s) != 0) return false;
            i += n;
            return true;
        };
        if (!lit("run-") || !digits() || !lit("-") || !digits()) return false;
        if (i < name.size() && name[i] == '.' && i + 1 < name.size() && name[i + 1] >= '0' && name[i + 1] <= '9') {
            i++;
            digits();
        }
        if (!lit("-") || !digits() || !lit(".metallib")) return false;
        return i == name.size() || (lit(".tmp") && i == name.size());
    }

    static bool ends(const std::string& s, const char* tail) {
        const size_t n = std::strlen(tail);
        return s.size() > n && s.compare(s.size() - n, n, tail) == 0;
    }

    static void run_job(void* p) {
        Job* j = static_cast<Job*>(p);
        j->self->run(*j);
        delete j;
    }
    static void saver_main(void* p) { static_cast<Archives*>(p)->saver_loop(); }

    // The saver: saves what is due when the renderer lets it, then waits for a hand-over or the close (and polls: a giant's end
    // and the first frame come without a notice); ends at the close, which saves the rest itself
    void saver_loop() {
        for (;;) {
            if (!may_add()) say_play(), let_go_kept();
            while (!closed_.load() && service()) {
            }
            std::unique_lock<std::mutex> lock(m_);
            if (closed_.load()) return;
            cv_.wait_for(lock, std::chrono::milliseconds(250));
        }
    }

    double since(double t0) const { return c_.now() - t0; }
    static uint64_t ns(double s) { return s > 0 ? (uint64_t)(s * 1e9) : 0; }

    void run(Job& j) {
        std::string why;
        bool done = false;
        looking_++;
        if (kept_live_.load()) {   // 1. an earlier start's archive
            const double t0 = c_.now();
            c_.attach(j.kind, j.work, kept_.data(), kept_.size());
            if (void* p = c_.make(j.kind, j.device, j.work, j.options | kFailOnMiss, &why)) {
                c_.finish(j.kind, j.handler, p);
                c_.release(p);
                found_++;
                done = true;
            }
            ns_look_ += ns(since(t0));
        }
        looking_--;
        int counted = 0;   // (0: an add-path failure, 1: past the bounds, 2: in play)
        if (!done && may_add()) {   // 2. added to a run archive, made from there
            why.clear();
            const Class cls = j.kind == kCompute ? kComputes : c_.fragmentless(j.work) ? kVertexOnly : kRenders;
            const bool excluded = cls == kVertexOnly && !vertex_only_.load();   // (Metal could not pack them this start: save())
            Shard* s = excluded ? nullptr : take(j.device, cls, &why, &counted);
            if (excluded) why = "not added: Metal could not pack these in an archive this start", counted = 1;
            if (s) {
                c_.attach(j.kind, j.work, nullptr, 0);
                double t0 = c_.now();
                const bool ok = c_.add(j.kind, s->archive, j.work, &why);
                ns_add_ += ns(since(t0));
                if (ok) {
                    {
                        std::lock_guard<std::mutex> lock(m_);
                        s->pipelines++, unsaved_[cls]++;
                    }
                    c_.attach(j.kind, j.work, &s->archive, 1);
                    t0 = c_.now();
                    void* p = c_.make(j.kind, j.device, j.work, j.options | kFailOnMiss, &why);
                    ns_make_ += ns(since(t0));
                    if (p) {
                        c_.finish(j.kind, j.handler, p);   // (MoltenVK first, the archive's routing after)
                        c_.release(p);
                        added_++;
                        done = true;
                    } else {
                        why = "not found in its run archive after it was added: " + why;
                        stop_adding(misses_after_add_, "a pipeline just added to a run archive is not found there");
                    }
                } else {
                    why = "not added: " + why;
                    stop_adding(not_added_, "pipelines are not added to a run archive");
                }
                give(s);
            } else if (!counted) {
                why = "no run archive: " + why;
            }
        } else if (!done) {
            counted = 2;
            say_play();
        }
        if (!done) {   // 3. as without the switch
            if (counted == 2) {
                misses_in_play_++;
            } else if (counted == 1) {
                if (bounded_++ < kReasons)
                    log_("vk: Metal binary archives: a %s pipeline is compiled without them (%s)", kind_name(j.kind), why.c_str());
            } else {
                fallback_++;
                if (reasons_++ < kReasons)
                    log_("vk: Metal binary archives: a %s pipeline is compiled without them (%s)", kind_name(j.kind), why.c_str());
            }
            c_.original(j.kind, j.device, j.pristine, j.options, j.handler);
        }
        c_.release(j.work);
        c_.release(j.pristine);
        c_.drop(j.handler);
    }

    // Whether a pipeline missed now goes into a run archive: adding not given up, not closed, the game not in play yet
    bool may_add() const { return adding_.load() && !closed_.load() && !gate_.in_play(); }
    bool may_add_locked() const { return may_add(); }

    // Once, when pipelines are first only looked up because the game is in play
    void say_play() {
        if (!on_ || closed_.load() || !gate_.in_play() || play_said_.exchange(true)) return;
        std::lock_guard<std::mutex> lock(m_);
        uint64_t n = 0;
        for (int k = 0; k < kClasses; k++) n += unsaved_[k];
        log_("vk: Metal binary archives: the game is in play: pipelines are only looked up from now on; %zu run archives (%llu "
             "pipelines, about %llu MB) wait for their save",
             free_.size() + due_.size() + (size_t)busy_, (unsigned long long)n, mb(held_locked()));
    }

    // In play, the earlier starts' archives let go: Metal holds what it read of them in the process's memory (run #6: 42 GB at
    // the first frame with 88 of them, 6 GB on disk, against 11 GB with none), which in play pushed the Mac into swap and the
    // GPU to device lost. In play a pipeline not made yet is compiled as without the switch, as one past the archives was
    void let_go_kept() {
        if (!gate_.in_play() || !kept_live_.exchange(false)) return;
        while (looking_.load() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const size_t n = kept_.size();
        for (void* a : kept_) c_.release(a);
        kept_.clear();
        if (n) log_("vk: Metal binary archives: the game is in play: the %zu archives of earlier starts let go (%llu MB on disk), "
                    "their memory with them; pipelines not made yet are compiled as without them",
                    n, mb(kept_bytes_));
    }

    // The add path given up when it keeps failing before it ever worked: each failure there costs a compile of its own
    void stop_adding(std::atomic<int>& failures, const char* what) {
        if (++failures >= kGiveUp && added_.load() == 0 && adding_.exchange(false))
            log_("vk: Metal binary archives: %s (%d times, none added yet): this start adds no more, and compiles the rest as "
                 "without them",
                 what, kGiveUp);
    }

    // (under m_) A pipeline's bytes in a run archive of this class, as this start's saves measured them
    uint64_t mean_locked(Class c) const { return saved_pipelines_[c] ? std::max<uint64_t>(1, saved_bytes_[c] / saved_pipelines_[c]) : kGuess; }
    // (under m_) The estimated bytes of every run archive not saved yet
    uint64_t held_locked() const {
        uint64_t b = 0;
        for (int k = 0; k < kClasses; k++) b += unsaved_[k] * mean_locked((Class)k);
        return b;
    }

    // A run archive for one add: one of its class no job holds, or a new one within the bounds. counted: 1 when the bounds refuse
    Shard* take(void* device, Class cls, std::string* why, int* counted) {
        uint64_t made;
        {
            std::lock_guard<std::mutex> lock(m_);
            for (size_t i = free_.size(); i-- > 0;)
                if (free_[i]->cls == cls) {
                    Shard* s = free_[i];
                    free_.erase(free_.begin() + (std::ptrdiff_t)i);
                    busy_++;
                    return s;
                }
            const unsigned taking = (unsigned)(free_.size() + (size_t)busy_);
            const uint64_t held = held_locked();
            if (taking >= kOpen) {
                *why = std::to_string(taking) + " run archives take pipelines already (at most " + std::to_string(kOpen) + ")";
                *counted = 1;
                return nullptr;
            }
            if (held + mean_locked(cls) > kHeld) {
                *why = "the run archives not saved yet hold about " + std::to_string(mb(held)) + " MB (at most " +
                       std::to_string(mb(kHeld)) + ")";
                *counted = 1;
                cv_.notify_all();
                return nullptr;
            }
            busy_++;
            made = made_++;
        }
        void* a = c_.open(device, nullptr, why);
        if (!a) {
            std::lock_guard<std::mutex> lock(m_);
            busy_--;
            return nullptr;
        }
        Shard* s = new Shard;
        s->archive = a;
        s->cls = cls;
        s->path = dir_ + "/" + run_ + "-" + std::to_string(made) + ".metallib";
        s->staging = staging_of(a);   // (made now, the folder every add of it stages in: removed after its save)
        return s;
    }

    // A run archive back from a job: due for its save when estimated full, or when no adds will come; else open again
    void give(Shard* s) {
        bool closed;
        {
            std::lock_guard<std::mutex> lock(m_);
            busy_--;
            closed = closed_.load();
            if (closed || !may_add() || s->pipelines * mean_locked(s->cls) >= kRunBytes) due_.push_back(s);
            else free_.push_back(s);
        }
        cv_.notify_all();
        if (closed) service(true);   // (after the close: saved here, by its last job)
    }

    // The folder Metal stages an archive in, when it names one in its archiver folder (getArchiveIDWithError:); "" otherwise
    std::string staging_of(void* archive) {
        std::string why;
        std::string id = c_.stage ? c_.stage(archive, &why) : std::string();
        const std::string head = archiver_ + "/gpuarchiver-";
        if (!id.empty() && !archiver_.empty() && id.size() > head.size() && id.compare(0, head.size(), head) == 0 &&
            id.find('/', head.size()) == std::string::npos && c_.is_dir(id.c_str()))
            return id;
        unnamed_++;
        if (!unnamed_said_.exchange(true))
            log_("vk: Metal binary archives: Metal names no staging folder for a run archive (%s): its gpuarchiver-* folder in %s is "
                 "left as Metal leaves it",
                 id.empty() ? (why.empty() ? "no getArchiveIDWithError:" : why.c_str()) : ("not one: " + id).c_str(),
                 archiver_.empty() ? "Metal's archiver folder" : archiver_.c_str());
        return std::string();
    }

    // One save of a run archive (the saver's, or the close's): serialized to a .tmp renamed in place, Metal's staging for it
    // removed after; a failure logged with Metal's reason
    bool save(Shard& s) {
        if (!s.pipelines) {   // (all its adds failed: nothing to keep)
            remove_staging(s);
            return true;
        }
        if (s.failures) s.staging = staging_of(s.archive);   // (after a failed save, asked again: the folder this try stages in)
        const std::string tmp = s.path + ".tmp";
        std::string why;
        const double t0 = c_.now();
        bool ok = c_.save(s.archive, tmp.c_str(), &why);
        if (ok && !c_.rename(tmp.c_str(), s.path.c_str())) ok = false, why = "cannot be renamed to " + s.path;
        ns_save_ += ns(since(t0));
        remove_staging(s);   // (removed if it is still there; after a failed save it may already be gone)
        if (ok) return true;
        c_.remove(tmp.c_str());
        save_failed_++;
        const bool last = ++s.failures >= kSaveTries;
        log_("vk: Metal binary archives: %s (%llu %s) NOT saved, try %d of %d: %s; %s", s.path.c_str(), (unsigned long long)s.pipelines,
             class_name(s.cls), s.failures, kSaveTries, why.c_str(),
             last ? "let go: the next start compiles them again" : "tried again in 5 s");
        if (last && s.cls == kVertexOnly && why.find("' stage in pipeline no.") != std::string::npos && vertex_only_.exchange(false))
            log_("vk: Metal binary archives: Metal could not pack render pipelines without a fragment function (%s): the rest of "
                 "them are compiled without the archives this start",
                 why.c_str());
        return false;
    }

    void remove_staging(Shard& s) {
        if (s.staging.empty()) return;
        const uint64_t bytes = c_.tree_bytes(s.staging.c_str());
        if (c_.is_dir(s.staging.c_str()) && c_.remove_tree(s.staging.c_str())) staged_removed_++, staged_bytes_ += bytes;
        s.staging.clear();
    }

    Calls c_{};
    Gate gate_{};
    Log log_ = nullptr;
    bool on_ = false;
    std::string dir_, run_, archiver_;
    std::vector<void*> kept_;   // (earlier starts' archives: only looked up, until the game is in play: let_go_kept)
    std::atomic<bool> kept_live_{false};
    std::atomic<int> looking_{0};   // (jobs looking up kept_ now: let_go_kept waits for none)
    uint64_t kept_bytes_ = 0;
    int unused_ = 0;
    std::mutex m_;               // (the run archives' lists and counts)
    std::mutex save_mu_;         // (one save at a time)
    std::condition_variable cv_;
    std::vector<Shard*> free_;   // (run archives taking pipelines, no job holds them)
    std::deque<Shard*> due_;     // (run archives to save: estimated full, no adds to come, or a failed save's next try)
    int busy_ = 0;               // (run archives a job holds)
    uint64_t made_ = 0;
    uint64_t unsaved_[kClasses] = {};          // (pipelines in run archives not saved yet)
    uint64_t saved_bytes_[kClasses] = {}, saved_pipelines_[kClasses] = {};
    uint64_t saved_ = 0, saved_total_ = 0, lost_ = 0, lost_pipelines_ = 0;
    bool pressed_said_ = false;
    std::atomic<bool> closed_{false};
    std::atomic<int> reasons_{0};
    std::atomic<bool> adding_{true}, vertex_only_{true}, play_said_{false}, unnamed_said_{false};
    std::atomic<int> misses_after_add_{0}, not_added_{0};
    std::atomic<uint64_t> found_{0}, added_{0}, fallback_{0}, bounded_{0}, misses_in_play_{0}, played_{0}, passed_{0},
        save_failed_{0}, staged_removed_{0}, staged_bytes_{0}, unnamed_{0};
    std::atomic<uint64_t> ns_add_{0}, ns_make_{0}, ns_look_{0}, ns_save_{0};
};

#if defined(__APPLE__)
// The calls as macOS makes them: Objective-C through libobjc's C functions (objc_msgSend cast to each method's own type),
// NSURL and NSArray as their toll-free bridged CoreFoundation types, MoltenVK's completion handlers through the blocks ABI.
// Everything is looked up with dlopen/dlsym: no link to Metal, CoreFoundation or libobjc, no Objective-C source.
namespace mac {
struct Runtime {
    void* msg = nullptr;   // (objc_msgSend)
    void* (*sel)(const char*) = nullptr;
    void* (*cls)(const char*) = nullptr;
    void* (*class_of)(void*) = nullptr;
    void* (*method)(void*, void*) = nullptr;
    void* (*imp_of)(void*) = nullptr;
    void* (*set_imp)(void*, void*) = nullptr;
    const char* (*types)(void*) = nullptr;
    unsigned char (*add_method)(void*, void*, void*, const char*) = nullptr;
    int (*sync_enter)(void*) = nullptr;
    int (*sync_exit)(void*) = nullptr;
    void* (*pool_push)() = nullptr;
    void (*pool_pop)(void*) = nullptr;
    void* (*block_copy)(const void*) = nullptr;
    void (*block_release)(const void*) = nullptr;
    const void* (*url)(const void*, const unsigned char*, long, unsigned char) = nullptr;   // (CFURLCreateFromFileSystemRepresentation)
    const void* (*array)(const void*, const void**, long, const void*) = nullptr;           // (CFArrayCreate)
    const void* array_callbacks = nullptr;                                                   // (&kCFTypeArrayCallBacks)
    void (*cf_release)(const void*) = nullptr;
    void* (*archiver_path)() = nullptr;   // (MTLGetGPUArchiverCachePath: Metal's, null when this macOS has none)
    void* device = nullptr;
    void* archive_descriptor = nullptr;   // (the class MTLBinaryArchiveDescriptor)
    // the selectors
    void *s_compute_async, *s_render_async, *s_compute_sync, *s_render_sync, *s_new_archive, *s_add_compute, *s_add_render,
        *s_serialize, *s_copy, *s_archives, *s_set_archives, *s_count, *s_name, *s_utf8, *s_describe, *s_alloc, *s_init,
        *s_set_url, *s_release, *s_fragment, *s_archive_id;
    // the methods as Metal had them (IMPs: void (*)(id, SEL, desc, NSUInteger, handler) and void (*)(id, SEL, desc, handler))
    void* compute_async = nullptr;
    void* render_async = nullptr;
};
inline Runtime rt;
inline Archives* live = nullptr;

template <class R, class... A> R send(void* object, void* selector, A... a) {
    return reinterpret_cast<R (*)(void*, void*, A...)>(rt.msg)(object, selector, a...);
}

inline std::string text(void* string) {
    const char* t = string ? send<const char*>(string, rt.s_utf8) : nullptr;
    return t ? t : "";
}

inline std::string describe(void* error) {
    return error ? text(send<void*>(error, rt.s_describe)) : "no error given";
}

inline const void* file_url(const char* path) {
    return rt.url(nullptr, reinterpret_cast<const unsigned char*>(path), (long)std::strlen(path), 0);
}

// (MoltenVK's completion handlers: ^(id<MTLComputePipelineState>, MTLComputePipelineReflection*, NSError*) and
// ^(id<MTLRenderPipelineState>, NSError*), called through the block's invoke pointer)
struct BlockLayout {
    void* isa;
    int flags;
    int reserved;
    void* invoke;
};

inline void hook_compute(void* self, void*, void* desc, unsigned long options, void* handler) {
    live->request(kCompute, self, desc, options, handler);
}
inline void hook_render(void* self, void*, void* desc, void* handler) {
    live->request(kRender, self, desc, 0, handler);
}

// One method of the device's class replaced: its own (method_setImplementation) or, inherited, added to the class itself
inline bool replace(void* klass, void* selector, void* hook, void** original, const char* name, std::string* why) {
    void* m = rt.method(klass, selector);
    if (!m) {
        *why = std::string("Metal's device has no ") + name;
        return false;
    }
    void* now = rt.imp_of(m);
    if (now == hook) return true;   // (replaced already by an earlier start in this process: its original stays)
    *original = now;                // (stored before the hook can be reached)
    if (!rt.add_method(klass, selector, hook, rt.types(m))) rt.set_imp(m, hook);
    return true;
}

inline bool install(std::string* why) {
    void* klass = rt.class_of(rt.device);
    for (void* s : {rt.s_compute_sync, rt.s_render_sync, rt.s_new_archive})
        if (!rt.method(klass, s)) return *why = "Metal's device lacks a binary archive call", false;
    void* probe = nullptr;
    {
        void* d = send<void*>(send<void*>(rt.archive_descriptor, rt.s_alloc), rt.s_init);
        void* error = nullptr;
        probe = d ? send<void*>(rt.device, rt.s_new_archive, d, &error) : nullptr;
        if (d) send<void>(d, rt.s_release);
        if (!probe) return *why = "Metal makes no binary archive (" + describe(error) + ")", false;
    }
    void* archive_class = rt.class_of(probe);
    const bool calls = rt.method(archive_class, rt.s_add_compute) && rt.method(archive_class, rt.s_add_render) &&
                       rt.method(archive_class, rt.s_serialize);
    send<void>(probe, rt.s_release);
    if (!calls) return *why = "Metal's binary archive lacks an add or save call", false;
    if (!replace(klass, rt.s_compute_async, reinterpret_cast<void*>(&hook_compute), &rt.compute_async,
                 "newComputePipelineStateWithDescriptor:options:completionHandler:", why))
        return false;
    return replace(klass, rt.s_render_async, reinterpret_cast<void*>(&hook_render), &rt.render_async,
                   "newRenderPipelineStateWithDescriptor:completionHandler:", why);   // (failing, the compute one stays: it works alone)
}

inline thread_local uint64_t tree_sum = 0;

inline Calls calls() {
    Calls c{};
    c.env = [](const char* name) -> const char* { return std::getenv(name); };
    c.is_dir = [](const char* path) { struct stat st; return stat(path, &st) == 0 && S_ISDIR(st.st_mode); };
    c.make_dir = [](const char* path) { return mkdir(path, 0700) == 0 || errno == EEXIST; };
    c.list = [](const char* dir) {
        std::vector<std::string> names;
        if (DIR* d = opendir(dir)) {
            while (dirent* e = readdir(d))
                if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) names.emplace_back(e->d_name);
            closedir(d);
        }
        return names;
    };
    c.size = [](const char* path) -> uint64_t { struct stat st; return stat(path, &st) == 0 ? (uint64_t)st.st_size : 0; };
    c.rename = [](const char* from, const char* to) { return ::rename(from, to) == 0; };
    c.remove = [](const char* path) { return ::unlink(path) == 0; };
    c.running = [](long long pid) { return pid > 0 && pid <= INT32_MAX && (::kill((pid_t)pid, 0) == 0 || errno == EPERM); };
    c.now = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    c.stamp = [] { return std::to_string((long long)std::time(nullptr)) + "-" + std::to_string((long long)getpid()); };
    c.spawn = [](void (*fn)(void*), void* arg) {
        const qos_class_t qos = qos_class_self();   // (MoltenVK's block runs at its requester's class: the compile keeps it)
        thread_stack::thread([fn, arg, qos] {
            if (qos != QOS_CLASS_UNSPECIFIED) pthread_set_qos_class_self_np(qos, 0);
            void* pool = rt.pool_push();   // (the errors' descriptions and other autoreleased objects go with the job)
            fn(arg);
            rt.pool_pop(pool);
        }).detach();
    };
    c.saver = [](void (*fn)(void*), void* arg) {
        thread_stack::thread([fn, arg] {
            pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);   // (below the game's and the precompile's own compiles)
            fn(arg);
        }).detach();
    };
    c.key = [](void* device) {
        char build[64] = {};
        size_t n = sizeof build - 1;
        if (sysctlbyname("kern.osversion", build, &n, nullptr, 0) != 0 || !*build) return std::string();
        std::string key = std::string(build) + "-" + text(send<void*>(device, rt.s_name));
        for (char& ch : key)
            if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '.' || ch == '-')) ch = '_';
        return key;
    };
    c.open = [](void* device, const char* path, std::string* why) -> void* {
        void* d = send<void*>(send<void*>(rt.archive_descriptor, rt.s_alloc), rt.s_init);
        if (!d) return *why = "no archive descriptor", nullptr;
        if (path) {
            const void* u = file_url(path);
            send<void>(d, rt.s_set_url, u);
            if (u) rt.cf_release(u);
        }
        void* error = nullptr;
        void* a = send<void*>(device, rt.s_new_archive, d, &error);
        send<void>(d, rt.s_release);
        if (!a) *why = describe(error);
        return a;
    };
    c.add = [](Kind k, void* archive, void* desc, std::string* why) {
        void* error = nullptr;
        const bool ok = send<unsigned char>(archive, k == kCompute ? rt.s_add_compute : rt.s_add_render, desc, &error) != 0;
        if (!ok) *why = describe(error);
        return ok;
    };
    c.save = [](void* archive, const char* path, std::string* why) {
        void* pool = rt.pool_push();   // (the saver's thread has none of its own)
        const void* u = file_url(path);
        void* error = nullptr;
        const bool ok = u && send<unsigned char>(archive, rt.s_serialize, u, &error) != 0;
        if (u) rt.cf_release(u);
        if (!ok) *why = describe(error);
        rt.pool_pop(pool);
        return ok;
    };
    c.make = [](Kind k, void* device, void* desc, uint64_t options, std::string* why) -> void* {
        void* error = nullptr;
        void* p = send<void*>(device, k == kCompute ? rt.s_compute_sync : rt.s_render_sync, desc, (unsigned long)options,
                              (void**)nullptr, &error);
        if (!p) *why = describe(error);
        return p;
    };
    c.original = [](Kind k, void* device, void* desc, uint64_t options, void* handler) {
        rt.sync_enter(device);   // (as MoltenVK makes the call: inside @synchronized(device))
        if (k == kCompute)
            reinterpret_cast<void (*)(void*, void*, void*, unsigned long, void*)>(rt.compute_async)(
                device, rt.s_compute_async, desc, (unsigned long)options, handler);
        else
            reinterpret_cast<void (*)(void*, void*, void*, void*)>(rt.render_async)(device, rt.s_render_async, desc, handler);
        rt.sync_exit(device);
    };
    c.finish = [](Kind k, void* handler, void* pipeline) {
        void* invoke = static_cast<BlockLayout*>(handler)->invoke;
        if (k == kCompute) reinterpret_cast<void (*)(void*, void*, void*, void*)>(invoke)(handler, pipeline, nullptr, nullptr);
        else reinterpret_cast<void (*)(void*, void*, void*)>(invoke)(handler, pipeline, nullptr);
    };
    c.copy = [](Kind, void* desc) { return send<void*>(desc, rt.s_copy); };
    c.plain = [](Kind, void* desc) {
        void* a = send<void*>(desc, rt.s_archives);
        return !a || send<unsigned long>(a, rt.s_count) == 0;
    };
    c.fragmentless = [](void* desc) { return send<void*>(desc, rt.s_fragment) == nullptr; };
    c.attach = [](Kind, void* desc, void* const* archives, size_t count) {
        const void* array = count ? rt.array(nullptr, const_cast<const void**>(archives), (long)count, rt.array_callbacks) : nullptr;
        send<void>(desc, rt.s_set_archives, array);   // (a copy property: the array is ours to release)
        if (array) rt.cf_release(array);
    };
    c.keep = [](void* handler) { return rt.block_copy(handler); };
    c.drop = [](void* handler) { rt.block_release(handler); };
    c.release = [](void* object) { send<void>(object, rt.s_release); };
    c.install = install;
    c.archiver = [] { return rt.archiver_path ? text(rt.archiver_path()) : std::string(); };
    c.stage = [](void* archive, std::string* why) -> std::string {
        if (!rt.method(rt.class_of(archive), rt.s_archive_id)) return *why = "Metal's binary archive has no getArchiveIDWithError:", std::string();
        void* pool = rt.pool_push();
        void* error = nullptr;
        std::string id = text(send<void*>(archive, rt.s_archive_id, &error));
        if (id.empty()) *why = describe(error);
        rt.pool_pop(pool);
        return id;
    };
    c.tree_bytes = [](const char* path) -> uint64_t {
        tree_sum = 0;
        nftw(path, [](const char*, const struct stat* st, int type, struct FTW*) {
            if (type == FTW_F) tree_sum += (uint64_t)st->st_size;
            return 0;
        }, 16, FTW_PHYS);
        return tree_sum;
    };
    c.remove_tree = [](const char* path) { return removefile(path, nullptr, REMOVEFILE_RECURSIVE) == 0; };
    return c;
}

// Looks up what the calls need; false with the reason when this macOS lacks any of it
inline bool load(void* objc, void* cf, void* metal, void* device, std::string* why) {
    auto sym = [](void* lib, const char* name) { return dlsym(lib, name); };
    rt.msg = sym(objc, "objc_msgSend");
    rt.sel = reinterpret_cast<decltype(rt.sel)>(sym(objc, "sel_registerName"));
    rt.cls = reinterpret_cast<decltype(rt.cls)>(sym(objc, "objc_getClass"));
    rt.class_of = reinterpret_cast<decltype(rt.class_of)>(sym(objc, "object_getClass"));
    rt.method = reinterpret_cast<decltype(rt.method)>(sym(objc, "class_getInstanceMethod"));
    rt.imp_of = reinterpret_cast<decltype(rt.imp_of)>(sym(objc, "method_getImplementation"));
    rt.set_imp = reinterpret_cast<decltype(rt.set_imp)>(sym(objc, "method_setImplementation"));
    rt.types = reinterpret_cast<decltype(rt.types)>(sym(objc, "method_getTypeEncoding"));
    rt.add_method = reinterpret_cast<decltype(rt.add_method)>(sym(objc, "class_addMethod"));
    rt.sync_enter = reinterpret_cast<decltype(rt.sync_enter)>(sym(objc, "objc_sync_enter"));
    rt.sync_exit = reinterpret_cast<decltype(rt.sync_exit)>(sym(objc, "objc_sync_exit"));
    rt.pool_push = reinterpret_cast<decltype(rt.pool_push)>(sym(objc, "objc_autoreleasePoolPush"));
    rt.pool_pop = reinterpret_cast<decltype(rt.pool_pop)>(sym(objc, "objc_autoreleasePoolPop"));
    rt.block_copy = reinterpret_cast<decltype(rt.block_copy)>(sym(RTLD_DEFAULT, "_Block_copy"));
    rt.block_release = reinterpret_cast<decltype(rt.block_release)>(sym(RTLD_DEFAULT, "_Block_release"));
    rt.url = reinterpret_cast<decltype(rt.url)>(sym(cf, "CFURLCreateFromFileSystemRepresentation"));
    rt.array = reinterpret_cast<decltype(rt.array)>(sym(cf, "CFArrayCreate"));
    rt.array_callbacks = sym(cf, "kCFTypeArrayCallBacks");
    rt.cf_release = reinterpret_cast<decltype(rt.cf_release)>(sym(cf, "CFRelease"));
    rt.archiver_path = metal ? reinterpret_cast<decltype(rt.archiver_path)>(sym(metal, "MTLGetGPUArchiverCachePath")) : nullptr;
    if (!rt.msg || !rt.sel || !rt.cls || !rt.class_of || !rt.method || !rt.imp_of || !rt.set_imp || !rt.types || !rt.add_method ||
        !rt.sync_enter || !rt.sync_exit || !rt.pool_push || !rt.pool_pop || !rt.block_copy || !rt.block_release || !rt.url ||
        !rt.array || !rt.array_callbacks || !rt.cf_release)
        return *why = "this macOS lacks an Objective-C, blocks or CoreFoundation call", false;
    rt.device = device;
    rt.archive_descriptor = rt.cls("MTLBinaryArchiveDescriptor");
    rt.s_compute_async = rt.sel("newComputePipelineStateWithDescriptor:options:completionHandler:");
    rt.s_render_async = rt.sel("newRenderPipelineStateWithDescriptor:completionHandler:");
    rt.s_compute_sync = rt.sel("newComputePipelineStateWithDescriptor:options:reflection:error:");
    rt.s_render_sync = rt.sel("newRenderPipelineStateWithDescriptor:options:reflection:error:");
    rt.s_new_archive = rt.sel("newBinaryArchiveWithDescriptor:error:");
    rt.s_add_compute = rt.sel("addComputePipelineFunctionsWithDescriptor:error:");
    rt.s_add_render = rt.sel("addRenderPipelineFunctionsWithDescriptor:error:");
    rt.s_serialize = rt.sel("serializeToURL:error:");
    rt.s_copy = rt.sel("copy");
    rt.s_archives = rt.sel("binaryArchives");
    rt.s_set_archives = rt.sel("setBinaryArchives:");
    rt.s_count = rt.sel("count");
    rt.s_name = rt.sel("name");
    rt.s_utf8 = rt.sel("UTF8String");
    rt.s_describe = rt.sel("localizedDescription");
    rt.s_alloc = rt.sel("alloc");
    rt.s_init = rt.sel("init");
    rt.s_set_url = rt.sel("setUrl:");
    rt.s_release = rt.sel("release");
    rt.s_fragment = rt.sel("fragmentFunction");
    rt.s_archive_id = rt.sel("getArchiveIDWithError:");
    return true;
}
} // namespace mac

constexpr const char* kObjc = "/usr/lib/libobjc.A.dylib";
constexpr const char* kMetal = "/System/Library/Frameworks/Metal.framework/Metal";
constexpr const char* kCoreFoundation = "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation";

// After the device is made, before any pipeline (vk_main.cpp): the switch read, the archives loaded, the calls replaced
inline bool begin(Archives& archives, Log log, const Gate& gate) {
    const std::string where = folder(mac::calls());
    if (where.empty()) return false;
    const char* dir = where.c_str();
    void* objc = dlopen(kObjc, RTLD_NOW | RTLD_LOCAL);
    void* metal = dlopen(kMetal, RTLD_NOW | RTLD_LOCAL);   // (never closed: Metal and libobjc stay loaded for MoltenVK)
    void* cf = dlopen(kCoreFoundation, RTLD_NOW | RTLD_LOCAL);
    std::string why;
    void* device = nullptr;
    if (!objc || !metal || !cf) {
        why = "cannot load libobjc, Metal or CoreFoundation";
    } else if (auto make_device = reinterpret_cast<void* (*)()>(dlsym(metal, "MTLCreateSystemDefaultDevice")); !make_device) {
        why = "this macOS's Metal has no MTLCreateSystemDefaultDevice";
    } else if (!(device = make_device())) {   // (MoltenVK's device on a Mac with one GPU: the same object; kept)
        why = "Metal has no device";
    } else {
        mac::load(objc, cf, metal, device, &why);
    }
    if (!why.empty()) {
        log("vk: %s NOT applied: %s %s; MoltenVK's pipelines are compiled as without it", kSwitch, dir, why.c_str());
        return false;
    }
    mac::live = &archives;
    void* pool = mac::rt.pool_push();
    const bool on = archives.start(mac::calls(), gate, device, log);
    mac::rt.pool_pop(pool);
    return on;
}
#endif

} // namespace metal_archive
