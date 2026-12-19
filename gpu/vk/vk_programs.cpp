// (longshot) The programs' life: the game's create, set-shaders and free calls, each program's first draw or dispatch, and the
// census of what play had to make. See vk_programs.h.
//
// RX_VK_LOG_PROGRAM_LIFE=1 logs each of those ("vk: program life: ...") and, every 600 presents and when the window closes, one
// census line ("vk: program census ..."). The log answers when the game makes its programs against when it first draws them:
// whether the work a first draw does today (a program read from longshot_programs.bin, a pipeline made from the caches) could be
// done at the create call instead.
#include <algorithm>
#include "thread_stack.h"
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#ifndef _WIN32
#include <sys/resource.h>
#include <unistd.h>
#endif

#include "vk_internal.h"
#ifdef _WIN32
#include <psapi.h>   // (private_mb)
#endif
#include "compute_gate.h"   // (ram_total_mb: a cgroup's memory limit; the compiler's RAM reserve)
#include "vk_draw.h"
#include "vk_new.h"   // (NewNothrow)
#include "vk_shader.h"
#include "vk_progcache.h"
#include "vk_pipelines.h"
#include "program_life.h"
#include "module_ids.h"
#include "load_default.h"
#include "vk_programs.h"
#include "descriptor_array_census.h"
#include "settings/settings.h"   // (settings_start: the load workers' settings)
#include "setting_text.h"          // (program_load as RX_VK_LOAD's text, for load_default::choose)

namespace mkwvk {

ProgramCensus census;
thread_local UseCounters use_counters;
bool programs_life_flag = false;
std::atomic<bool> programs_in_play{false};

namespace {
#if defined(__APPLE__)
// (Darwin counts no thread's own major faults: getrusage takes only RUSAGE_SELF and RUSAGE_CHILDREN, and the per-thread
// thread_info flavours (THREAD_BASIC_INFO, THREAD_EXTENDED_INFO, which is proc_threadinfo) hold run times and scheduling, no
// faults or page-ins. The task's counts (task_events_info, proc_taskinfo, rusage_info's ri_pageins) are every thread's, not a
// create call's: programs_created logs the count as unavailable)
#else
/// (the life log) this thread's page faults that waited for the disk so far: what a slow create call was, when it is not ours
long thread_major_faults() {
#ifndef _WIN32
    struct rusage u;
    if (getrusage(RUSAGE_THREAD, &u) == 0) return u.ru_majflt;
#endif
    return 0;
}
#endif
using Clock = std::chrono::steady_clock;
const Clock::time_point life_t0 = Clock::now();
double secs(Clock::time_point t) { return std::chrono::duration<double>(t - life_t0).count(); }
double ms_between(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); }

std::atomic<int64_t> last_present_ns{0};   // (since life_t0; 0: none yet)
std::atomic<int64_t> game_presents{0};
int64_t now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - life_t0).count(); }

/// A guest program between its create call and some seconds after its free call (a draw recorded before the free is replayed
/// after it)
struct Life {
    Clock::time_point created, freed;
    int64_t frame = 0;          // (the game's presents before the create call)
    double since_present = 0;   // (ms, at the create call)
    double frame_ms = -1;       // (the frame the create call was in, known at the next present)
    uint64_t codes[4]{};
    bool ok = false, compute = false, mesh = false, used = false, is_freed = false;
};
std::mutex life_mu;
std::unordered_map<uint64_t, Life> lives;          // by program serial
std::vector<uint64_t> created_this_frame;          // (their frame_ms is set at the next present)
std::atomic<int> created_pending{0};
std::deque<std::pair<Clock::time_point, uint64_t>> freed_serials;   // (let go kFreedKeepS after the free call)
constexpr double kFreedKeepS = 30.0;

const char* kind_name(const Life& l) { return l.compute ? "compute" : l.mesh ? "mesh" : "graphics"; }

// ---- The load when the game makes a program (RX_VK_LOAD=create) ----
// The index, made once before play (programs_index) and only read after: the vertex input and colour output types programs
// were made for (a graphics program's key is its stages and those types, and the create call gives only the stages: each
// signature is tried, and the keys the program cache holds are the program's), every note by its program, and the compute
// programs the lists name.
struct Signature {
    uint32_t vattr[16];
    uint8_t color_types[8];
};
struct NoteAt {
    int64_t at;
    uint64_t variant, key;
};
std::vector<Signature> index_signatures;
std::unordered_map<uint64_t, std::vector<NoteAt>> index_notes;   // by program key
std::unordered_set<uint64_t> index_computes;
std::unordered_set<uint64_t> index_kept;   // (every program key longshot_programs.bin held when the index was made)
std::unordered_map<uint64_t, std::vector<uint64_t>> index_compute_variants;   // by key: the variants play dispatched before
std::atomic<bool> index_ready{false};

/// What one create call queues: the kept variants of a program's keys and their noted pipelines, read and made by a background
/// worker (or by the first draw that needs it, if no worker began it), then published under shader_mu
struct LoadJob {
    uint64_t unit = 0;
    bool compute = false;
    std::vector<uint64_t> keys;
    std::atomic<bool> draw_waiting{false};
    std::atomic<int> state{0};   // 0 queued, 1 running, 2 done
    std::mutex mu;
    std::condition_variable cv;
    std::vector<std::pair<uint64_t, std::unique_ptr<Program>>> made;
    bool published = false;
};
std::mutex jobs_mu;
std::condition_variable jobs_cv;
std::deque<std::shared_ptr<LoadJob>> job_queue;
std::unordered_map<uint64_t, std::shared_ptr<LoadJob>> job_by_key;   // (until published)
std::atomic<int> jobs_in_flight{0};
bool workers_started = false;
program_life::Table table;   // (life_mu)
std::mutex load_ms_mu;
std::vector<float> load_ms;   // (each job's time, for the census's median and 99th percentile; the first 65536)

struct CacheSource final : PipelineSource {
    const char* name() const override { return "pipeline caches"; }
    VkPipeline graphics(const Program& p, const PipeNote& n) override {
        bool cold = false;
        return pipeline_from_caches(p, n, &cold);
    }
    VkPipeline compute(const Program& p) override { return compute_pipeline_from_caches(p); }
};

/// A handle of this thread's own on a file the loads read by position (never closed: a worker's, or the replay's)
FILE* own_handle(const std::string& path, int which) {
    static thread_local FILE* f[2];
    static thread_local bool tried[2];
    if (!tried[which]) tried[which] = true, f[which] = path.empty() ? nullptr : fopen(path.c_str(), "rb");
    return f[which];
}

