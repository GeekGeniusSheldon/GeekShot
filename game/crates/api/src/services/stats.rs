//! The renderer's frame statistics (`longshot/stats`, permission `stats.read`, and `stats.system` for the hardware's names;
//! #2434): the FPS counter's numbers, which
//! the system mod fps-counter draws, read from the renderer (`host_sys::settings_link::frame_stats`,
//! `MkwVkRenderer.frame_stats`, `game/settings_caps.h` `LsFrameStats`). Each read says how much it needs; the renderer
//! measures that much for a second after the last read that asked, and nothing while none does.

use host_sys::settings_link::{self as link, LsFrameStats, LsStatsColumn, c_text};

use crate::bindings::{
    DevStats, FrameParts, FrameStats, GraphColumn, RenderThreadParts, StatsApi, StatsDetail, SystemInfo,
};
use crate::call::CallCx;
use crate::error::ApiResult;

use super::Services;

/// The renderer's level (`LS_STATS_*`) for a detail.
fn level_of(d: StatsDetail) -> i32 {
    match d {
        StatsDetail::Fps => link::STATS_FPS,
        StatsDetail::FrameTime => link::STATS_FRAME_TIME,
        StatsDetail::Graph => link::STATS_GRAPH,
        StatsDetail::Breakdown => link::STATS_BREAKDOWN,
        StatsDetail::Dev => link::STATS_DEV,
    }
}

/// The detail of a level the renderer measured, `None` for nothing yet.
fn detail_of(level: u32) -> Option<StatsDetail> {
    Some(match level & 15 {
        1 => StatsDetail::Fps,
        2 => StatsDetail::FrameTime,
        3 => StatsDetail::Graph,
        4 => StatsDetail::Breakdown,
        5 => StatsDetail::Dev,
        _ => return None,
    })
}

/// A number the renderer gave, finite (the API's numbers never are NaN or an infinity).
fn num(v: f64) -> f64 {
    if v.is_finite() { v } else { 0.0 }
}

fn parts(p: &[f64]) -> FrameParts {
    let at = |i: usize| num(p.get(i).copied().unwrap_or(0.0));
    FrameParts {
        game: at(0),
        renderer: at(1),
        gpu_present: at(2),
        pacing: at(3),
        render_thread: at(4),
        gpu_fence: at(5),
        main_thread: at(6),
    }
}

fn rt_parts(p: &[f64]) -> RenderThreadParts {
    let at = |i: usize| num(p.get(i).copied().unwrap_or(0.0));
    RenderThreadParts { recording: at(0), gpu_slot: at(1), idle: at(2) }
}

fn column(c: &LsStatsColumn) -> GraphColumn {
    let wide = |v: &[f32]| v.iter().map(|&x| f64::from(x)).collect::<Vec<_>>();
    let shown = c.ms > 0.0;
    GraphColumn {
        // (a present's ns: far below 2^53 for centuries of uptime, and an int's range is checked)
        id: if shown { c.at_ns.clamp(0, (1 << 53) - 1) } else { 0 },
        ms: num(f64::from(c.ms.max(0.0))),
        parts: parts(&wide(&c.part)),
        render_thread: rt_parts(&wide(&c.rt)),
        marked: c.marked != 0,
    }
}

