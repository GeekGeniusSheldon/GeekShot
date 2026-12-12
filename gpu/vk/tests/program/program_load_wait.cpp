// The load a create call queues and the first draw that needs it (vk_programs.cpp, RX_VK_LOAD=create): a first use before
// a worker began the job runs it, one during it waits; either way what the job read is published once when the wait returns.
#include "check.h"
#include "source_text.h"
#include "std_all.h"
#include <condition_variable>
#include "gpu/vk/program_life.h"

struct Program { uint64_t key = 0, variant = 1; };
std::mutex shader_mu, life_mu;
std::unordered_map<uint64_t, std::vector<std::unique_ptr<Program>>> programs;
struct {
    std::atomic<int64_t> load_pipes{0}, load_pipes_cold{0}, load_pipes_deferred{0};
    std::atomic<int64_t> units_loaded{0}, units_run_by_draw{0}, units_waited{0}, unit_wait_ns{0};
} census;
bool programs_life_flag = false;
void logf(const char*, ...) {}
using Clock = std::chrono::steady_clock;
#include "cut/program_load_types.inc"
program_life::Table table;
std::atomic<int> works{0}, reads{0}, probes{0};
std::atomic<bool> hold{false}, hold_read{false};
struct NoteAt { unsigned variant, at, key; };
struct PipeNote {};
using VkPipeline = int;
bool pipe_note_at(FILE*, unsigned, PipeNote*) {
    reads++;
    while (hold_read.load()) std::this_thread::yield();
    return true;
}
std::vector<uint64_t> deferred_keys;
void pipeline_defer(unsigned key) { deferred_keys.push_back(key); }
bool pipeline_keep_ready(unsigned, VkPipeline) { return true; }
template <class P> bool note_key_holds(const P&, const PipeNote&) { return true; }
struct {
    VkPipeline graphics(const Program&, const PipeNote&) {
        probes++;
        while (hold.load()) std::this_thread::yield();
        return 1;
    }
} source;
void load_work(LoadJob& job) {   // load_work's graphics-note loop over three notes of variants 1, 2, 1
    works++;
    const std::vector<NoteAt> list{{1, 0, 1}, {2, 1, 9}, {1, 2, 2}};
    struct { const std::vector<NoteAt> second; } records{list}, *notes = &records;
    auto note = std::make_unique<PipeNote>();
    FILE* notes_in = nullptr;
    const int reads_before = reads.load();
    int64_t bytes = 0;
    for (const uint64_t key : job.keys) {
        auto p = std::make_unique<Program>();
        p->key = key;
        size_t built = 0, left = 0;
#include "cut/program_load_notes.inc"
        (void)built, (void)left;
        job.made.push_back({key, std::move(p)});
    }
    CHECK(bytes == (reads.load() - reads_before) * (int64_t)sizeof(PipeNote));
}
void load_wait_note(int64_t) {}
#include "cut/program_load_functions.inc"

std::shared_ptr<LoadJob> queue_job(uint64_t unit, std::vector<uint64_t> keys) {
    {
        std::lock_guard lk(life_mu);
        REQUIRE(table.create(unit * 10, unit, true));
        table.loading(unit);
    }
    auto job = std::make_shared<LoadJob>();
    job->unit = unit, job->keys = std::move(keys);
    std::lock_guard lk(jobs_mu);
    for (const uint64_t key : job->keys) job_by_key[key] = job;
    jobs_in_flight.fetch_add(1);
    job_queue.push_back(job);
    return job;
}
void worker_takes(const std::shared_ptr<LoadJob>& job) {   // load_worker's body without its wait
    int queued = 0;
    if (!job->state.compare_exchange_strong(queued, 1)) return;
    load_work(*job);
    load_done(*job);
}
void wait_for(uint64_t key) {
    std::lock_guard lk(shader_mu);
    programs_load_wait(key);
}
using V = std::vector<uint64_t>;