/// The job's work, with no lock held that a draw holds: the records read by position, modules and layouts made, the noted
/// pipelines asked of the pipeline source. Nothing is translated and nothing is compiled here
// ---- shader module identifiers (vk_programs.h) ----
module_ids::Store ids;
std::atomic<bool> ids_on{false};
std::atomic<int64_t> ids_learned{0};
PFN_vkGetShaderModuleIdentifierEXT ids_get = nullptr;
/// The side file opened, once, at the first use (the device is up by then). False: off, or the driver lacks the function
bool ids_ready() {
    if (!ids_on.load(std::memory_order_acquire)) return false;
    static std::once_flag once;
    std::call_once(once, [] {
        ids_get = (PFN_vkGetShaderModuleIdentifierEXT)vkGetDeviceProcAddr(dev.device, "vkGetShaderModuleIdentifierEXT");
        if (!ids_get) return ids_on.store(false, std::memory_order_release);
        VkPhysicalDeviceShaderModuleIdentifierPropertiesEXT ip{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_MODULE_IDENTIFIER_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &ip;
        vkGetPhysicalDeviceProperties2(dev.physical, &p2);
        const std::string cache = program_cache_path();
        ids.open(cache.substr(0, cache.find_last_of("\\/") + 1) + "longshot_module_ids.bin", program_cache_stamp(),
                 ip.shaderModuleIdentifierAlgorithmUUID, pipelines_stamp_ok);
        logf("vk: module identifiers: %zu known (longshot_module_ids.bin): a learned compute variant's pipeline is made at its "
             "program's create call without its code", ids.size());
    });
    return ids_on.load(std::memory_order_acquire);
}
bool module_id_known(uint64_t key, uint64_t variant, module_ids::Id* out) { return ids_ready() && ids.find(key, variant, out); }

void load_work(LoadJob& job) {
    const auto t0 = Clock::now();
    FILE* in = own_handle(program_cache_path(), 0);
    FILE* notes_in = own_handle(pipe_notes_file(), 1);
    PipelineSource& source = pipeline_source();
    static thread_local std::unique_ptr<PipeNote> note = std::make_unique<PipeNote>();
    int64_t bytes = 0;
    for (const uint64_t key : job.keys) {
        std::vector<DiskRecord> recs = program_cache_records(key);
        if (recs.empty() || !in) continue;
        const auto notes = index_notes.find(key);
        // (one variant, not all: of a key with several kept variants, those a note names. A compute program's are all read:
        // which one a dispatch takes is only known from what is bound then)
        if (!job.compute && recs.size() > 1) {
            std::vector<DiskRecord> named;
            for (const DiskRecord& d : recs) {
                uint64_t variant = 0;
                bool is_named = !program_cache_variant(in, key, d, &variant);   // (a head that does not read that way: read whole)
                if (!is_named && notes != index_notes.end())
                    for (const NoteAt& n : notes->second) is_named = is_named || n.variant == variant;
                if (is_named) named.push_back(d);
            }
            recs.swap(named);
        }
        recs = program_cache_take(key, recs);
        std::vector<std::unique_ptr<Program>> made;
        if (job.compute) {
            // (each variant with what a pick needs and not its code, vk_progcache.cpp: the dispatch that takes one reads no
            // variant's head. The variants play ran before, and a program's only variant, are made whole here, with their
            // pipelines; another is made whole by the dispatch that first takes it, program_cache_complete)
            const auto learned = index_compute_variants.find(key);
            for (const DiskRecord& d : recs) {
                std::unique_ptr<Program> p = program_cache_read_light(in, nullptr, key, d);
                if (!p) {
                    program_cache_read(in, nullptr, key, {d}, made);
                    bytes += (int64_t)d.size;
                    continue;
                }
                bool whole = recs.size() == 1;
                if (!whole && learned != index_compute_variants.end())
                    whole = std::find(learned->second.begin(), learned->second.end(), p->variant) != learned->second.end();
                bytes += (int64_t)(d.size - program_cache_code_in_record(p->code_at, p->code_words));   // (the record without its code)
                // (by its module's identifier where a run before learned it: the pipeline from the caches with no code read
                // and no module made. The dispatch needs no module of a program whose pipeline is there; where no cache
                // has the pipeline, the code is read as before)
                module_ids::Id id;
                if (whole && module_id_known(key, p->variant, &id)) {
                    program_layout(*p);
                    if (const VkPipeline pl = compute_pipeline_by_module_id(*p, id.bytes, id.n)) {
                        p->compute_pipeline = pl;
                        p->compute_state.store(2, std::memory_order_release);
                        census.load_programs++, census.load_light++, census.load_computes++, census.load_by_id++;
                        job.made.push_back({key, std::move(p)});
                        continue;
                    }
                    census.load_by_id_cold++;
                }
                if (whole) bytes += (int64_t)p->code_words * 4, whole = program_cache_complete_unshared(*p, in);
                if (!whole && !p->failed) {   // (no module yet, so no pipeline; its layout is made of its descriptors alone)
                    program_layout(*p);
                    census.load_programs++, census.load_light++;
                    job.made.push_back({key, std::move(p)});
                } else if (whole) {
                    made.push_back(std::move(p));
                }
            }
        } else {
            program_cache_read(in, nullptr, key, recs, made);
            for (const DiskRecord& d : recs) bytes += (int64_t)d.size;
        }
        for (auto& p : made) {
            program_layout(*p);
            if (p->compute) {
                if (const VkPipeline pl = source.compute(*p)) {
                    p->compute_pipeline = pl;
                    p->compute_state.store(2, std::memory_order_release);
                    census.load_computes++;
                } else {
                    census.load_computes_cold++;   // (its first dispatch asks again, and compiles on a worker: as before)
                }
            } else if (notes != index_notes.end()) {
                // every noted pipeline of the variant built here: its modules can go, remade from the file if play ever
                // builds another state of it (program_cache_drop_loaded). One deferred, cold or not read keeps them
                size_t built = 0, left = 0;
                for (const NoteAt& n : notes->second) {
                    if (n.variant != p->variant) continue;
                    if (!job.draw_waiting.load(std::memory_order_relaxed)) {
                        if (!pipe_note_at(notes_in, n.at, note.get())) { left++; continue; }
                        // (a key of another translator's: not a pipeline of this program's to wait for, so it keeps no modules)
                        if (!note_key_holds(*p, *note)) continue;
                        bytes += (int64_t)sizeof(PipeNote);
                        // The draw may have arrived during the disk read.
                        if (!job.draw_waiting.load(std::memory_order_relaxed)) {
                            if (const VkPipeline pl = source.graphics(*p, *note)) census.load_pipes += pipeline_keep_ready(n.key, pl), built++;
                            else census.load_pipes_cold++, left++;
                            continue;
                        }
                    }
                    pipeline_defer(n.key);
                    census.load_pipes_deferred++, left++;
                }
                if (built && !left && drop_loaded_modules_on()) census.load_modules_dropped += (int64_t)program_cache_drop_loaded(*p);
            }
            census.load_programs++;
            census.load_unlisted += !p->compute && notes == index_notes.end();
            job.made.push_back({key, std::move(p)});
        }
    }
    const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
    census.load_ns += ns, census.load_bytes += bytes;
    if (programs_life_flag)   // (the life log: every load, when it began and how long it took, with what it was)
        logf("vk: program life: load unit %016llx t %.3f ms %.2f %s keys %zu programs %zu bytes %lld by %s", (unsigned long long)job.unit,
             secs(t0), ns / 1e6, job.compute ? "compute" : "graphics", job.keys.size(), job.made.size(), (long long)bytes,
             use_counters.background ? "worker" : "draw");
    std::lock_guard lk(load_ms_mu);
    if (load_ms.size() < 65536) load_ms.push_back((float)(ns / 1e6));
}
/// The job's work is done: the unit is ready (what it read is the job's until a pick asks for one of its keys)
void load_done(LoadJob& job) {
    const bool any = !job.made.empty();
    {
        std::lock_guard lk(life_mu);
        table.loaded(job.unit, any);
    }
    census.units_loaded += any;
    {
        std::lock_guard lk(job.mu);
        job.state.store(2, std::memory_order_release);
    }
    job.cv.notify_all();
}
/// (shader_mu held, by the pick that asks for one of the job's keys) what the job read goes to the programs' lists, once.
/// Only ever here, on the thread that picks: a worker never takes shader_mu, so a pick never waits for that lock behind a
/// worker the system has set aside for busier threads (the workers run below normal priority, and a load is when every
/// processor is busy)
void load_publish(const std::shared_ptr<LoadJob>& job) {
    {
        std::lock_guard lk(job->mu);
        if (job->published) return;
        job->published = true;
        for (auto& [key, p] : job->made) programs[key].push_back(std::move(p));
        job->made.clear();
    }
    std::lock_guard lk(jobs_mu);
    for (const uint64_t key : job->keys)
        if (const auto it = job_by_key.find(key); it != job_by_key.end() && it->second == job) job_by_key.erase(it);
    jobs_in_flight.fetch_sub(1, std::memory_order_release);
}
/// How many jobs may run at once. In play the workers must not take time from the game's threads (an emulator measured 49
/// against 60 frames a second with background builds competing): the load_workers setting (2). While no frame has been presented for
/// kLoadGapMs the game is taken to be loading, and load_workers_loading run (the same number unless set: the signal is
/// not proven enough to lift the cap by default)
int workers_cap(bool loading) {
    // (0, a measurement: no worker at all, so only what a draw or dispatch asks for is loaded, by the draw itself)
    // (the load_workers setting: 0 Auto, 2, else n + 1; load_workers_loading: 0 Auto, as in play)
    static const int play = std::clamp(settings_start().load_workers > 0 ? settings_start().load_workers - 1 : 2, 0, 16);
    static const int load = std::clamp(settings_start().load_workers_loading > 0 ? settings_start().load_workers_loading : play, play, 16);
    return loading ? load : play;
}
std::atomic<int> workers_running{0};
std::atomic<int> workers_busy{0};   // (workers inside a job now: the life log)
void load_worker(int index) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    ub_thread_off();   // (a background thread: guest memory from the captures only)
    use_counters.background = true;
    for (;;) {
        std::shared_ptr<LoadJob> job;
        {
            std::unique_lock lk(jobs_mu);
            // (a worker past the cap in play sleeps until the game seems to load, looked at again every 20 ms)
            for (;;) {
                if (!job_queue.empty() && index < workers_cap(programs_in_load())) break;
                if (job_queue.empty()) jobs_cv.wait(lk);
                else jobs_cv.wait_for(lk, std::chrono::milliseconds(20));
            }
            job = std::move(job_queue.front());
            job_queue.pop_front();
        }
        int queued = 0;
        if (!job->state.compare_exchange_strong(queued, 1)) continue;   // (a first use took it)
        workers_busy++;
        load_work(*job);
        load_done(*job);
        workers_busy--;
        module_ids_flush();   // (what this job's modules taught, for the next run)
    }
}
} // namespace