/// What a mod gets of the renderer's statistics, the fields past their detail 0, null or empty.
#[must_use]
pub(crate) fn frame_stats_of(s: &LsFrameStats) -> FrameStats {
    let level = s.detail & 15;
    let at_least = |l: i32| i64::from(level) >= i64::from(l);
    let by = c_text(&s.framegen_by);
    let dev = at_least(link::STATS_DEV).then(|| {
        let d = |i: usize| c_text(&s.dev[i]);
        // (DLSS 5's lines: "" while it does not run)
        let nr = |i: usize| Some(c_text(&s.nr[i])).filter(|t| !t.is_empty());
        DevStats {
            vram: d(0),
            vram_over: s.vram_over != 0,
            textures: d(1),
            draws: d(2),
            dispatches: d(3),
            passes: d(4),
            skipped: d(5),
            uploads: d(6),
            pipelines: d(7),
            slot_waits: d(8),
            submits: d(9),
            write_backs: d(10),
            nr_time: nr(0),
            nr_vram: nr(1),
        }
    });
    let breakdown = at_least(link::STATS_BREAKDOWN);
    let render = |i: usize| if s.detail & 16 != 0 { c_text(&s.render[i]) } else { String::new() };
    FrameStats {
        detail: detail_of(s.detail),
        fps: num(s.fps),
        game_fps: num(s.game_fps),
        frame_generation: s.framegen != 0,
        frame_generation_by: (s.framegen != 0 && !by.is_empty()).then_some(by),
        target_ms: num(s.target_ms),
        frame_ms: (at_least(link::STATS_FRAME_TIME) && s.frames > 0 && s.frame_ms > 0.0).then(|| num(s.frame_ms)),
        low_fps: num(s.low_fps),
        parts: if breakdown { parts(&s.part) } else { parts(&[]) },
        render_thread: (breakdown && s.render_thread != 0).then(|| rt_parts(&s.rt)),
        gpu_ms: if breakdown { num(s.gpu_ms) } else { 0.0 },
        shaders_built: if breakdown { i64::from(s.shaders_built.max(0)) } else { 0 },
        draws_left_out: if breakdown { i64::from(s.draws_left_out.max(0)) } else { 0 },
        scroll: num(s.scroll).clamp(0.0, 1.0),
        dev,
        render_size: render(0),
        render_upscale: render(1),
    }
}

/// What this PC renders with (`stats.system`); `None` before the renderer has filled it.
#[must_use]
pub(crate) fn system_of(s: &LsFrameStats) -> Option<SystemInfo> {
    let version = c_text(&s.version);
    (!version.is_empty()).then(|| SystemInfo {
        version,
        cpu: c_text(&s.cpu),
        gpu: c_text(&s.gpu),
        driver: c_text(&s.driver),
    })
}

/// The graph's columns, oldest first; none below `graph`.
#[must_use]
pub(crate) fn columns_of(s: &LsFrameStats) -> Vec<GraphColumn> {
    if s.detail & 15 >= 3 { s.columns.iter().map(column).collect() } else { Vec::new() }
}

impl StatsApi for Services {
    fn frame(&self, _cx: &mut CallCx<'_>, detail: StatsDetail, render: bool) -> ApiResult<Option<FrameStats>> {
        let ask = level_of(detail) | if render { link::STATS_RENDER } else { 0 };
        Ok(link::frame_stats(ask).map(|s| frame_stats_of(&s)))
    }

    fn graph(&self, _cx: &mut CallCx<'_>) -> ApiResult<Vec<GraphColumn>> {
        // (0: asks for nothing, the frame's read does)
        Ok(link::frame_stats(0).map(|s| columns_of(&s)).unwrap_or_default())
    }

    fn system(&self, _cx: &mut CallCx<'_>) -> ApiResult<Option<SystemInfo>> {
        // (0: asks for nothing; the renderer fills the names once any read has asked)
        Ok(link::frame_stats(0).and_then(|s| system_of(&s)))
    }
}

#[cfg(test)]
mod tests {
    use host_sys::settings_link::{LsFrameStats, put_text};

    use super::*;

    fn measured(detail: u32) -> LsFrameStats {
        let mut s =
            LsFrameStats { detail, fps: 143.6, game_fps: 71.8, framegen: 1, frames: 36, ..LsFrameStats::default() };
        s.frame_ms = 13.9;
        s.low_fps = 52.0;
        s.target_ms = 1000.0 / 144.0;
        s.part = [6.0, 2.0, 0.5, 4.0, 0.25, 0.75, 0.4];
        s.rt = [3.0, 1.0, 9.9];
        s.render_thread = 1;
        s.gpu_ms = 8.5;
        s.shaders_built = 3;
        s.columns[63] = LsStatsColumn { at_ns: 12_345, ms: 16.5, marked: 1, ..LsStatsColumn::default() };
        s.columns[63].part[0] = 10.0;
        s.vram_over = 1;
        put_text(&mut s.framegen_by, "DLSS FG");
        put_text(&mut s.dev[0], "5.2 of 7.8 GB");
        put_text(&mut s.dev[10], "1.5 MB");
        put_text(&mut s.version, "Longshot v2.0.5");
        put_text(&mut s.gpu, "NVIDIA GeForce RTX 3090");
        put_text(&mut s.render[0], "Render 2560x1440");
        s
    }