TEST_CASE("a first use runs, waits for or finds the queued load") {
    wait_for(99);
    CHECK((works == 0 && programs.empty()));
    // before any worker: run by the draw, which defers every pipeline
    auto a = queue_job(1, {11, 12});
    wait_for(12);
    CHECK((programs[11].size() == 1 && programs[12].size() == 1));
    CHECK(deferred_keys == V{1, 2, 1, 2});
    CHECK((probes == 0 && reads == 0 && census.load_pipes_deferred == 4));
    CHECK((works == 1 && census.units_run_by_draw == 1 && census.units_waited == 0 && census.units_loaded == 1));
    CHECK((jobs_in_flight == 0 && job_by_key.empty() && table.find(1)->state == program_life::State::Ready));
    worker_takes(a);
    wait_for(11);
    CHECK((works == 1 && programs[11].size() == 1 && programs[12].size() == 1));
    // during a worker's run: the draw waits, then both keys are in the lists
    auto b = queue_job(2, {21, 22});
    hold = true;
    std::thread worker([&] { worker_takes(b); });
    while (!probes.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::thread release([&] {
        while (!b->draw_waiting.load()) std::this_thread::yield();
        hold = false;
    });
    {
        std::lock_guard lk(shader_mu);
        programs_load_wait(21);
        CHECK((programs[21].size() == 1 && programs[22].size() == 1));
    }
    worker.join(), release.join();
    CHECK(deferred_keys == V{1, 2, 1, 2, 2, 1, 2});
    CHECK((probes == 1 && census.load_pipes_deferred == 7));
    CHECK((works == 2 && census.units_waited == 1 && census.units_run_by_draw == 1 && programs[21].size() == 1));
    CHECK((census.units_loaded == 2 && jobs_in_flight == 0 && job_by_key.empty()));
    // finished before any draw asked: the worker took no picks' lock; the pick finds it with no wait counted
    auto c = queue_job(3, {31});
    worker_takes(c);
    CHECK((probes == 3 && works == 3 && census.units_loaded == 3 && table.find(3)->state == program_life::State::Ready));
    CHECK((programs.count(31) == 0 && jobs_in_flight == 1));
    wait_for(31);
    CHECK(programs[31].size() == 1);
    CHECK((works == 3 && census.units_waited == 1 && census.units_run_by_draw == 1 && jobs_in_flight == 0 && job_by_key.empty()));
    // a job that read nothing leaves the first-use path
    worker_takes(queue_job(4, {}));
    CHECK((table.find(4)->state == program_life::State::Created && table.use(4) == program_life::Use::Miss));
    CHECK(census.units_loaded == 3);
    // a draw arriving during the disk read: no speculative driver call, the pipeline is deferred
    auto e = queue_job(5, {51});
    const int before = reads.load();
    hold_read = true;
    std::thread reading([&] { worker_takes(e); });
    while (reads.load() == before) std::this_thread::yield();
    std::thread finish([&] {
        while (!e->draw_waiting.load()) std::this_thread::yield();
        hold_read = false;
    });
    wait_for(51);
    reading.join(), finish.join();
    CHECK((reads == before + 1 && probes == 3 && census.load_pipes_deferred == 9));
    CHECK(deferred_keys == V{1, 2, 1, 2, 2, 1, 2, 1, 2});
}

TEST_CASE("loads read prepared data only, and workers never take the picks' lock") {
    const std::string src = read_repo_file("gpu/vk/vk_programs.cpp");
    const std::string load = src_block(read_repo_file("gpu/vk/vk_progcache.cpp"),
        "void program_cache_load(uint64_t key, std::vector<std::unique_ptr<Program>>& variants, bool keep) {");
    CHECK(src_at(load, "if (!keep) programs_load_wait(key);") < src_at(load, "disk_records.find(key)"));
    const std::string work = src_block(src, "void load_work(LoadJob& job) {");
    for (const char* bad : {"translate", "seed_", "shader_mu", "programs[", "p->ready"}) CHECK_FALSE(src_has(work, bad));
    const std::string worker = src_block(src, "void load_worker(int index) {");
    CHECK_FALSE(src_has(worker, "shader_mu"));
    CHECK_FALSE(src_has(worker, "load_publish"));
    CHECK_FALSE(src_has(src_block(src, "void load_done(LoadJob& job) {"), "shader_mu"));
    CHECK_FALSE(src_has(src, "ready.store(false"));
}