PipelineSource& pipeline_source() {
    static CacheSource caches;
    return caches;
}

// A deferred draw can have the same key as the prepared pipeline but a different dynamic blend equation.
// Retry the loader's cache-only request once, checking that the indexed note still belongs to this draw.
VkPipeline programs_retry_deferred(const Program& p, uint64_t key, const NvnState& s) {
    if (!index_ready.load(std::memory_order_acquire)) return VK_NULL_HANDLE;
    const auto it = index_notes.find(p.key);
    if (it == index_notes.end()) return VK_NULL_HANDLE;
    for (const auto& ref : it->second) {
        if (ref.key != key || ref.variant != p.variant) continue;
        auto note = std::make_unique<PipeNote>();
        if (!pipe_note_at(own_handle(pipe_notes_file(), 1), ref.at, note.get()) ||
            note->key != key || note->prog != p.key || note->variant != p.variant || !note_key_holds(p, *note))
            return VK_NULL_HANDLE;
        if (!std::memcmp(note->s.blend, s.blend, note->n * sizeof s.blend[0])) return VK_NULL_HANDLE;
        return pipeline_source().graphics(p, *note);
    }
    return VK_NULL_HANDLE;
}

/// RX_VK_LOAD, or the default (load_default.h): create where no earlier session's first uses waited too long for loads (with
/// mesh shaders or through the compute fallback), start otherwise. Decided once the device is up (vk_main.cpp); start until then
std::atomic<int> load_mode{-1};
std::atomic<bool> struck_last_session{false};   // (load_default.h: the session before this one left a strike)
uint32_t ram_total_mb() {
    static const uint32_t mb = [] {
        uint64_t ram = 0;
#ifdef _WIN32
        MEMORYSTATUSEX m{};
        m.dwLength = sizeof m;
        if (GlobalMemoryStatusEx(&m)) ram = m.ullTotalPhys >> 20;
#else
        const long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGE_SIZE);
        if (pages > 0 && page > 0) ram = ((uint64_t)pages * (uint64_t)page) >> 20;
        const uint64_t limit = compute_gate::cgroup_memory().limit_mb;
        if (ram && limit && limit < ram) ram = limit;
#endif
        const char* t = getenv("RX_VK_TEST_RAM_MB");
        const uint64_t test = t && *t ? (uint64_t)std::max(0, atoi(t)) : 0;
        if (ram && test && test < ram) ram = test;
        return (uint32_t)std::min<uint64_t>(ram, UINT32_MAX);
    }();
    return mb;
}

namespace {
#ifdef _WIN32
constexpr bool on_windows = true;   // (programs_load_decide: load_default.h marker_counts)
#else
constexpr bool on_windows = false;
#endif
/// The process's private memory in MB (Windows: its commit; Linux: its anonymous pages, swapped out ones too), 0 not known
uint64_t private_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pm{};
    return K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof pm) ? pm.PrivateUsage >> 20 : 0;
#else
    FILE* f = std::fopen("/proc/self/status", "r");
    if (!f) return 0;
    char line[256];
    unsigned long long kb = 0, v = 0;
    while (std::fgets(line, sizeof line, f))
        if (std::sscanf(line, "RssAnon: %llu", &v) == 1 || std::sscanf(line, "VmSwap: %llu", &v) == 1) kb += v;
    std::fclose(f);
    return kb >> 10;
#endif
}
std::atomic<uint64_t> start_before_mb{0};   // (programs_start_measure: the private memory as start's loads began)
// The first brake reason stays latched, even when memory is freed after readers stop. A pressure reason is the sampled
// available MB; the two sentinels distinguish no brake and the original private-memory budget brake. Publish both the
// stop and its reason in one atomic so a reader cannot see a stopped load with the wrong reason.
constexpr uint64_t kStartNoBrake = UINT64_MAX, kStartPrivateBrake = UINT64_MAX - 1;
std::atomic<uint64_t> start_brake_reason{kStartNoBrake};
// (a start the marker took, not program_load's: what of the RAM's room its loads may take before programs_start_over says so)
uint32_t start_room_mb = 0;
bool start_by_marker = false;
// Cache reads run on several workers as well as the render thread. Only one caller may probe at a time, even if
// querying the OS takes longer than 100 ms. Other readers do not wait for the probe.
std::atomic<int64_t> start_next_ram_probe_ns{0};
std::mutex start_probe_mu;
// (a start the marker took that has not reached the title: its 0 is on file, and the cost it found there, to put back if the
// game is closed before the title in order: programs_start_closed)
// (longshot_load_start_cost.txt has one lock: programs_load_decide arms it, programs_start_brake and programs_start_measure
// finish it, programs_start_closed puts it back, and once closed none of them writes it again. On Linux the window's thread
// closes while the render thread is still starting (the review of #3370): armed after the close, its 0 stayed, and the next
// start took a close for a start that died)
std::mutex start_mu;
bool start_closed = false;   // (start_mu)
bool start_open = false;     // (start_mu)
uint32_t start_cost_found = load_default::kCostNone;

}   // namespace

