// The turf population (host_shaders/turf_population.comp's functions as C++, sim_turf_population.h): the fade from
// its start to the reach, a footprint's blades by its area, the budget's rings and dispatch, the presets and the
// automatic fade; and the actor's position taken at submission (vk_replay.cpp, cut), carried to the pools' writers.
#include "check.h"
#include "source_text.h"
#include "std_all.h"
#include <array>
#include "sim_turf_population.h"
using uint = unsigned;
#include "cut/turf_constants.inc"
uint counts[ring_capacity]{}, offsets[ring_capacity]{};
uint end_ring, demand, dispatch_words[4]{};
struct {
    uint quota, budget;
    float fade_start_fraction;
    float patch_radius_min, patch_radius_step, inverse_reference_radius;
    uint dispatch_base;
    float fade_power = 1.0f;
} pc;
float clamp(float x, float lo, float hi) { return std::clamp(x, lo, hi); }
float max(float a, float b) { return std::max(a, b); }
#include "cut/turf_shader_fns.inc"

namespace mkwvk::cxx_escape {
void spawn_needed(const char*, void(*)()) {}
}
namespace snapshot_test {
#include "cut/turf_actor_struct.inc"
;
struct FocalSnapshot {};
enum JobKind { JOB_SUBMIT };
struct nvn_tex {};
struct nvn_view {};
struct nvn_samp_par {};
struct nvn_prog {};
#include "cut/turf_job.inc"
;

float live_x = 0;
bool live_valid = false;
bool actor_path = true, asynchronous = false, ordered = true;
int reads = 0;
int read_actor(float position[3]) {
    reads++;
    if (!live_valid) return 0;
    position[0] = live_x;
    position[1] = live_x + 1;
    position[2] = live_x + 2;
    return 1;
}
struct Host { uint32_t version = 81; int (*turf_actor_position)(float[3]) = read_actor; } test_host, *host = &test_host;
bool sim_turf_pools_on() { return actor_path; }
bool async_on() { return asynchronous; }
bool sync_waits_on() { return ordered; }
struct FpsRender {};
struct ReplayPin {};
std::mutex sync_order_mu, submit_order_mu;
std::map<uint64_t, uint64_t> q_last, value_queue;
uint64_t q_values = 0;
void memory_capture_submit() { live_x += 100; live_valid = false; }
uint64_t memory_check_capture_seq() { return 0; }
void memory_check_expect_capture(uint64_t) {}
void gf_note_value(uint64_t) {}
void sync_watch() {}
std::atomic<bool> order_watch_on{false};   // (#2030: whether the watch sleeps until a queue stops, stored before it starts)
bool sync_watch_event_on() { return false; }
void update_blocked() {}
bool bh_note_waits(const uint64_t*, int, std::vector<uint64_t>* list) { return list != nullptr; }
int occ_list_mode() { return 1; }
bool occ_can_list() { return true; }
bool occ_log_on() { return false; }
int64_t bh_now() { return 0; }
struct {
    std::atomic<uint64_t> submits, submit_ns;
    std::atomic<size_t> live_bytes, peak_live_bytes;
} occ_list_st;
void occ_list_take(std::vector<uint64_t>&) {}
TurfActorSnapshot synchronous_snapshot;
FocalSnapshot capture_focal_state() { return {}; }
void submit_job(std::vector<uint64_t>&, uint64_t, uint64_t, const TurfActorSnapshot& snapshot,
                const FocalSnapshot&, const std::vector<uint64_t>* = nullptr) {
    synchronous_snapshot = snapshot;
}
void do_submit(const uint64_t*, int, const TurfActorSnapshot& snapshot, const FocalSnapshot&) {
    synchronous_snapshot = snapshot;
}
Job pending{JOB_SUBMIT};
void enqueue(Job job) { pending = std::move(job); }
#include "cut/turf_submit.inc"

void check() {
    const uint64_t commands = 123;
    live_x = 10;
    live_valid = true;
    submit_q(&commands, 1, 7);
    CHECK((synchronous_snapshot.valid && synchronous_snapshot.position[0] == 10 &&
           synchronous_snapshot.position[1] == 11 && synchronous_snapshot.position[2] == 12));
    ordered = false;
    live_x = 20;
    live_valid = true;
    submit_q(&commands, 1, 7);
    CHECK((synchronous_snapshot.valid && synchronous_snapshot.position[0] == 20));
    asynchronous = true;
    live_x = 30;
    live_valid = true;
    submit_q(&commands, 1, 7);
    const Job first = std::move(pending);
    submit_q(&commands, 1, 7);
    CHECK((first.turf_actor.actor_turf && first.turf_actor.valid && first.turf_actor.position[0] == 30 &&
           first.handles[0] == commands));
    CHECK((pending.turf_actor.actor_turf && !pending.turf_actor.valid));
    actor_path = false;
    submit_q(&commands, 1, 7);
    CHECK((reads == 4 && !pending.turf_actor.actor_turf && !pending.turf_actor.valid));
}
}