    #[test]
    fn each_level_holds_its_fields_and_none_past_it() {
        let fps = frame_stats_of(&measured(1));
        assert_eq!(fps.detail, Some(StatsDetail::Fps));
        assert_eq!((fps.fps, fps.game_fps, fps.frame_generation), (143.6, 71.8, true));
        assert_eq!(fps.frame_generation_by.as_deref(), Some("DLSS FG"));
        assert_eq!(fps.frame_ms, None, "the frame time is frameTime's");
        assert!(columns_of(&measured(1)).is_empty() && fps.dev.is_none() && fps.render_thread.is_none());
        assert_eq!((fps.parts.game, fps.gpu_ms, fps.shaders_built), (0.0, 0.0, 0));
        let sys = system_of(&measured(1)).expect("the version and hardware at every level");
        assert_eq!(
            (sys.version.as_str(), sys.gpu.as_str(), sys.cpu.as_str()),
            ("Longshot v2.0.5", "NVIDIA GeForce RTX 3090", "")
        );
        assert_eq!(system_of(&LsFrameStats::default()), None, "none before the renderer fills it");
        assert!(fps.render_size.is_empty(), "the render lines only when asked");

        let time = frame_stats_of(&measured(2));
        assert_eq!(time.frame_ms, Some(13.9));
        assert!(columns_of(&measured(2)).is_empty());

        let graph = columns_of(&measured(3));
        assert_eq!(graph.len(), 64);
        assert_eq!((graph[63].id, graph[63].ms, graph[63].marked), (12_345, 16.5, true));
        assert_eq!(graph[63].parts.game, 10.0);
        assert_eq!((graph[0].id, graph[0].ms), (0, 0.0), "a column with no frame");

        let parts = frame_stats_of(&measured(4));
        assert_eq!((parts.parts.game, parts.parts.main_thread, parts.gpu_ms, parts.shaders_built), (6.0, 0.4, 8.5, 3));
        assert_eq!(parts.render_thread.map(|r| r.idle), Some(9.9));
        assert!(parts.dev.is_none());

        let dev = frame_stats_of(&measured(5 | 16));
        let d = dev.dev.expect("the counters at dev");
        assert_eq!((d.vram.as_str(), d.vram_over, d.write_backs.as_str()), ("5.2 of 7.8 GB", true, "1.5 MB"));
        assert_eq!((dev.render_size.as_str(), dev.render_upscale.as_str()), ("Render 2560x1440", ""));
        assert_eq!((d.nr_time, d.nr_vram), (None, None), "no DLSS 5 lines while it does not run");
    }

    #[test]
    fn dlss5_lines_at_dev_while_it_runs() {
        let mut s = measured(5);
        put_text(&mut s.nr[0], "1.8 ms");
        put_text(&mut s.nr[1], "0.42 GB");
        let d = frame_stats_of(&s).dev.expect("the counters at dev");
        assert_eq!((d.nr_time.as_deref(), d.nr_vram.as_deref()), (Some("1.8 ms"), Some("0.42 GB")));
        assert!(
            frame_stats_of(&{
                let mut b = s.clone();
                b.detail = 4;
                b
            })
            .dev
            .is_none(),
            "only at dev"
        );
    }

    #[test]
    fn nothing_measured_yet_and_numbers_not_finite() {
        let mut s = LsFrameStats { fps: f64::NAN, scroll: 7.0, ..LsFrameStats::default() };
        s.framegen_by[0] = b'x';
        let f = frame_stats_of(&s);
        assert_eq!(f.detail, None);
        assert_eq!((f.fps, f.scroll), (0.0, 1.0));
        assert_eq!(f.frame_generation_by, None, "who makes the frames only with frame generation on");
    }

    #[test]
    fn a_read_asks_the_renderer_for_its_detail() {
        assert_eq!(level_of(StatsDetail::Fps), 1);
        assert_eq!(level_of(StatsDetail::Dev), 5);
        link::fake_stats(Some(measured(3)));
        assert_eq!(link::frame_stats(level_of(StatsDetail::Graph) | link::STATS_RENDER).map(|s| s.detail), Some(3));
        assert_eq!(link::fake_stats_asked(), 3 | 16);
        let _ = link::frame_stats(0);
        assert_eq!(link::fake_stats_asked(), 3 | 16, "a read of 0 (the graph's) asks nothing");
        link::fake_stats(None);
        assert!(link::frame_stats(1).is_none(), "no renderer: null");
    }
}