void programs_load_decide(bool native_mesh) {
    struck_last_session = load_default::strike_take(load_fallback_path());
    // (a marker is followed where RAM has room for what start took on this PC: load_default.h marker_counts, ram_budget.h)
    const load_default::Marker kind = load_default::marker_kind(load_fallback_path());
    const std::string cost_path = load_default::start_cost_path(load_fallback_path());
    const uint32_t ram_mb = ram_total_mb(), cost_mb = load_default::start_cost_read(cost_path);
    const bool fits = load_default::marker_counts(kind, ram_mb, cost_mb, on_windows);
    // (the program_load setting, RX_VK_LOAD, as the switch's text: Auto none, Create "create", Start "start")
    const char* asked = setting_word(settings_start().program_load, {nullptr, "create", "start"});
    const bool preparing = env_on("LONGSHOT_PREPARE_ONLY");   // (a --prepare-shaders run: the marker left aside, choose)
    const bool compressed = env_on("RX_VK_PROGRAM_CACHE_ZSTD");   // (create cannot read compressed records by parts)
    const bool pressure_skip = !on_windows && !asked && !preparing && !compressed && load_default::pressure_skip_take(load_fallback_path());
    const bool marker = fits && !pressure_skip;
    if (pressure_skip && kind != load_default::Marker::kNone)
        logf("vk: automatic preload skipped for this launch after temporary RAM pressure; the saved startup cost is unchanged");
    if (kind != load_default::Marker::kNone && !marker && !pressure_skip && !asked && !preparing) {
        const std::string why = cost_mb == load_default::kCostDied
                                    ? std::string("a start before the title began here and did not reach the title")
                                    : std::to_string(ram_mb) + " MB of RAM has no room for every listed program before the title (" +
                                          std::to_string(cost_mb ? cost_mb : mkwvk::ram_budget::kStartMb) +
                                          (cost_mb ? " MB at this install's last such start" : " MB: none measured here") + ")";
        logf("vk: longshot_load_start.txt (%s) not followed: %s (ram_budget.h, %s; program_load Start: before the title all "
             "the same)", kind == load_default::Marker::kLacked ? "listed pipelines in no cache" : "first uses waited for loads",
             why.c_str(), cost_path.c_str());
    }
    const load_default::Choice c = load_default::choose(asked, native_mesh, marker,
                                                        compressed, precompile_wanted(), preparing);
    // (a start the marker took here says so first: one that dies before the title leaves this, and the next is create. Braked
    // at the RAM's room, except the waits' marker's on Windows, whose memory spills into the page file: marker_counts)
    if (!c.create && marker && !asked && !preparing) {   // (a preparation's loads are no start: programs_start_measure)
        {   // (closed already: the file stays as it was)
            std::lock_guard lk(start_mu);
            if (!start_closed) {
                load_default::start_cost_write(cost_path, 0);
                start_cost_found = cost_mb, start_open = true;
            }
        }
        start_by_marker = ram_mb != 0 && !(on_windows && kind == load_default::Marker::kWaits);
        start_room_mb = mkwvk::ram_budget::plan(ram_mb, 0, false).room_mb;
    }
    load_mode.store(c.create ? 1 : 0, std::memory_order_release);
    logf("vk: programs are loaded %s: %s (program_load, RX_VK_LOAD=create or start, says which)",
         c.create ? "when the game makes them (create)" : "before the title (start)", c.why);
}
bool programs_start_over() {
    if (!start_by_marker) return false;
    if (start_brake_reason.load(std::memory_order_relaxed) != kStartNoBrake) return true;
    const uint64_t before = start_before_mb.load(std::memory_order_relaxed), now = before ? private_mb() : 0;
    if (now > before && now - before > start_room_mb) {
        uint64_t expected = kStartNoBrake;
        start_brake_reason.compare_exchange_strong(expected, kStartPrivateBrake, std::memory_order_relaxed);
        return true;
    }
    // System/cgroup headroom may disappear even while private growth is inside its budget. Use the compiler's reserve,
    // and sample no more than once per 100 ms. A missing sample does not disable the private-memory brake.
    if (!on_windows && before && now_ns() >= start_next_ram_probe_ns.load(std::memory_order_relaxed)) {
        std::unique_lock lk(start_probe_mu, std::try_to_lock);
        if (lk.owns_lock() && start_brake_reason.load(std::memory_order_relaxed) == kStartNoBrake &&
            now_ns() >= start_next_ram_probe_ns.load(std::memory_order_relaxed)) {
            uint64_t avail = UINT64_MAX;
            try {
                const NewNothrow nothrow;
                avail = probe_load_ram_mb();
            } catch (const std::bad_alloc&) {}
            start_next_ram_probe_ns.store(now_ns() + 100000000, std::memory_order_relaxed);
            if (avail < compute_gate::kReserveMB) {
                uint64_t expected = kStartNoBrake;
                start_brake_reason.compare_exchange_strong(expected, avail, std::memory_order_relaxed);
            }
        }
    }
    return start_brake_reason.load(std::memory_order_relaxed) != kStartNoBrake;
}
void programs_start_brake() {
    const uint64_t reason = start_brake_reason.load(std::memory_order_relaxed);
    const bool pressure = reason < compute_gate::kReserveMB;
    const uint64_t before = start_before_mb.exchange(0, std::memory_order_relaxed), now = before ? private_mb() : 0;
    // Only a private-memory-budget stop proves that startup costs more than the nominal room.
    const uint32_t mb = (uint32_t)std::clamp<uint64_t>(std::max<uint64_t>(now > before ? now - before : 0, start_room_mb + 1ull), 1,
                                                       UINT32_MAX - 1);
    bool wrote = false, restored = false;
    {
        std::lock_guard lk(start_mu);
        if (start_closed) return;   // (closed: programs_start_closed put back what this start found)
        start_open = false;
        const std::string marker_path = load_fallback_path(), cost_path = load_default::start_cost_path(marker_path);
        if (pressure) {
            restored = load_default::start_cost_restore(cost_path, start_cost_found);
            wrote = load_default::pressure_skip_write(marker_path);
        } else wrote = load_default::start_cost_write(cost_path, mb);
    }
    if (pressure)
        logf("vk: programs before the title stopped with %llu MB of RAM available (%llu MB reserve): the rest are made when "
             "first drawn; the next automatic launch uses create mode, then later starts reconsider preload%s%s",
             (unsigned long long)reason, (unsigned long long)compute_gate::kReserveMB,
             restored ? "" : " (previous startup cost could not be restored)",
             wrote ? "" : " (temporary-pressure marker could not be written)");
    else logf("vk: programs before the title stopped at %u MB of private memory, past the %u MB this PC's RAM has room for "
         "(ram_budget.h): the pipelines not made yet are made when first drawn, and the next starts load programs when the game "
         "makes them%s", mb, start_room_mb, wrote ? "" : " (longshot_load_start_cost.txt did not write: they try start again)");
}
void programs_start_measure(bool begin) {
    // (a --prepare-shaders run under RX_VK_LOAD=start: its loads compile, and are no start's cost)
    if (programs_load_at_create() || env_on("LONGSHOT_PREPARE_ONLY")) return;
    if (begin) {
        start_brake_reason.store(kStartNoBrake, std::memory_order_relaxed);
        start_next_ram_probe_ns.store(0, std::memory_order_relaxed);
        start_before_mb.store(std::max<uint64_t>(1, private_mb()), std::memory_order_relaxed);
        return;
    }
    const uint64_t before = start_before_mb.exchange(0, std::memory_order_relaxed), now = before ? private_mb() : 0;
    if (!before || !now) return;
    const uint32_t mb = (uint32_t)std::clamp<uint64_t>(now > before ? now - before : 1, 1, UINT32_MAX - 1);
    const std::string path = load_default::start_cost_path(load_fallback_path());
    bool wrote = false;
    {   // (closed while the loads ran: what they took is a part, and the close put back what the start found)
        std::lock_guard lk(start_mu);
        if (start_closed) return;
        start_open = false;
        wrote = load_default::start_cost_write(path, mb);
    }
    logf("vk: every listed program before the title took %u MB of private memory (%llu MB to %llu MB)%s", mb,
         (unsigned long long)before, (unsigned long long)now, wrote ? "" : "; longshot_load_start_cost.txt did not write");
}
void programs_start_closed() {
    const std::string path = load_default::start_cost_path(load_fallback_path());
    bool back = false;
    {
        std::lock_guard lk(start_mu);
        start_closed = true;   // (from here no start arms the file, and the title or the brake writes nothing)
        if (!start_open) return;
        start_open = false;   // (the brake still stops the loads the close waits for: it only writes nothing now)
        // (a start that died and was tried again (start_by_marker's RAM, marker_counts) puts the death back: 0, not
        // kCostDied's UINT32_MAX MB, which no RAM has room for)
        back = load_default::start_cost_restore(path, start_cost_found);
    }
    logf("vk: closed during the loads before the title: not a start that died, %s", back
             ? "longshot_load_start_cost.txt as it was before it"
             : "longshot_load_start_cost.txt could not be put back (the next starts load programs when the game makes them)");
}
bool programs_load_at_create() { return load_mode.load(std::memory_order_acquire) == 1; }
namespace {
// Keep the sample and its timestamp in one atomic so a first use can read them together under shader_mu.
// Only values below the reserve affect the decision. Zero encodes either room or an unavailable reading.
constexpr uint64_t kLoadRamMbMask = 0xffff;
constexpr uint64_t kLoadRamSampleMaxAgeMs = 500;
static_assert(load_default::kShortRamMb <= kLoadRamMbMask);
std::atomic<uint64_t> load_ram_sample{0};
void store_load_ram_sample(uint64_t mb, uint64_t sampled_ms) {
    load_ram_sample.store(load_default::ram_short(mb) ? (sampled_ms << 16) | (mb + 1) : 0, std::memory_order_relaxed);
}
uint64_t sampled_load_ram_mb() {
    const uint64_t sample = load_ram_sample.load(std::memory_order_relaxed);
    if (sample && (uint64_t)(now_ns() / 1000000) - (sample >> 16) <= kLoadRamSampleMaxAgeMs)
        return (sample & kLoadRamMbMask) - 1;
    return UINT64_MAX;
}

// The sampler lives with the process and uses only OS memory queries. Date each sample from the start of the probe so a
// slow read cannot publish old pressure as fresh.
void load_ram_sampler() {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#else
    // The POSIX shim's SetThreadPriority allocates a thread record for std::thread.
    (void)setpriority(PRIO_PROCESS, 0, 5);
#endif
    for (;;) {
        const uint64_t sampled_ms = now_ns() / 1000000;
        uint64_t mb = UINT64_MAX;
        try {
            const NewNothrow nothrow;
            mb = probe_load_ram_mb();
        } catch (const std::bad_alloc&) {
            // Treat an allocation failure while reading the Linux cgroup as an unavailable sample.
        }
        store_load_ram_sample(mb, sampled_ms);
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

/// (a first use ran or waited for a load, ns) The safety net (load_default.h waits_verdict): the waits longer than kLongMs, in
/// this session. Over kNowMs of them, or over kStrikeMs in this session and in the one before it, and the next start of this
/// install loads before the title again (longshot_load_start.txt; a preparation removes it). Over kStrikeMs for the first
/// time only leaves a strike for the next session to find. Loads at create are for PCs where a first use hardly ever meets one
// (wait_short_ns: the long waits left out because the RAM was short as they ended, load_default.h ram_short)
std::atomic<int64_t> wait_worst_ns{0}, wait_long_ns{0}, wait_short_ns{0}, wait_unfiltered_ns{0};
std::atomic<bool> wait_struck{false};
// (the two writers share a file: a waits verdict must win even if they arrive together)
std::mutex marker_mu;
bool wait_marked = false, lacked_marked = false;
void load_wait_note(int64_t ns) {
    const bool counts = load_default::counts(ns / 1e6);
    if (counts) wait_unfiltered_ns.fetch_add(ns, std::memory_order_relaxed);
    if (!precompile_wanted()) return;
    if (counts) {
        if (const uint64_t avail_mb = sampled_load_ram_mb(); load_default::ram_short(avail_mb)) {
            if (!wait_short_ns.fetch_add(ns))
                logf("vk: a first use waited %.0f ms for its load with %llu MB of RAM available, under %llu MB: waits while the "
                     "RAM is short are not counted toward longshot_load_start.txt in this session", ns / 1e6,
                     (unsigned long long)avail_mb, (unsigned long long)load_default::kShortRamMb);
            return;
        }
    }
    int64_t worst = wait_worst_ns.load(std::memory_order_relaxed);
    while (ns > worst && !wait_worst_ns.compare_exchange_weak(worst, ns)) {}
    if (!counts) return;
    const double worst_ms = std::max(worst, ns) / 1e6, long_ms = (wait_long_ns += ns) / 1e6;
    const load_default::Waits v = load_default::waits_verdict(long_ms, struck_last_session.load());
    if (v == load_default::Waits::kFine) return;
    if (v == load_default::Waits::kStrike) {
        if (wait_struck.exchange(true)) return;
        const bool wrote = load_default::strike_write(load_fallback_path(), long_ms);
        logf("vk: first uses waited for loads for %.0f ms in this session (the longest %.0f ms; waits over %.0f ms counted): "
             "over %.0f ms. Once is let pass; if the next session does the same, starts load every listed program before the "
             "title again%s", long_ms, worst_ms, load_default::kLongMs, load_default::kStrikeMs,
             wrote ? "" : "; the strike did not write");
        return;
    }
    std::lock_guard lk(marker_mu);
    if (wait_marked) return;
    wait_marked = true;
    const bool wrote = load_default::marker_write(load_fallback_path(), worst_ms, long_ms);
    logf("vk: first uses waited for loads for %.0f ms in this session (the longest %.0f ms; waits over %.0f ms counted): over "
         "%.0f ms%s, so the next start loads every listed program before the title again%s", long_ms, worst_ms,
         load_default::kLongMs, long_ms > load_default::kNowMs ? load_default::kNowMs : load_default::kStrikeMs,
         long_ms > load_default::kNowMs ? "" : ", as the session before this one was", wrote ? " (longshot_load_start.txt)" : "; the marker did not write");
}
}

void programs_index(std::vector<NoteRef> notes, const std::unordered_set<uint64_t>& compute_keys) {
    if (index_ready.load(std::memory_order_acquire)) return;
    const auto t0 = Clock::now();
    std::unordered_set<uint64_t> seen;
    for (const NoteRef& n : notes) {
        index_notes[n.prog].push_back({n.at, n.variant, n.key});
        // (the types alone make the key: one signature for all the formats of the same types)
        uint64_t h = 0xCBF29CE484222325ull;
        for (int i = 0; i < 16; i++) h = (h ^ (uint64_t)attribute_type_of(n.vattr[i])) * 1099511628211ull;
        for (int i = 0; i < 8; i++) h = (h ^ n.color_types[i]) * 1099511628211ull;
        if (!seen.insert(h).second) continue;
        Signature sig;
        std::memcpy(sig.vattr, n.vattr, sizeof sig.vattr), std::memcpy(sig.color_types, n.color_types, 8);
        index_signatures.push_back(sig);
    }
    index_computes = compute_keys;
    index_kept = program_cache_kept_keys();
    for (const auto& [key, variant] : compute_variants_learned()) index_compute_variants[key].push_back(variant);
    index_ready.store(true, std::memory_order_release);
    {
        std::lock_guard lk(jobs_mu);
        if (!workers_started) {
            workers_started = true;
            const int n = workers_cap(true);
            for (int i = 0; i < n; i++) thread_stack::thread(load_worker, i).detach();
        }
    }
    logf("vk: programs: load at create: %zu notes of %zu programs indexed, %zu type signatures, %zu compute programs listed, in "
         "%.1f ms (%zu kept program keys); %d workers in play, %d while the game loads; pipelines from: %s",
         notes.size(), index_notes.size(), index_signatures.size(), index_computes.size(), ms_between(t0, Clock::now()), index_kept.size(),
         workers_cap(false), workers_cap(true), pipeline_source().name());
}

void programs_slow_upload(double ms, uint32_t width, uint32_t height, uint32_t nvn_format) {
    if (!programs_life_flag) return;
    // (t: when it began, on the clock of the load unit lines, so that the two can be laid over each other)
    logf("vk: program life: slow upload t %.3f ms %.2f %ux%u NVN %#x load jobs running at its end %d",
         secs(Clock::now()) - ms / 1e3, ms, width, height, nvn_format, workers_busy.load(std::memory_order_relaxed));
}
void module_ids_flush() {
    if (ids_on.load(std::memory_order_acquire) && ids.pending() && !ids.flush()) {
        static std::atomic<int> told{0};
        if (told++ < 3) logf("vk: module identifiers: longshot_module_ids.bin did not write");
    }
}
void module_id_learned(uint64_t key, uint64_t variant, VkShaderModule module) {
    if (!module || !ids_ready() || ids.has(key, variant)) return;
    VkShaderModuleIdentifierEXT got{VK_STRUCTURE_TYPE_SHADER_MODULE_IDENTIFIER_EXT};
    ids_get(dev.device, module, &got);
    if (ids.add(key, variant, got.identifier, got.identifierSize)) ids_learned++;
}
void module_ids_on() {
    ids_on.store(true, std::memory_order_release);
}

void programs_frames_note() {
    if (!programs_load_at_create() || !precompile_wanted()) return;
    // (what the loads at create calls asked of the caches and no cache had: load_work counts them)
    const long long lacked = census.load_pipes_cold.load(std::memory_order_relaxed) + census.load_computes_cold.load(std::memory_order_relaxed);
    if (!load_default::caches_lacked(lacked)) return;
    std::lock_guard lk(marker_mu);
    if (lacked_marked || wait_marked) return;
    lacked_marked = true;
    const bool wrote = load_default::marker_write_lacked(load_fallback_path(), lacked);
    // (what the marker does next: not followed on this PC's RAM, programs_load_decide)
    const bool followed = load_default::marker_counts(load_default::Marker::kLacked, ram_total_mb());
    logf("vk: %lld listed pipelines were in no cache when their programs were loaded in this session (over %lld): they are "
         "compiled in play, %s%s", lacked, load_default::kNotInCacheMost,
         followed ? "so the next start loads every listed program before the title again"
                  : "and the next start still loads them when the game makes them: this PC's RAM has no room for start",
         wrote ? " (longshot_load_start.txt)" : "; the marker did not write");
}

void programs_load_wait(uint64_t key) {
    if (!jobs_in_flight.load(std::memory_order_acquire)) return;
    std::shared_ptr<LoadJob> job;
    {
        std::lock_guard lk(jobs_mu);
        if (const auto it = job_by_key.find(key); it != job_by_key.end()) job = it->second;
    }
    if (!job) return;
    if (job->state.load(std::memory_order_acquire) != 2) {
        job->draw_waiting.store(true, std::memory_order_relaxed);
        const auto t0 = Clock::now();
        int queued = 0;
        if (job->state.compare_exchange_strong(queued, 1)) {   // (no worker began it: urgent means run here, as jobs_wait does)
            load_work(*job);
            load_done(*job);
            census.units_run_by_draw++;
        } else {
            std::unique_lock lk(job->mu);
            job->cv.wait(lk, [&] { return job->state.load(std::memory_order_acquire) == 2; });
            census.units_waited++;
        }
        const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
        census.unit_wait_ns += ns;
        load_wait_note(ns);
        if (programs_life_flag)   // (the life log: every first use that met a load not done yet, with how long it took)
            logf("vk: program life: use met load unit %016llx key %016llx %s ms %.2f", (unsigned long long)job->unit,
                 (unsigned long long)key, queued == 0 ? "ran" : "waited", ns / 1e6);
    }
    load_publish(job);
}

namespace {
/// (the game's thread, at a create call) the program's unit queued if the prepare kept something for its stages
void load_at_create(const nvn_prog& prog, const CreatedProgram& made) {
    if (!index_ready.load(std::memory_order_acquire)) return void(census.units_early++);
    uint64_t unit = made.compute ? 0x5EED : made.mesh ? 0x3E54 : 0x6A;
    for (const uint64_t c : made.codes) unit = (unit ^ c) * 1099511628211ull;
    unit |= 1;
    std::vector<uint64_t> keys;
    {
        std::lock_guard lk(life_mu);
        if (const program_life::Unit* u = table.find(unit); u && u->state != program_life::State::Released) {
            table.create(prog.serial, unit, false);   // (stages met before: loaded, loading, or nothing kept for them)
            return;
        }
    }
    if (made.compute) {   // (any kept compute program, listed or not: read without its code, it costs little)
        if (index_kept.count(made.codes[0])) keys.push_back(made.codes[0]);
    } else {
        for (const Signature& sig : index_signatures) {
            const uint64_t key = program_created_key(prog.serial, sig.vattr, sig.color_types);
            // (only programs a note names, as RX_VK_LOAD=start keeps ready only those; a kept program no list has a pipeline
            // of is read at its first draw, as there. RX_VK_LOAD_UNLISTED=1 loads those here too: 680 MB more host heap a
            // minute into play on the full tour, and no fewer first uses needing work)
            static const bool unlisted = getenv("RX_VK_LOAD_UNLISTED") && atoi(getenv("RX_VK_LOAD_UNLISTED")) != 0;
            const auto include = [&](uint64_t k) {
                if (k && index_kept.count(k) && (unlisted || index_notes.count(k)) &&
                    std::find(keys.begin(), keys.end(), k) == keys.end())
                    keys.push_back(k);
            };
            include(key);
            // The indirect pool that picks the layout is known only at draw time.
            if (made.mesh && key) include(turf_program_key(key, true));
        }
    }
    bool queue;
    {
        std::lock_guard lk(life_mu);
        queue = table.create(prog.serial, unit, !keys.empty());
        if (queue) table.loading(unit);
    }
    if (!queue) return void(census.units_nothing += keys.empty());
    auto job = std::make_shared<LoadJob>();
    job->unit = unit, job->compute = made.compute, job->keys = std::move(keys);
    census.units_queued++;
    std::lock_guard lk(jobs_mu);
    for (const uint64_t key : job->keys) job_by_key[key] = job;
    jobs_in_flight.fetch_add(1, std::memory_order_release);
    job_queue.push_back(std::move(job));
    jobs_cv.notify_one();
}
} // namespace

bool programs_life_on() {
    if (!host) return false; // Initialization can fail before the host is bound; close still asks for the census.
    static const bool on = [] {
        if (!env_on("RX_VK_LOG_PROGRAM_LIFE")) return false;
        const int64_t before = host->now_ns();
        const int64_t life = now_ns();
        const int64_t after = host->now_ns();
        logf("vk: program life: clock host_before_ns %lld life_ns %lld host_after_ns %lld",
             (long long)before, (long long)life, (long long)after);
        return true;
    }();
    programs_life_flag = on;
    return on;
}

bool programs_in_load(double* since_ms) {
    const int64_t last = last_present_ns.load(std::memory_order_relaxed);
    const double ms = last ? (now_ns() - last) / 1e6 : 0.0;   // (before the first frame: not a load anyone can see)
    if (since_ms) *since_ms = ms;
    return ms >= kLoadGapMs;
}

void programs_presented() {
    const int64_t now = now_ns();
    const int64_t prev = last_present_ns.exchange(now, std::memory_order_relaxed);
    game_presents.fetch_add(1, std::memory_order_relaxed);
    const double frame_ms = prev ? (now - prev) / 1e6 : 0.0;
    if (!created_pending.load(std::memory_order_relaxed)) return;
    std::lock_guard lk(life_mu);
    for (const uint64_t serial : created_this_frame)
        if (const auto it = lives.find(serial); it != lives.end()) it->second.frame_ms = frame_ms;
    if (frame_ms >= kLoadGapMs) census.created_long_frame += (int64_t)created_this_frame.size();
    created_this_frame.clear();
    created_pending = 0;
}

void programs_play_begin() {
    programs_life_on();
    if (!programs_in_play.exchange(true) && programs_load_at_create() && precompile_wanted()) {
        try {
            const NewNothrow nothrow;
            thread_stack::thread(load_ram_sampler).detach();
        } catch (const std::exception& e) {
            logf("vk: load marker RAM sampling unavailable: %s", e.what());
        }
    }
}

void programs_created(const nvn_prog* p) {
    const bool life = programs_life_on(), load = programs_load_at_create();
    if (!p || (!life && !load)) return;
    const auto t0 = Clock::now();
    double since = 0;
    const bool in_load = programs_in_load(&since);
#if !defined(__APPLE__)   // (no count of this thread's major faults: thread_major_faults)
    const long faults0 = life ? thread_major_faults() : 0;
#endif
    const CreatedProgram made = program_created_read(*p);
    const auto t_read = Clock::now();
    if (load && made.ok) load_at_create(*p, made);
    if (!life) return;
    Life l;
    l.created = t0, l.frame = game_presents.load(std::memory_order_relaxed), l.since_present = since;
    std::memcpy(l.codes, made.codes, sizeof l.codes);
    l.ok = made.ok, l.compute = made.compute, l.mesh = made.mesh;
    const auto t1 = Clock::now();
    census.created++, census.created_ok += made.ok, census.created_in_load += in_load;
    census.create_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
#if defined(__APPLE__)   // (no count of this thread's major faults: thread_major_faults)
    logf("vk: program life: create serial %llx t %.3f frame %lld since_present_ms %.1f in_load %d kind %s stages %d codes "
         "%016llx %016llx %016llx %016llx read_us %.0f queue_us %.0f major_faults unavailable",
         (unsigned long long)p->serial, secs(t0), (long long)l.frame, since, (int)in_load, made.ok ? kind_name(l) : "none",
         made.stages, (unsigned long long)l.codes[0], (unsigned long long)l.codes[1], (unsigned long long)l.codes[2],
         (unsigned long long)l.codes[3], ms_between(t0, t_read) * 1000.0, ms_between(t_read, t1) * 1000.0);
#else
    logf("vk: program life: create serial %llx t %.3f frame %lld since_present_ms %.1f in_load %d kind %s stages %d codes "
         "%016llx %016llx %016llx %016llx read_us %.0f queue_us %.0f major_faults %ld",
         (unsigned long long)p->serial, secs(t0), (long long)l.frame, since, (int)in_load, made.ok ? kind_name(l) : "none",
         made.stages, (unsigned long long)l.codes[0], (unsigned long long)l.codes[1], (unsigned long long)l.codes[2],
         (unsigned long long)l.codes[3], ms_between(t0, t_read) * 1000.0, ms_between(t_read, t1) * 1000.0,
         thread_major_faults() - faults0);
#endif
    std::lock_guard lk(life_mu);
    lives[p->serial] = l;
    created_this_frame.push_back(p->serial);
    created_pending = 1;
}

void programs_freed(const nvn_prog* p) {
    const bool life = programs_life_on(), load = programs_load_at_create();
    if (!p || !p->serial || (!life && !load)) return;
    const auto now = Clock::now();
    program_created_forget(p->serial);
    std::lock_guard lk(life_mu);
    if (load) table.free(p->serial);
    if (!life) return;
    while (!freed_serials.empty() && std::chrono::duration<double>(now - freed_serials.front().first).count() > kFreedKeepS) {
        lives.erase(freed_serials.front().second);
        freed_serials.pop_front();
    }
    const auto it = lives.find(p->serial);
    if (it == lives.end() || it->second.is_freed) return;   // (one made before the back end started, or freed twice)
    Life& l = it->second;
    l.is_freed = true, l.freed = now;
    freed_serials.push_back({now, p->serial});
    census.freed++, census.freed_undrawn += !l.used;
    logf("vk: program life: free serial %llx t %.3f frame %lld age_ms %.1f used %d", (unsigned long long)p->serial, secs(now),
         (long long)game_presents.load(std::memory_order_relaxed), ms_between(l.created, now), (int)l.used);
}

void ProgramUse::begin(const nvn_prog& prog, bool is_compute) {
    static thread_local uint64_t last_serial[2];
    static thread_local std::unordered_set<uint64_t> seen;
    if (prog.serial == last_serial[is_compute]) return;
    last_serial[is_compute] = prog.serial;
    if (!seen.insert(prog.serial).second) return;
    on = true, compute = is_compute, serial = prog.serial;
    before = use_counters;
    translated0 = shader_translated();
    t0 = Clock::now();
}

void ProgramUse::end() {
    const auto t1 = Clock::now();
    NeedProgram np = NeedProgram::Ready;
    if (!p || p->failed) np = NeedProgram::Failed;
    else if (!program_ready || shader_translated() != translated0) np = NeedProgram::Translated;
    else if (use_counters.loads != before.loads) np = NeedProgram::Loaded;
    NeedPipeline pp = NeedPipeline::None;
    if (left_out) pp = NeedPipeline::LeftOut;
    else if (has_pipe && pipe_was_ready && !pipe_new) pp = NeedPipeline::Ready;
    else if (has_pipe)
        pp = pipe_how == 1 || pipe_how == 2 ? NeedPipeline::Cache : pipe_how == 3 ? NeedPipeline::Compiled : NeedPipeline::Made;
    static const char* const prog_names[] = {"ready", "loaded", "translated", "failed"};
    static const char* const pipe_names[] = {"none", "ready", "cache", "compiled", "made", "left_out"};
    const bool needy = np == NeedProgram::Loaded || np == NeedProgram::Translated || pp == NeedPipeline::Cache ||
                       pp == NeedPipeline::Compiled || pp == NeedPipeline::Made || pp == NeedPipeline::LeftOut;
    Life l;
    bool known = false;
    {
        std::lock_guard lk(life_mu);
        const auto it = lives.find(serial);
        if (it != lives.end()) {
            if (it->second.used) return;   // (another thread's first use of it came first)
            it->second.used = true;
            l = it->second, known = true;
        }
    }
    census.used++;
    (np == NeedProgram::Ready ? census.used_ready : np == NeedProgram::Loaded ? census.used_loaded
     : np == NeedProgram::Translated ? census.used_translated : census.used_failed)++;
    (pp == NeedPipeline::None ? census.pipe_none : pp == NeedPipeline::Ready ? census.pipe_ready
     : pp == NeedPipeline::Cache ? census.pipe_cache : pp == NeedPipeline::Compiled ? census.pipe_compiled
     : pp == NeedPipeline::Made ? census.pipe_made : census.pipe_left_out)++;
    const uint64_t* codes = p ? p->codes : nullptr;
    if (!known) {
        census.used_unknown++;
        logf("vk: program life: first %s serial %llx t %.3f created unknown program %s pipeline %s ms %.2f key %016llx variant "
             "%016llx", compute ? "dispatch" : "draw", (unsigned long long)serial, secs(t0), prog_names[(int)np],
             pipe_names[(int)pp], ms_between(t0, t1), (unsigned long long)(p ? p->key : 0), (unsigned long long)(p ? p->variant : 0));
        return;
    }
    const double after = ms_between(l.created, t0);
    (after < 16.7 ? census.after_16 : after < 100.0 ? census.after_100 : after < 1000.0 ? census.after_1000 : census.after_more)++;
    // (the stages a draw reads are those of the create call: the keys of the program it drew with)
    const bool same = !codes || !codes[0] || !l.ok ||
                      (codes[0] == l.codes[0] && (l.compute || (codes[1] == l.codes[1] && codes[2] == l.codes[2])));
    census.used_codes_differ += !same;
    const bool long_frame = l.frame_ms >= kLoadGapMs;
    if (needy) census.needy++, census.needy_after_100 += after >= 100.0, census.needy_in_load += l.since_present >= kLoadGapMs || long_frame;
    logf("vk: program life: first %s serial %llx t %.3f after_create_ms %.1f create_since_present_ms %.1f create_frame_ms %.1f "
         "codes_same %d program %s pipeline %s ms %.2f key %016llx variant %016llx freed %d",
         compute ? "dispatch" : "draw", (unsigned long long)serial, secs(t0), after, l.since_present, l.frame_ms, (int)same,
         prog_names[(int)np], pipe_names[(int)pp], ms_between(t0, t1), (unsigned long long)(p ? p->key : 0),
         (unsigned long long)(p ? p->variant : 0), (int)l.is_freed);
}

void programs_census_log(const char* when) {
    if (!programs_life_on() && !programs_load_at_create()) return;
    const ProgramCensus& c = census;
    int64_t skips = 0, waits = 0;
    double wait_ms = 0;
    draw_stats3(&skips, &waits, &wait_ms);
    const auto n = [](const std::atomic<int64_t>& a) { return (long long)a.load(); };
    logf("vk: program census (%s): created %lld (%lld with stages; %lld with no present for 100 ms before, %lld in a frame of 100 ms or "
         "more; %.1f ms of the game's threads), freed %lld (%lld never used); first uses %lld: program ready %lld, loaded %lld, "
         "translated %lld, failed %lld; pipeline ready %lld, from a cache %lld, compiled %lld, made %lld, left out %lld, none %lld; "
         "%lld with no create call seen, %lld whose stages are not the create call's; after the create call: under 16.7 ms %lld, "
         "under 100 ms %lld, under 1 s %lld, longer %lld; needing work %lld (%lld of them 100 ms or more after the create call, %lld "
         "created in a load or a long frame); in play: %lld program records loaded (%.1f ms), %lld new graphics pipelines, pipelines "
         "from the driver's cache %lld, from the start's cache %lld, compiled %lld; %lld draws and dispatches left out, %lld waits "
         "(%.1f ms)",
         when, n(c.created), n(c.created_ok), n(c.created_in_load), n(c.created_long_frame), c.create_ns.load() / 1e6, n(c.freed),
         n(c.freed_undrawn), n(c.used), n(c.used_ready), n(c.used_loaded), n(c.used_translated), n(c.used_failed), n(c.pipe_ready),
         n(c.pipe_cache), n(c.pipe_compiled), n(c.pipe_made), n(c.pipe_left_out), n(c.pipe_none), n(c.used_unknown),
         n(c.used_codes_differ), n(c.after_16), n(c.after_100), n(c.after_1000), n(c.after_more), n(c.needy), n(c.needy_after_100),
         n(c.needy_in_load), n(c.play_loads), c.play_load_ns.load() / 1e6, n(c.play_pipes_new), n(c.play_from_driver),
         n(c.play_from_start), n(c.play_compiled), (long long)skips, (long long)waits, wait_ms);
    if (!programs_load_at_create()) return;
    double median = 0, p99 = 0, worst = 0;
    {
        std::lock_guard lk(load_ms_mu);
        if (!load_ms.empty()) {
            std::vector<float> v = load_ms;
            std::sort(v.begin(), v.end());
            median = v[v.size() / 2], p99 = v[std::min(v.size() - 1, v.size() * 99 / 100)], worst = v.back();
        }
    }
    size_t units = 0, ready = 0, loading = 0, alive = 0;
    {
        std::lock_guard lk(life_mu);
        units = table.units(), ready = table.count(program_life::State::Ready), loading = table.count(program_life::State::Loading);
        alive = table.programs();
    }
    logf("vk: program loads at create (%s): %lld queued, %lld loaded (median %.2f ms, 99th percentile %.2f ms, worst %.2f ms, %.0f "
         "ms and %.1f MB read in all); %lld programs (%lld of them compute variants without their code, %lld graphics programs no note names), %lld graphics pipelines (%lld not in a cache), %lld compute pipelines (%lld "
         "not in a cache); a first use ran %lld itself and waited for %lld (%.1f ms; %.6f ms in waits over %.0f ms before RAM "
         "filtering; %.6f ms of long waits not counted toward longshot_load_start.txt, the RAM short; prior strike %s); "
         "%lld pipelines made at create taken by "
         "draws; %lld create calls with nothing kept for their stages, %lld before the index; units %zu (%zu ready, %zu "
         "loading), %zu programs alive; %lld noted graphics pipeline probes deferred to first use",
         when, n(c.units_queued), n(c.units_loaded), median, p99, worst, c.load_ns.load() / 1e6, c.load_bytes.load() / 1048576.0,
         n(c.load_programs), n(c.load_light), n(c.load_unlisted), n(c.load_pipes), n(c.load_pipes_cold), n(c.load_computes), n(c.load_computes_cold),
         n(c.units_run_by_draw), n(c.units_waited), c.unit_wait_ns.load() / 1e6, wait_unfiltered_ns.load() / 1e6,
         load_default::kLongMs, wait_short_ns.load() / 1e6, struck_last_session.load() ? "yes" : "no",
         n(c.pipes_taken), n(c.units_nothing),
         n(c.units_early), units, ready, loading, alive, n(c.load_pipes_deferred));
    if (drop_loaded_modules_on())
        logf("vk: program loads at create (%s): %lld shader modules let go once their programs' noted pipelines were built, %lld "
             "programs' modules made again for a new pipeline state (RX_VK_DROP_LOADED_MODULES=0 keeps them)",
             when, n(c.load_modules_dropped), (long long)program_cache_remade());
    if (ids_on.load(std::memory_order_acquire))
        logf("vk: module identifiers (%s): %zu known, %lld learned in this run; %lld compute pipelines made by them at a create "
             "call, %lld asked that way were in no cache (their code read, as before)",
             when, ids.size(), n(ids_learned.load()), n(c.load_by_id), n(c.load_by_id_cold));
}

// ---- (longshot) The indexed descriptor arrays the programs declare (descriptor_array_census.h) ----
namespace {
std::mutex array_census_mu;
ArrayCensus array_census;
bool array_limits_known = false;
static_assert(ArrayCensus::kStageBits[0] == VK_SHADER_STAGE_VERTEX_BIT && ArrayCensus::kStageBits[1] == VK_SHADER_STAGE_FRAGMENT_BIT &&
              ArrayCensus::kStageBits[2] == VK_SHADER_STAGE_COMPUTE_BIT && ArrayCensus::kStageBits[3] == VK_SHADER_STAGE_TASK_BIT_EXT &&
              ArrayCensus::kStageBits[4] == VK_SHADER_STAGE_MESH_BIT_EXT);
} // namespace

void descriptor_arrays_note(const Program& p) {
    std::vector<std::string> lines;
    {
        std::lock_guard lk(array_census_mu);
        if (!array_limits_known) {   // (the device's, made before any program)
            const VkPhysicalDeviceLimits& l = dev.props.limits;
            array_census.limits = {l.maxPerStageDescriptorSamplers, l.maxPerStageDescriptorSampledImages, l.maxPerStageDescriptorStorageImages};
            array_limits_known = true;
        }
        for (size_t k = 0; k < p.stages.size(); k++) array_census.note(p.key, (uint32_t)k, p.stages[k].vk_stage, p.stages[k].info, lines);
    }
    for (const std::string& line : lines) logf("%s", line.c_str());
}

void descriptor_arrays_log(const char* when) {
    std::vector<std::string> lines;
    {
        std::lock_guard lk(array_census_mu);
        lines = array_census.summary(when);
    }
    for (const std::string& line : lines) logf("%s", line.c_str());
}

} // namespace mkwvk