namespace pool_writer_test {
using snapshot_test::TurfActorSnapshot;
struct NvnState { uint64_t first, second; };
struct Stage {};
struct Pool { uint64_t addr; bool actor_contents = false; };
std::vector<Pool> sim_turf_private[2]{{}, {{0x1000}, {0x2000}, {0x3000}, {0x4000}}};
std::map<uint64_t, TurfActorSnapshot> sim_turf_blade_writers;
std::atomic<bool> sim_turf_actor_seen{false};
std::mutex sim_turf_mu;
void logf(const char*, ...) {}
uint64_t turf_list_address(const NvnState& s, const Stage&, uint32_t offset) {
    CHECK((offset == 0x60 || offset == 0x70));
    return offset == 0x60 ? s.first : s.second;
}
#include "cut/turf_writer.inc"

void check() {
    constexpr NvnState first{0x1000, 0x2000}, second{0x3000, 0x4000};
    const Stage stage;
    const TurfActorSnapshot stock, actor{{1.0f, 2.0f, 3.0f}, true, true};
    const uint64_t blade1 = 0x6000, blade2 = 0x7000;
    CHECK((!turf_select_blade_writer(blade1, stock)));
    CHECK((!turf_blade_writer(blade1).actor_turf));
    CHECK((turf_select_blade_writer(blade1, actor)));
    CHECK((turf_select_blade_writer(blade2, actor)));
    CHECK((turf_blade_writer(blade1).valid && turf_blade_writer(blade1).position[1] == 2.0f));
    CHECK((!turf_select_blade_writer(blade1, stock)));
    CHECK((!turf_blade_writer(blade1).actor_turf && turf_blade_writer(blade2).actor_turf));
    CHECK((!turf_select_blade_writer(0, actor) && !turf_blade_writer(0).actor_turf));

    turf_note_pool_writer(first, stage, false);
    CHECK((!turf_mesh_uses_actor(0x1000)));
    turf_note_pool_writer(first, stage, true);
    CHECK((turf_mesh_uses_actor(0x1000) && turf_mesh_uses_actor(0x2000)));
    CHECK((!turf_mesh_uses_actor(0) && !turf_mesh_uses_actor(0x3000) && !turf_mesh_uses_actor(0x5000)));
    turf_note_pool_writer(second, stage, true);
    turf_note_pool_writer(first, stage, false);
    CHECK((!turf_mesh_uses_actor(0x1000) && !turf_mesh_uses_actor(0x2000)));
    CHECK((turf_mesh_uses_actor(0x3000) && turf_mesh_uses_actor(0x4000)));
    turf_note_pool_writer(first, stage, true);
    CHECK((turf_mesh_uses_actor(0x1000) && turf_mesh_uses_actor(0x2000)));
}
}


TEST_CASE("the actor's position is taken at submission; the pools' writers") {
    snapshot_test::check();
    pool_writer_test::check();
}

