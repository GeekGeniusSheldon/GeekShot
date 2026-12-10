//! `longshot/benchmark` (#2501): the built-in benchmark's run for the system mod `system/benchmark`, over
//! [`crate::benchmark`] (the run, armed at `game_init`). The restart is the Mods tab's Restart now (`ModsTabHost`);
//! the clock's noon is the Cheats page's Time of day action (`game_core::debug`).

use crate::benchmark::{self, End};
use crate::bindings::BenchmarkApi;
use crate::call::CallCx;
use crate::error::{ApiError, ApiResult};
use crate::value::Json;

use super::Services;

impl Services {
    /// What an end does: the line on stderr (the builder reads it from the run's log), a short note in the log, then
    /// the quit or the restart.
    fn end(&self, taken: Option<(String, End)>) -> bool {
        let Some((line, end)) = taken else { return false };
        // (stderr itself: the host's log lines stop at 1 KB, the results do not)
        eprintln!("[benchmark] {line}");
        match end {
            End::Quit(code) => {
                host_sys::log::info(&format!("benchmark: the run ended: the game quits ({code})"));
                host_sys::run::quit(code);
            }
            End::Restart => match self.mods_tab_host() {
                Some(h) => {
                    host_sys::log::info("benchmark: the run ended: the game starts again into the player's own game");
                    h.restart();
                }
                None => host_sys::log::warn("benchmark: the run ended, but the game cannot start again from here"),
            },
        }
        true
    }
}

impl BenchmarkApi for Services {
    fn run(&self, _cx: &mut CallCx<'_>) -> ApiResult<Json> {
        // (a run that could not start clean, armed at game_init: it ends now, the game started again)
        if let Some(why) = benchmark::take_pending_stop() {
            self.end(benchmark::stop(&why));
        }
        // (a run stopped at its start is none to drive)
        match benchmark::run().filter(|_| !benchmark::stopped_at_start()) {
            Some(r) => Json::from_value(&serde_json::json!({
                "from": r.from.name(), "passes": r.passes, "preset": r.preset,
                "conflicts": benchmark::conflicts(),
            })),
            None => Ok(Json::null()),
        }
    }

    fn request(&self, _cx: &mut CallCx<'_>, passes: i64, preset: &str) -> ApiResult<bool> {
        let passes = u32::try_from(passes)
            .ok()
            .filter(|p| (1..=benchmark::PASSES_MAX).contains(p))
            .ok_or_else(|| ApiError::argument(format!("passes: 1 to {}", benchmark::PASSES_MAX)))?;
        let preset = match preset {
            "" => None,
            p if benchmark::PRESETS.contains(&p) => Some(p),
            p => {
                let shown: String = p.chars().take(40).collect();
                return Err(ApiError::argument(format!(
                    "preset: {shown:?} is none of {} (or \"\" for the player's own settings)",
                    benchmark::PRESETS.join(", ")
                )));
            }
        };
        let Some(host) = self.mods_tab_host() else { return Ok(false) };
        if !benchmark::write_request(&*self.disk, passes, preset) {
            host_sys::log::warn("benchmark: the request could not be written beside the saves");
            return Ok(false);
        }
        host_sys::log::info(&format!(
            "benchmark: asked for ({passes} pass{}, {}): the game starts again into it",
            if passes == 1 { "" } else { "es" },
            preset.unwrap_or("the player's own settings")
        ));
        host.restart();
        Ok(true)
    }

    fn noon(&self, _cx: &mut CallCx<'_>) -> ApiResult<bool> {
        if benchmark::run().is_none() {
            return Ok(false);
        }
        game_core::debug::queue_action(game_core::debug::HOUR_ACTION + 12);
        Ok(true)
    }

    fn finish(&self, _cx: &mut CallCx<'_>, result: &Json) -> ApiResult<bool> {
        let text = result.as_str();
        if text.len() > benchmark::RESULT_BYTES || !text.trim_start().starts_with('{') {
            return Err(ApiError::argument(format!(
                "result: an object, at most {} KB as JSON",
                benchmark::RESULT_BYTES / 1024
            )));
        }
        // (one line: the builder reads the line back)
        let line = text.replace(['\n', '\r'], " ");
        Ok(self.end(benchmark::finish(&line)))
    }

    fn stop(&self, _cx: &mut CallCx<'_>, why: &str) -> ApiResult<bool> {
        let n = why.chars().count();
        if !(1..=200).contains(&n) {
            return Err(ApiError::argument("why: 1 to 200 characters"));
        }
        Ok(self.end(benchmark::stop(why)))
    }

    fn copy(&self, _cx: &mut CallCx<'_>, text: &str) -> ApiResult<bool> {
        if text.len() > COPY_BYTES {
            return Err(ApiError::argument(format!("text: at most {} KiB", COPY_BYTES / 1024)));
        }
        // (a run with no window: the host drops it)
        host_sys::settings_link::clipboard_put(text);
        Ok(true)
    }

