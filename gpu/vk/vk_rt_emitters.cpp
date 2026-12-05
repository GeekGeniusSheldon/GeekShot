// The lantern lights (vk_rt_emitters.h, rt_emitters_policy.h): the hooks read the game's state and tell the policy's rules about it. draw (a draw into the scene's colour) finds the
// lanterns' bulbs, camera (the scene's camera each frame) says when another area is loaded, grid_frame hands out the lights for the passes. Nothing here runs with the row off: the
// callers ask wanted(), one load. The state is made the first time a draw is looked at. Everything is on the replay thread (the draw hooks and the passes are).
#include "vk_rt_emitters.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

#include "rt_emit_islands.h"
#include "rt_lamp_match.h"
#include "rt_light_grid.h"
#include "vk_internal.h"   // (memory_read_as_submitted: the game's light table)
#include "vk_rt_emit.h"
#include "vk_texture.h"

namespace mkwvk::rt::emitters {
namespace {

struct State {
    rt_emitters::List list;
    rt_grid::Book book;                   // (the lights the grid holds, with their fades)
    uint64_t grid_frame = ~0ull;          // (the frame the book was last updated for)
    std::chrono::steady_clock::time_point grid_time{};
    rt_emitters::Stats stats;
    uint64_t frame = ~0ull, frames = 0;   // (the frame of the last hook call; frames seen since the last status line)
    uint64_t last_camera_frame = 0;
    float last_eye[3]{};
    uint32_t told_new = 0;
    bool told_start = false;
    rt_lamp_match::Matcher lamps;         // (the game's own lamps, read from its light table: a bulb with one is not ours to light)
    uint64_t lamps_read_frame = ~0ull;    // (the frame the table was read for)
    uint32_t lamps_reads = 0;             // (tries this frame)
    uint64_t lamped = 0, lamp_lists = 0, lamp_unread = 0;   // (lights left out for a game lamp, tables read, frames the table could not be read; since the last status line)
    uint32_t told_lamped = 0;
    bool told_lamps = false;
    // the glowing surfaces (panes): a draw's shapes by its geometry's key (a static draw's triangles are read once), and the reads this frame
    std::unordered_map<uint64_t, std::vector<rt_emitters::PaneDraw>> islands;
    uint64_t island_frame = ~0ull;
    uint32_t island_reads = 0, told_pane_refusals = 0;
    std::unordered_map<uint64_t, uint32_t> pane_programs;   // (programs that glowed: how many draws each, for the log)
    uint32_t told_panes = 0;
};
State& st() {
    static State& s = *new State;   // (made at the first draw looked at, kept for the run)
    return s;
}

constexpr uint32_t kLogNew = 64;
constexpr uint32_t kLampTableBytes = 98368;   // (a lit draw's storage buffer 1: the game's light table, vk_rt_lamps.cpp kTableBytes)
constexpr uint32_t kLampReads = 3;
constexpr size_t kIslandCacheMax = 4096;      // (geometries whose shapes are kept)
constexpr uint32_t kIslandReadsAFrame = 1;    // (draws whose triangles are read a frame: the vertices are read one by one, so a new draw waits for a later frame)
constexpr uint32_t kLogPanesProgram = 24;     // (glowing programs told, once each, with RX_VK_RT_LOG)            // (tries a frame while the table reads no lamp)   // (new lights told in full when RX_VK_RT_LOG is set)

/// The status line, every kLogEvery frames with a hook call (RX_VK_RT_LOG): the bulb draws, the lights made and let go, the draws refused by reason, the lights held, the grid
void tell(State& S, uint64_t frame) {
    const rt_emitters::Stats& n = S.stats;
    char line[800];
    int at = std::snprintf(line, sizeof line, "vk: rt lanterns: frame %llu: %llu unlit blended draws looked at, %llu new lights, %llu merged, %llu dropped (switched off), %llu particles' lights let go, "
                           "%llu let go with an area; refused:", static_cast<unsigned long long>(frame), static_cast<unsigned long long>(n.draws), static_cast<unsigned long long>(n.created),
                           static_cast<unsigned long long>(n.merged), static_cast<unsigned long long>(n.dropped), static_cast<unsigned long long>(n.particles),
                           static_cast<unsigned long long>(n.cleared));
    for (uint32_t v = 1; v < rt_emitters::kVerdicts && at > 0 && static_cast<size_t>(at) < sizeof line; v++)
        if (n.verdicts[v]) at += std::snprintf(line + at, sizeof line - static_cast<size_t>(at), " %s %llu", rt_emitters::verdict_name(v), static_cast<unsigned long long>(n.verdicts[v]));
    if (at > 0 && static_cast<size_t>(at) < sizeof line)
        at += std::snprintf(line + at, sizeof line - static_cast<size_t>(at), "; glowing surfaces: %llu lit draws of a glowing program, %llu shapes' triangles read, %llu from the cache, %llu draws left for a later frame, %llu panes left out for a bulb",
                            static_cast<unsigned long long>(n.lit_draws), static_cast<unsigned long long>(n.pane_islands_read), static_cast<unsigned long long>(n.pane_islands_cached),
                            static_cast<unsigned long long>(n.pane_deferred), static_cast<unsigned long long>(n.panes_covered));
    if (at > 0 && static_cast<size_t>(at) < sizeof line) at += std::snprintf(line + at, sizeof line - static_cast<size_t>(at), "; %zu lights held", S.list.size());
    if (const rt_emitters::Emitter* b = S.list.brightest(); b && at > 0 && static_cast<size_t>(at) < sizeof line)
        std::snprintf(line + at, sizeof line - static_cast<size_t>(at), ", brightest colour %.4g %.4g %.4g at %.2f %.2f %.2f radius %.3f range %.2f (program %016llx)", static_cast<double>(b->colour[0]),
                      static_cast<double>(b->colour[1]), static_cast<double>(b->colour[2]), static_cast<double>(b->place[0]), static_cast<double>(b->place[1]), static_cast<double>(b->place[2]),
                      static_cast<double>(b->radius), static_cast<double>(b->range), static_cast<unsigned long long>(b->program));
    logf("%s", line);
    const rt_grid::Stats& g = S.book.grid().stats;
    const rt_grid::BookStats b = S.book.take_stats();
    logf("vk: rt lanterns: the light grid: %u lights in it (%u fading, %u over the capacity %u), %u cells of %.1f m, the most lights in one cell %u (a cell holds %u), %u cells overflowed and dropped %u entries, "
         "buffer %.2f MB; %u rebuilds since the last line, %.3f ms in all (the last %.3f ms)", g.lights, b.fading, S.book.over_capacity(), S.book.params().capacity, g.cells,
         static_cast<double>(S.book.params().cell), g.most, S.book.params().per_cell, g.overflowed, g.dropped, static_cast<double>(g.bytes) / 1048576.0, b.rebuilds, b.rebuild_ms, b.last_ms);
    logf("vk: rt lanterns: the game's lamps: %zu in the last table read, %llu tables read and %llu lights left out for a lamp of the game's within %.2f m since the last line, %llu frames the table was not read",
         S.lamps.lamps(), static_cast<unsigned long long>(S.lamp_lists), static_cast<unsigned long long>(S.lamped), static_cast<double>(rt_lamp_match::kReach),
         static_cast<unsigned long long>(S.lamp_unread));
    S.lamp_lists = S.lamped = S.lamp_unread = 0;
    S.stats = {};
}

/// A lit draw (it binds the game's light table): the table's lamps for the frame's matching, read once a frame (a few tries while a read finds no lamp)
void read_lamps(State& S, const NvnState& s, uint64_t frame) {
    if (s.ssbo[1][1].size != kLampTableBytes || !s.ssbo[1][1].addr) return;
    if (S.lamps_read_frame != frame) S.lamps_read_frame = frame, S.lamps_reads = 0;
    if (S.lamps_reads >= kLampReads) return;
    S.lamps_reads++;
    static thread_local std::vector<float> table;
    table.resize(static_cast<size_t>(rt_lamp_match::kRecords) * rt_lamp_match::kRecordFloats);
    if (!memory_read_as_submitted(s.ssbo[1][1].addr, table.data(), table.size() * sizeof(float))) {
        S.lamp_unread++;
        return;
    }
    std::vector<rt_lamp_match::Lamp> found;
    rt_lamp_match::decode_table(table.data(), rt_lamp_match::kRecords, found);
    if (found.empty()) return;
    S.lamps.set_lamps(frame, found);
    S.lamps_reads = kLampReads;   // (read: no more this frame)
    S.lamp_lists++;
    if (!S.told_lamps) {
        S.told_lamps = true;
        logf("vk: rt lanterns: the game's light table read (frame %llu): %zu lamps; a bulb within %.2f m of one is left out of the light grid", static_cast<unsigned long long>(frame), found.size(),
             static_cast<double>(rt_lamp_match::kReach));
    }
}

/// A new frame: a particle's lights go, the status line comes
void frame_begin(State& S, uint64_t frame) {
    if (frame == S.frame) return;
    S.frame = frame;
    S.stats.particles += S.list.drop_particles(frame);
    if (++S.frames >= rt_emitters::kLogEvery) {
        S.frames = 0;
        if (log_on()) tell(S, frame);
    }
}

/// A light made: into the list, told when it is one of the first kLogNew new ones (RX_VK_RT_LOG)
void keep_light(State& S, uint64_t frame, const rt_emitters::Emitter& e) {
    bool is_new = false;
    const rt_emitters::Verdict r = S.list.note(frame, e, S.stats, &is_new);
    if (r != rt_emitters::kTaken) return void(S.stats.verdicts[r]++);
    if (!S.told_start) {
        S.told_start = true;
        logf("vk: rt lanterns: the first lantern light (the row is on; RX_VK_RT_LOG=1 tells the rest)");
    }
    if (!is_new || !log_on() || S.told_new >= kLogNew) return;
    S.told_new++;
    if (rt_emitters::is_pane(e)) {
        logf("vk: rt lanterns: new %s %u (program %016llx) at %.2f %.2f %.2f: normal %.2f %.2f %.2f, %.2f m2, bounds %.2f m, drawn colour %.4g %.4g %.4g, light colour %.4g %.4g %.4g, range %.2f m",
             rt_emitters::kind_name(e.kind), S.told_new, static_cast<unsigned long long>(e.program), static_cast<double>(e.place[0]), static_cast<double>(e.place[1]), static_cast<double>(e.place[2]),
             static_cast<double>(e.normal[0]), static_cast<double>(e.normal[1]), static_cast<double>(e.normal[2]), static_cast<double>(e.area), static_cast<double>(e.bound),
             static_cast<double>(e.shown[0]), static_cast<double>(e.shown[1]), static_cast<double>(e.shown[2]), static_cast<double>(e.colour[0]), static_cast<double>(e.colour[1]),
             static_cast<double>(e.colour[2]), static_cast<double>(e.range));
        return;
    }
    logf("vk: rt lanterns: new light %u (program %016llx) at %.2f %.2f %.2f: drawn colour %.4g %.4g %.4g, light colour %.4g %.4g %.4g, radius %.3f m, range %.2f m", S.told_new,
         static_cast<unsigned long long>(e.program), static_cast<double>(e.place[0]), static_cast<double>(e.place[1]), static_cast<double>(e.place[2]), static_cast<double>(e.shown[0]),
         static_cast<double>(e.shown[1]), static_cast<double>(e.shown[2]), static_cast<double>(e.colour[0]), static_cast<double>(e.colour[1]), static_cast<double>(e.colour[2]),
         static_cast<double>(e.radius), static_cast<double>(e.range));
}

/// A lit draw whose program glows by its own words (emit::lit_of): its flat shapes are area lights (rt_emitters_policy.h make_pane). The draw's triangles are read once for a static
/// draw (the shapes are kept by the geometry's key), at most kIslandReadsAFrame new draws a frame; a draw that has to wait is counted. A non-flat shape is no light: counted by verdict,
/// and the first programs that had one told with RX_VK_RT_LOG
void pane_draw(State& S, const NvnState& s, const Program& p, const DrawArgs& d, uint64_t frame) {
    if (s.color.blend_en & 1) return;   // (a surface the game draws opaque: a blended lit draw is a fade or a glass the scene's own light passes)
    if (s.nvattr >= 7) {   // (a skinned draw (a character): its vertices are placed by its bones, not by the object block's matrix: no surface of the world; vk_rt_scene.cpp skinned()'s test)
        const uint32_t joints = reinterpret_cast<const nvn_va_st*>(&s.vattr[6])->fmt;
        if (joints == NVN_FORMAT_RGBA16UI || joints == NVN_FORMAT_RGBA8UI || joints == NVN_FORMAT_R8UI || joints == NVN_FORMAT_R16UI || joints == NVN_FORMAT_RG8UI) return;
    }
    emit::Lit lit;
    if (emit::lit_of(s, p, lit) != emit::LitAnswer::kYes) return;
    if (!lit.view && lit.rgb[0] == 1.0f && lit.rgb[1] == 1.0f && lit.rgb[2] == 1.0f) return;   // (exactly white: the colour table's neutral entry, no glow colour: a frame's, a wall's)
    S.stats.lit_draws++;
    if (log_on() && S.pane_programs.size() < kLogPanesProgram && !S.pane_programs.count(p.key))
        logf("vk: rt lanterns: a lit program that glows by its own words is drawn: program %016llx, %s, folded colour %.4g %.4g %.4g%s (shape %016llx)", static_cast<unsigned long long>(p.key),
             lit.view ? "depends on the view (a window)" : "solid", static_cast<double>(lit.rgb[0]), static_cast<double>(lit.rgb[1]), static_cast<double>(lit.rgb[2]), lit.exact ? "" : ", a texture taken as 1",
             static_cast<unsigned long long>(lit.shape));
    S.pane_programs[p.key]++;
    const uint64_t geometry = emit::geometry_key(s, d);
    if (!geometry) return void(S.stats.verdicts[rt_emitters::kNoIslands]++);
    auto found = S.islands.find(geometry);
    if (found == S.islands.end()) {
        if (S.island_frame != frame) S.island_frame = frame, S.island_reads = 0;
        if (S.island_reads >= kIslandReadsAFrame) return void(S.stats.pane_deferred++);
        S.island_reads++;
        std::vector<float> world;
        std::vector<rt_emitters::PaneDraw> shapes;
        if (emit::triangles_of(s, d, true, rt_emitters::kDrawTrisMax, world)) shapes = rt_emitters::island_shapes(world, s.poly.front == NVN_FRONT_FACE_CCW);
        if (S.islands.size() >= kIslandCacheMax) S.islands.clear();
        found = S.islands.emplace(geometry, std::move(shapes)).first;   // (an empty list too: a draw that is not read is not read again)
        S.stats.pane_islands_read++;
    } else {
        S.stats.pane_islands_cached++;
    }
    if (found->second.empty()) return void(S.stats.verdicts[rt_emitters::kNoIslands]++);
    const View& v = view();
    for (const rt_emitters::PaneDraw& shape : found->second) {
        rt_emitters::PaneDraw pd = shape;
        for (int c = 0; c < 3; c++) pd.rgb[c] = lit.rgb[c];
        pd.view = lit.view;
        rt_emitters::Emitter e;
        const rt_emitters::Verdict verdict = rt_emitters::make_pane(pd, v.valid ? v.eye : nullptr, p.key, e);
        if (verdict == rt_emitters::kDim) S.stats.dropped += S.list.drop(e.key) ? 1 : 0;   // (the time of day dimmed it)
        if (verdict != rt_emitters::kTaken) {
            S.stats.verdicts[verdict]++;
            if ((verdict == rt_emitters::kNotFlat || verdict == rt_emitters::kWindowCurved) && log_on() && S.told_pane_refusals < kLogNew) {
                S.told_pane_refusals++;
                logf("vk: rt lanterns: a glowing shape is no pane (%s): program %016llx, %u triangles, %.2f m2, flatness %.2f, colour %.4g %.4g %.4g",
                     rt_emitters::verdict_name(verdict), static_cast<unsigned long long>(p.key), pd.surface.tris, static_cast<double>(pd.surface.area), static_cast<double>(pd.surface.flatness()),
                     static_cast<double>(lit.rgb[0]), static_cast<double>(lit.rgb[1]), static_cast<double>(lit.rgb[2]));
            }
            continue;
        }
        keep_light(S, frame, e);
    }
}

}  // namespace

void draw(const NvnState& s, const Program& p, const DrawArgs& d) {
    if (s.ssbo[1][1].size == kLampTableBytes) {   // (a lit draw: the game's own lamps, for the lights that have one; and a surface that glows by its own words)
        State& L = st();
        const uint64_t frame = texture_frame_no();
        frame_begin(L, frame);
        read_lamps(L, s, frame);
        pane_draw(L, s, p, d, frame);
        return;
    }
    if (!(s.color.blend_en & 1)) return;   // (a bulb is blended into the scene)
    State& S = st();
    emit::Unlit u;
    const emit::UnlitAnswer answer = emit::unlit_of(s, p, u);   // (a lit program, or one with a texture: the cheap tests are there)
    if (answer == emit::UnlitAnswer::kNo) return;
    const uint64_t frame = texture_frame_no();
    frame_begin(S, frame);
    if (answer == emit::UnlitAnswer::kUnread) return void(S.stats.verdicts[rt_emitters::kUnread]++);
    rt_emitters::BulbDraw b;
    std::memcpy(b.rgb, u.rgb, sizeof b.rgb);
    b.alpha = u.alpha, b.exact = u.exact, b.alpha_exact = u.alpha_exact, b.blended = u.blended, b.src = u.src, b.dst = u.dst;
    b.tris = d.count > 0 ? static_cast<uint32_t>(d.count / 3) : 0;
    const emit::Bounds bounds = emit::bounds_of(s, d, false);   // (the bulb's own vertex stage adds no origin)
    if (bounds.ok) {
        b.placed = true, b.radius = bounds.radius;
        for (int r = 0; r < 3; r++)
            b.centre[r] = bounds.m[4 * r] * bounds.centre[0] + bounds.m[4 * r + 1] * bounds.centre[1] + bounds.m[4 * r + 2] * bounds.centre[2] + bounds.m[4 * r + 3];
        b.radius *= std::max({std::sqrt(bounds.m[0] * bounds.m[0] + bounds.m[1] * bounds.m[1] + bounds.m[2] * bounds.m[2]),
                              std::sqrt(bounds.m[4] * bounds.m[4] + bounds.m[5] * bounds.m[5] + bounds.m[6] * bounds.m[6]),
                              std::sqrt(bounds.m[8] * bounds.m[8] + bounds.m[9] * bounds.m[9] + bounds.m[10] * bounds.m[10])});
    }
    S.stats.draws++;
    const View& v = view();
    rt_emitters::Emitter e;
    const rt_emitters::Verdict verdict = rt_emitters::make_bulb(b, v.valid ? v.eye : nullptr, p.key, e);
    if (verdict == rt_emitters::kDim) S.stats.dropped += S.list.drop(e.key) ? 1 : 0;   // (the time of day turned it out)
    if (verdict != rt_emitters::kTaken) return void(S.stats.verdicts[verdict]++);
    keep_light(S, frame, e);
}

void camera(const float eye[3], uint64_t frame) {
    State& S = st();
    if (S.last_camera_frame && rt_emitters::area_changed(eye, S.last_eye, frame, S.last_camera_frame)) {
        const uint32_t gone = S.list.clear();
        S.stats.cleared += gone;
        S.told_new = 0;
        S.lamps.clear();
        if (gone && log_on()) logf("vk: rt lanterns: another area (the camera moved, or the scene was away): %u lights let go", gone);
    }
    S.last_camera_frame = frame;
    std::memcpy(S.last_eye, eye, sizeof S.last_eye);
}

void grid_frame(GridFrame& io) {
    State& S = st();
    const uint64_t frame = texture_frame_no();
    frame_begin(S, frame);
    if (S.grid_frame != frame) {   // (once a frame: the fades move by the time between frames)
        const auto now = std::chrono::steady_clock::now();
        const double dt = S.grid_frame == ~0ull ? 0.0 : std::min(std::chrono::duration<double>(now - S.grid_time).count(), 0.25);
        S.grid_frame = frame, S.grid_time = now;
        std::vector<rt_emitters::Emitter> now_lights;
        S.list.lights(now_lights);
        if (const uint32_t out = rt_lamp_match::without_lamped(now_lights, S.lamps, frame)) {   // (the game lights these itself)
            S.lamped += out;
            if (log_on() && S.told_lamped < kLogNew) S.told_lamped++, logf("vk: rt lanterns: %u lights have a game lamp of their own this frame (frame %llu): left out", out, static_cast<unsigned long long>(frame));
        }
        S.stats.panes_covered += rt_emitters::without_covered(now_lights);   // (a lantern's flat glass: its bulb lights it)
        S.book.update(now_lights, rt_emitters::kGain, dt);
    }
    const rt_grid::Built& g = S.book.grid();
    io.lights_changed = io.lights_version != S.book.lights_version(), io.grid_changed = io.grid_version != S.book.grid_version();
    io.lights_version = S.book.lights_version(), io.grid_version = S.book.grid_version();
    if (io.grid_changed) io.head.assign(g.head, g.head + rt_grid::kHeadWords), io.table = g.table, io.indices = g.indices;
    if (io.lights_changed) io.lights = S.book.lights();
    io.count = S.book.count();
}

uint64_t grid_bytes() { return rt_grid::buffer_bytes(rt_grid::Params{}); }

uint32_t in_grid() { return st().book.count(); }

}   // namespace mkwvk::rt::emitters