TEST_CASE("the fade, the footprints, the budget's rings, the presets and the automatic fade") {
    pc = {80, 10000000, 0.25f};
    for (float reach : {64.0f, 100.0f}) {
        CHECK((density_at(0.0f) == 80.0f));
        CHECK((density_at((reach * 0.25f) / reach) == 80.0f));
        CHECK((density_at((reach * 0.625f) / reach) == 40.0f));
        CHECK((density_at(1.0f) == 0.0f));
    }
    pc.fade_start_fraction = 0.0f;
    CHECK((density_at(0.5f) == 40.0f));
    CHECK((density_at(1.1f) == 0.0f));
    pc.fade_start_fraction = 0.25f;
    pc.fade_power = 3.0f;
    CHECK((density_at(0.2f) == 80.0f && density_at(0.25f) == 80.0f));
    CHECK((density_at(0.625f) == 10.0f && density_at(1.0f) == 0.0f));
    pc.fade_power = 1.0f;

    const auto requested = [](float fade_start) {
        pc.fade_start_fraction = fade_start;
        uint count = 0;
        for (uint n = 0; n < 86; ++n) {
            const float d = (float(n) + 0.5f) / 86.0f;
            for (uint dither = 0; dither < dither_bins; ++dither)
                count += blade_count(footprint_density(density_at(d), footprint_bins - 1), dither);
        }
        return count;
    };
    constexpr float fade_start = mkwvk::sim_turf_population::max_fade_start / 100.0f;
    static_assert(fade_start == 0.43f);
    pc.fade_power = mkwvk::sim_turf_population::applied_fade_power(1);
    const uint near_fade = requested(0.06f);
    const uint far_fade = requested(fade_start);
    CHECK((near_fade < far_fade * 4 / 5));
    pc.fade_start_fraction = 0.0f;
    CHECK((density_at(0.0f) == 80.0f && density_at(0.01f) < 80.0f && density_at(1.0f) == 0.0f));

    // A narrow footprint uses a quarter of the blades for half the radius.
    pc.patch_radius_min = 0.0f;
    pc.patch_radius_step = 0.8f / 255.0f;
    pc.inverse_reference_radius = 2.5f;
    pc.quota = 80;
    const uint half_radius = footprint_bin(64);
    const uint full_radius = footprint_bin(128);
    const uint smallest = footprint_bin(1);
    CHECK((full_radius == footprint_bins - 1));
    CHECK((blade_count(footprint_density(80.0f, full_radius), 0) == 80));
    CHECK((blade_count(footprint_density(80.0f, half_radius), 0) == 20));
    CHECK((blade_count(footprint_density(80.0f, smallest), 0) == 10));
    CHECK((blade_count(footprint_density(40.0f, smallest), 0) == 5));
    CHECK((blade_count(footprint_density(0.0f, smallest), dither_bins - 1) == 0));
    CHECK((blade_count(footprint_density(0.0f, half_radius), dither_bins - 1) == 0));
    using mkwvk::sim_turf_population::max_blades_per_patch;
    pc.quota = max_blades_per_patch;
    pc.fade_start_fraction = fade_start;
    CHECK((blade_count(footprint_density(density_at(fade_start), full_radius), 0) == 150));
    CHECK((density_at(0.5f) < 150.0f));
    CHECK((blade_count(footprint_density(density_at((fade_start + 1.0f) * 0.5f), full_radius), 0) == 63));
    CHECK((density_at(1.0f) == 0.0f));
    CHECK((blade_count(footprint_density(density_at(fade_start), smallest), 0) == 18));
    pc.quota = 16;
    CHECK((blade_count(footprint_density(16.0f, smallest), 0) == 5));
    pc.quota = 3;
    CHECK((blade_count(footprint_density(3.0f, smallest), 0) == 3));
    pc.quota = 0;
    CHECK((footprint_density(0.0f, smallest) == 0.0f));

    counts[0] = 65;
    counts[2] = 45;
    counts[3] = 3;
    for (const auto& [budget, rings, blades] : {std::array{113u, 4u, 113u}, std::array{110u, 3u, 110u},
                                               std::array{109u, 2u, 65u}, std::array{64u, 0u, 0u}}) {
        pc.budget = budget;
        std::fill_n(offsets, 4, UINT32_MAX);
        assign_ring_offsets(4);
        CHECK((demand == 113 && end_ring == rings));
        CHECK((dispatch_words[0] == (blades + 63) / 64 && dispatch_words[3] == blades));
        uint first = 0;
        for (uint ring = 0; ring < 4; ++ring) {
            CHECK((offsets[ring] == (ring < rings ? first : UINT32_MAX)));
            first += counts[ring];
        }
    }
    using mkwvk::sim_turf_population::AutoFade;
    using mkwvk::sim_turf_population::Limits;
    constexpr Limits roomy{34'000'000, 35'000'000, 36'000'000};
    static_assert(roomy.capacity() == 34'000'000);
    constexpr uint32_t limit = 65'535;
    using namespace mkwvk::sim_turf_population;
    static_assert(default_settings.density == 55 && default_settings.reach == 41 && default_settings.fade_start == 0);
    constexpr auto off = preset_settings(0, {70, 57, 12});
    static_assert(off.density == 0 && off.reach == 57 && off.fade_start == 12);
    static_assert(matching_preset(off) == 0);
    static_assert(matching_preset({30, 20, 0}) == 1);
    // Finer-pitch atlases (e.g. Market_Child's 0.125 vs Hyrule Field's 0.25) scale quota by area (pitch / 0.25)^2.
    CHECK((pitch_scaled_quota(150, 0.25f, true) == 150));
    CHECK((pitch_scaled_quota(150, 0.125f, true) == 38));
    CHECK((pitch_scaled_quota(55, 0.125f, true) == 14));
    CHECK((pitch_scaled_quota(150, 0.50f, true) == 150));
    CHECK((pitch_scaled_quota(150, 0.0f, false) == 150));
    CHECK((pitch_scaled_quota(1, 0.125f, true) == 1));
    CHECK((pitch_scaled_quota(0, 0.125f, true) == 0));
    static_assert(matching_preset(default_settings) == default_preset);
    static_assert(matching_preset({150, 50, 20}) == 3);
    static_assert(matching_preset({150, 100, 43}) == preset_count - 1);
    static_assert(matching_preset({70, 35}) == custom_preset);
    static_assert(matching_preset({30, 20, 12}) == custom_preset);
    static_assert(matching_preset({55, 41, 12}) == custom_preset);
    static_assert(matching_preset({150, 50, 0}) == custom_preset);
    static_assert(matching_preset({150, 100, 20}) == custom_preset);
    static_assert(preset_settings(1, {70, 57, 12}).fade_start == 0);
    static_assert(preset_settings(default_preset, {70, 57, 12}).fade_start == 0);
    static_assert(preset_settings(3, {55, 41, 12}).fade_start == 20);
    static_assert(preset_settings(4, {55, 41, 12}).fade_start == 43);
    static_assert(step_preset(custom_preset, 1) == 0 && step_preset(custom_preset, -1) == preset_count - 1);
    static_assert(step_preset(0, -1) == preset_count - 1 && step_preset(preset_count - 1, 1) == 0);
    constexpr auto key = pack_settings(default_settings);
    constexpr auto later_start = pack_settings({55, 41, 12});
    static_assert(key != later_start && pack_settings({0, 1, 0}) != 0);
    constexpr auto decoded = unpack_settings(later_start);
    static_assert(decoded.density == 55 && decoded.reach == 41 && decoded.fade_start == 12);
    static_assert(applied_fade_power(2) > applied_fade_power(1));
    AutoFade fade;
    CHECK((fade.begin(key, 100) == 1));
    fade.observe(key, 1, 100, limit - 1, limit);
    fade.observe(key, 1, 101, limit, limit);
    CHECK((fade.begin(key, 102) == 1 && fade.trigger_groups == 0));
    fade.observe(key, 1, 102, limit + 1, limit);
    CHECK((fade.begin(key, 103) == 2 && fade.trigger_groups == limit + 1));
    fade.observe(key, 1, 102, 70'000, limit);  // queued sample from the old curve
    CHECK((fade.begin(key, 103) == 2));
    for (uint frame : {281u, 461u, 10'000u}) {
        fade.observe(key, 2, frame, 30'000, limit);
        CHECK((fade.begin(key, frame + 1) == 2));
    }
    fade.observe(key, 2, 10'001, limit + 50, limit);
    CHECK((fade.begin(key, 10'002) == 3 && fade.trigger_groups == limit + 1));
    CHECK((fade.begin(later_start, 10'003) == 1));
    fade.observe(key, 1, 10'003, limit + 1, limit);  // queued sample from the old settings
    CHECK((fade.begin(later_start, 10'004) == 1 && fade.trigger_groups == 0));
}

TEST_CASE("the actor's snapshot is carried from submission to the population; the replay never reads it live") {
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp"), draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK_FALSE(src_has(src_block(draw, "bool turf_populate("), "host->turf_actor_position"));
    CHECK_FALSE(src_has(src_block(draw, "void vrs_dispatch_adaptive("), "host->focal_state"));
    const std::string cap_focal = src_block(replay, "FocalSnapshot capture_focal_state(");
    const std::string want_focal = src_block(draw, "bool vrs_focal_capture_wanted(");
    CHECK((src_has(cap_focal, "vrs_focal_capture_wanted()") && src_has(cap_focal, "g_focal_cut_gen")));
    CHECK((src_has(want_focal, "dev.vrs_attach_storage") && src_has(want_focal, "dev.push_descriptor")));
    const struct { std::string text; std::vector<const char*> has; } sites[] = {
        {src_block(replay, "void submit_q("), {"capture_turf_actor()", "capture_focal_state()",
                                                "submit_job(h, value, queue, turf_actor, focal_state)",
                                                "return do_submit(handles, n, turf_actor, focal_state)",
                                                "j.turf_actor = capture_turf_actor()",
                                                "j.focal_state = capture_focal_state()"}},
        {replay, {"submit_job(j.handles, j.value, j.queue, j.turf_actor, j.focal_state, "}},
        {src_block(replay, "void submit_job("), {"push_back({std::move(handles), value, turf_actor, focal_state})"}},
        {src_block(replay, "bool run_submit("), {"q.turf_actor = turf_actor", "q.focal_state = focal_state",
                                                  "replay_handle(cmd,", "turf_actor, focal_state, may_stop);"}},
        {src_block(replay, "void resume_queue("), {"q.focal_state, q.cb", "s.focal_state, 0"}},
        {src_block(replay, "void bench_replay("), {"submit.turf_actor, submit.focal_state"}},
        {draw, {"if (turf_select_blade_writer(list, turf_actor)) return;", "turf_populate(cmd, s, *turf_pool, indirect, blade_writer"}},
    };
    for (const auto& s : sites)
        for (const char* n : s.has) CHECK_MESSAGE(src_has(s.text, n), n);
}