    fn play(&self, _cx: &mut CallCx<'_>, route: &str) -> ApiResult<bool> {
        if !benchmark::route_name_ok(route) {
            return Err(ApiError::argument("route: 1 to 64 of a-z, 0-9 and -"));
        }
        if benchmark::run().is_none() {
            return Ok(false);
        }
        let Some(bytes) = benchmark::route_bytes(route, &host_sys::paths::switch) else {
            host_sys::log::warn(&format!("benchmark: no route {route} in the benchmark's routes/"));
            return Ok(false);
        };
        let Some(path) = benchmark::write_route(&bytes) else {
            host_sys::log::warn("benchmark: the route could not be written beside the saves");
            return Ok(false);
        };
        // (the host plays a path it holds whole, in UTF-8: never a cut or a lossy one)
        let Some(path) = path.to_str().filter(|p| p.len() <= host_sys::movies::PATH_MAX) else {
            host_sys::log::warn(&format!(
                "benchmark: the route's path {} is not UTF-8 or longer than the {} bytes a playback takes",
                path.display(),
                host_sys::movies::PATH_MAX
            ));
            return Ok(false);
        };
        // (Follow, asked for whatever HOS_INPUT_VERIFY says: a route followed the same way on every PC; the host stops it
        // at its start, saying why, where Follow cannot be had)
        let r = host_sys::movies::play_follow(path);
        if r != 1 {
            host_sys::log::warn(&format!("benchmark: the route {route} was not played ({r})"));
        }
        Ok(r == 1)
    }

    fn playback(&self, _cx: &mut CallCx<'_>) -> ApiResult<Json> {
        Json::from_value(&playback_json(&host_sys::movies::status()))
    }

    fn open_logs(&self, _cx: &mut CallCx<'_>) -> ApiResult<bool> {
        Ok(self.mods_tab_host().is_some_and(|h| h.open_logs()))
    }
}

/// The most `copy` puts on the clipboard.
const COPY_BYTES: usize = 64 * 1024;

/// `benchmark.playback()`'s value: the playback now, or with none playing, the last one as it ended (`over`, `clean`)
/// until the next `play`.
fn playback_json(s: &host_sys::movies::Status) -> serde_json::Value {
    let playing = s.mode == host_sys::movies::PLAYING;
    let last = s.last.filter(|_| !playing);
    serde_json::json!({
        "playing": playing,
        "started": s.started,
        "held": s.held,
        "over": last.is_some(),
        "clean": last.is_some_and(|l| l.clean),
        "diverged": last.map_or(s.diverged, |l| l.diverged),
        "frame": last.map_or(s.frame, |l| l.frame),
        "end": last.map_or(s.end, |l| l.end),
        "corrections": last.map_or(s.syncs, |l| l.syncs),
        "why": s.why,
    })
}

#[cfg(test)]
mod tests {
    use super::playback_json;
    use host_sys::movies::{Ended, PLAYING, Status};

    #[test]
    fn a_poll_after_the_end_sees_how_it_ended() {
        let playing = Status { mode: PLAYING, started: true, frame: 40, end: 900, syncs: 3, ..Status::default() };
        let v = playback_json(&playing);
        assert_eq!(
            (v["playing"].as_bool(), v["over"].as_bool(), v["frame"].as_u64()),
            (Some(true), Some(false), Some(40))
        );
        // (ended cleanly: the host's playback reset, its end kept)
        let done = Status {
            last: Some(Ended { clean: true, diverged: false, frame: 900, end: 900, syncs: 7 }),
            ..Status::default()
        };
        let v = playback_json(&done);
        assert_eq!(v["playing"], false);
        assert_eq!(v["over"], true);
        assert_eq!(v["clean"], true);
        assert_eq!(
            (v["frame"].as_u64(), v["end"].as_u64(), v["corrections"].as_u64()),
            (Some(900), Some(900), Some(7))
        );
        // (diverged and stopped: not clean, with why)
        let bad = Status {
            why: "The playback stopped at frame 300 of 900 after it diverged.".into(),
            last: Some(Ended { clean: false, diverged: true, frame: 300, end: 900, syncs: 2 }),
            ..Status::default()
        };
        let v = playback_json(&bad);
        assert_eq!(
            (v["over"].as_bool(), v["clean"].as_bool(), v["diverged"].as_bool()),
            (Some(true), Some(false), Some(true))
        );
        assert!(v["why"].as_str().unwrap().contains("diverged"));
        // (nothing played yet)
        let v = playback_json(&Status::default());
        assert_eq!((v["over"].as_bool(), v["clean"].as_bool()), (Some(false), Some(false)));
    }
}
