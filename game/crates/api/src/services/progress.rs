//! `longshot/progress` (progress.toml): the Progress catalogue (the crate `progress`, which the launcher's modtool ops
//! read too) and each line's state in the save being played, evaluated here once for every mod.
//!
//! **Reads.** Nothing of the game is read while no mod asks. `states()` reads the catalogue's flags and placements at
//! once when it has nothing fresh (the first call after a save is loaded, or values over [`STALE_NS`] old), else it
//! answers from the last read and starts a new one. While a mod listens to `changed`, a read starts each [`EVERY_NS`].
//! A read is spread over frames ([`PART`] flags a frame, then the placements in a frame of their own) and works the
//! states out again only when a value differs from the last read; the lines whose state moved go to `changed`'s
//! listeners. A load of a save (storage's save serial) or the title screen drops what was read: the next read is the
//! save's states as a whole, told with no `previous`.
//!
//! **The placements.** The catalogue names them by map, actor and rank (`progress::resolve`), never by id: at the first
//! ask (a call, or a listener at a step) a thread of its own reads those maps' placements through the content reader
//! (the player's own game files, as `content.read.placements` reads them) and resolves them, once for the run. Until
//! then `states()` is null and `catalogue()` and `details()` wait.

use std::collections::HashMap;
use std::sync::{Arc, LazyLock, Mutex, OnceLock, PoisonError};

use game_sites::MainThread;

use crate::bindings::{
    EventId, GameMode, ProgressApi, ProgressChange, ProgressLineChange, ProgressState, ProgressTextOptions,
};
use crate::call::{CallCx, Promise};
use crate::error::{ApiError, ApiResult, ErrorClass};
use crate::script::ScriptHost;
use crate::value::{Json, ToValue, Value};

use super::Services;
use super::host::{ContentReader, ReadJob};

/// The flags one frame of a spread read reads (some 6 frames for the catalogue's).
const PART: usize = 64;
/// While a mod listens to `changed`: a read each second at most.
const EVERY_NS: i64 = 1_000_000_000;
/// Values older than this are read again whole, at once, by `states()`.
const STALE_NS: i64 = 3_000_000_000;
/// A spread read under way longer than this is taken for lost (a frame rate too low for it, a stall).
const LOST_NS: i64 = 2_000_000_000;

/// What the service keeps between frames.
#[derive(Default)]
pub(crate) struct ProgressService {
    /// The raw reads the states were worked out from (flags in the catalogue's `hashes` order, keys in its `keys`
    /// order), the states, when (the clock's ns) and in which save (storage's save serial).
    last: Option<Last>,
    /// A spread read under way: the flags read so far, its start and its save.
    reading: Option<Reading>,
    /// When the last spread read started (the clock's ns).
    started: i64,
    /// Changes found by a `states()` call's read, for the listeners at the next step.
    pending: Vec<ProgressLineChange>,
    /// The catalogue's placements resolved, or being resolved: from the first ask on.
    resolution: Option<Arc<Resolution>>,
}

/// The catalogue resolved against the player's game, and `catalogue()`'s and `details()`' answers, made once.
struct Resolved {
    c: progress::Catalogue,
    lines: Json,
    details: Json,
}

/// A resolution, shared with its thread: its result once there, and the calls waiting for it.
#[derive(Default)]
struct Resolution {
    done: OnceLock<Result<Resolved, String>>,
    /// `catalogue()` (false) and `details()` (true) calls made before it was done.
    waiting: Mutex<Vec<(Promise, bool)>>,
}

fn not_available(e: &str) -> ApiError {
    ApiError::new(ErrorClass::NotAvailable, format!("longshot/progress: its catalogue cannot be read: {e}"))
}

/// A call's promise settled from the resolution, which is done.
fn settle(r: &Resolution, promise: Promise, details: bool) {
    match r.done.get() {
        Some(Ok(d)) => promise.resolve(Value::Json(if details { d.details.clone() } else { d.lines.clone() })),
        Some(Err(e)) => promise.reject(not_available(e)),
        None => promise.reject(not_available("not resolved")),
    }
}

/// The resolution's end: its result kept, then the calls that waited for it settled (a call made from now on finds it
/// done, as it looks under the same lock: [`Services::progress_answer`]).
fn finish(r: &Resolution, result: Result<Resolved, String>) {
    if let Err(why) = &result {
        host_sys::log::warn(&format!("mods: longshot/progress: not available this run: {why}"));
    }
    let _ = r.done.set(result);
    let waiting = std::mem::take(&mut *r.waiting.lock().unwrap_or_else(PoisonError::into_inner));
    for (promise, details) in waiting {
        settle(r, promise, details);
    }
}

/// The shipped catalogue resolved from the placements `reader` reads (the player's game): a map or an actor it lacks
/// leaves the lines naming it never done (`progress::resolve`), told in the log.
fn resolve_with(reader: &dyn ContentReader) -> Result<Resolved, String> {
    let t0 = host_sys::time::now_ns();
    let wanted = progress::references(progress::SOURCE);
    let mut placements = progress::Placements::new();
    for (map, actor) in &wanted {
        // (whole: one of the actor's placements left out would move the next ones up a rank)
        let job = ReadJob::Placements { map: map.clone(), param: None, actor: Some(actor.clone()), whole: true };
        let rows = match reader.read(&job) {
            Ok(Some(json)) => serde_json::from_str::<Vec<serde_json::Value>>(&json).map_err(|e| e.to_string()),
            Ok(None) => Ok(vec![]),
            Err((_, why)) => Err(why),
        };
        match rows {
            // (a rank counts every placement: one without an id left out would move the next ones up a rank, onto
            // another chest or key, so the actor's placements are kept only when every one has its id)
            Ok(rows) => match rows.iter().map(|r| u64::from_str_radix(r["id"].as_str()?, 16).ok()).collect() {
                Some(ids) => {
                    placements.insert((map.clone(), actor.clone()), ids);
                }
                None => host_sys::log::warn(&format!(
                    "mods: longshot/progress: map {map}'s {actor}: a placement without an id, none of them ranked"
                )),
            },
            Err(why) => host_sys::log::warn(&format!("mods: longshot/progress: map {map}'s {actor}: {why}")),
        }
    }
    let r = progress::resolve(progress::SOURCE, &placements);
    if !r.unresolved.is_empty() {
        host_sys::log::warn(&format!(
            "mods: longshot/progress: {} placements not in this game, their lines never done: {}",
            r.unresolved.len(),
            r.unresolved.join(" ")
        ));
    }
    let c = progress::Catalogue::read(&r.text).map_err(|e| e.to_string())?;
    let (lines, details) = (lines_of(&c)?, details_of(&c)?);
    let maps = wanted.iter().map(|(m, _)| m).collect::<std::collections::BTreeSet<_>>().len();
    host_sys::log::info(&format!(
        "mods: longshot/progress: the placements of {} actors in {maps} maps read and resolved ({:.1} ms)",
        wanted.len(),
        (host_sys::time::now_ns() - t0) as f64 / 1e6
    ));
    Ok(Resolved { c, lines, details })
}

struct Last {
    flags: Vec<Option<i64>>,
    keys: Vec<Option<bool>>,
    states: Vec<progress::State>,
    /// `states()`' answer, made when the states change, not at each call.
    answer: Json,
    at: i64,
    serial: u32,
}

struct Reading {
    flags: Vec<Option<i64>>,
    at: i64,
    serial: u32,
}

/// `catalogue()`'s answer.
fn lines_of(c: &progress::Catalogue) -> Result<Json, String> {
    let hex = |k: &u64| serde_json::Value::String(format!("{k:016x}"));
    let lines = c
        .items
        .iter()
        .map(|i| {
            serde_json::json!({
                "id": i.id, "kind": i.kind, "area": i.area, "place": i.place, "chapter": i.chapter,
                "reward": progress::REWARDS[i.reward].0,
                "placements": i.placements.iter().map(hex).collect::<Vec<_>>(),
                "needs": i.needs_text,
            })
        })
        .collect();
    Json::tree(serde_json::Value::Array(lines)).map_err(|e| e.message)
}

/// `details()`'s answer: each line's test and effects, apart from `catalogue()` (their text, about 400 KB, would be
/// copied to every mod that reads the lines).
fn details_of(c: &progress::Catalogue) -> Result<Json, String> {
    let details =
        c.items.iter().map(|i| serde_json::json!({ "id": i.id, "test": i.test_text, "effects": i.effects })).collect();
    Json::tree(serde_json::Value::Array(details)).map_err(|e| e.message)
}

/// `lists()`'s answer, made once: every list the catalogue keeps, in its order, each entry with the key of its name.
/// None of it depends on the placements: the outline's.
static LISTS: LazyLock<Result<Json, String>> = LazyLock::new(|| {
    use serde_json::{Value, json};
    let c = progress::OUTLINE.as_ref().map_err(Clone::clone)?;
    let keyed = |keys: &mut dyn Iterator<Item = &str>, prefix: &str| -> Vec<Value> {
        keys.map(|k| json!({ "key": k, "textKey": format!("{prefix}.{k}") })).collect()
    };
    let mut kinds = keyed(&mut progress::KINDS.iter().map(|k| k.0), "kind");
    for (k, (key, _)) in kinds.iter_mut().zip(progress::KINDS) {
        k["rewardInName"] = progress::REWARD_IN_NAME.contains(key).into();
    }
    let answer = json!({
        "chapters": (0..c.chapters).map(|n| json!({ "key": n, "textKey": format!("chapter.{n}") })).collect::<Vec<_>>(),
        "places": keyed(&mut c.places.iter().map(String::as_str), "place"),
        "areas": keyed(&mut progress::AREA_ORDER.iter().copied(), "place"),
        "kinds": kinds,
        "rewards": keyed(&mut progress::REWARDS.iter().map(|r| r.0), "reward"),
        "stats": c.stat_names.iter().map(|n| json!({ "key": n })).collect::<Vec<_>>(),
        "needsWords": keyed(&mut progress::NEEDS_WORDS.iter().copied(), "needs"),
    });
    Json::tree(answer).map_err(|e| e.message)
});

fn state_of(s: progress::State) -> ProgressState {
    match s {
        progress::State::Done => ProgressState::Done,
        progress::State::Available => ProgressState::Available,
        progress::State::Locked => ProgressState::Locked,
    }
}

/// The catalogue's flags, as the game has them now (`None`: a flag it lacks, or its flags not made yet).
fn read_flags(hashes: &[u32]) -> Vec<Option<i64>> {
    hashes.iter().map(|&h| game_core::watch::flag_value(h).ok().flatten()).collect()
}

/// The catalogue's placements' done flags, in one pass over the game's Bool64bitKey list (`None` in it: a placement
/// the list does not hold). `None`: the list could not be read (no game data, a count past its bounds while the game
/// writes it): the read is dropped, not taken for "nothing done".
fn read_keys(keys: &[u64]) -> Option<Vec<Option<bool>>> {
    game_core::flags::GameData::current().and_then(|d| d.bool64_many(keys))
}

/// The save's values the catalogue reads, as a save file would hold them: a flag the game lacks left out (its test's
/// default), a placement set when the game says so.
fn save_of(c: &progress::Catalogue, flags: &[Option<i64>], keys: &[Option<bool>]) -> progress::Save {
    let values = c.hashes.iter().zip(flags).filter_map(|(&h, v)| v.map(|v| (h, v as u32))).collect();
    let keys = c.keys.iter().zip(keys).filter(|(_, d)| **d == Some(true)).map(|(&k, _)| k).collect();
    progress::Save { values, keys }
}

impl ProgressService {
    /// The states from these reads: worked out again only when a value differs from the last read; the lines whose
    /// state moved (all, with no `previous`, for the first read of a save) added to `out`.
    fn keep(
        &mut self,
        c: &progress::Catalogue,
        flags: Vec<Option<i64>>,
        keys: Vec<Option<bool>>,
        at: i64,
        serial: u32,
        out: &mut Vec<ProgressLineChange>,
    ) {
        if let Some(l) = &mut self.last
            && l.serial == serial
            && l.flags == flags
            && l.keys == keys
        {
            l.at = at;
            return;
        }
        let save = save_of(c, &flags, &keys);
        let states: Vec<progress::State> = c.items.iter().map(|i| i.state(&save)).collect();
        let before = self.last.as_ref().filter(|l| l.serial == serial).map(|l| &l.states);
        // (`out` may hold changes no listener was told yet: one entry a line, its first `previous` and its latest
        // state, gone once the line is back where it was; so what waits is never more than the lines, and a listener
        // told later gets each line once. A save's first read tells every line anew.)
        if before.is_none() {
            out.clear();
        }
        let waiting: HashMap<&str, usize> = out.iter().enumerate().map(|(n, l)| (l.id.as_str(), n)).collect();
        let mut merged: Vec<(usize, ProgressState)> = vec![];
        let mut added = vec![];
        for (i, &now) in states.iter().enumerate() {
            let previous = before.map(|b| b[i]);
            if previous != Some(now) {
                match waiting.get(c.items[i].id.as_str()) {
                    Some(&n) => merged.push((n, state_of(now))),
                    None => added.push(ProgressLineChange {
                        id: c.items[i].id.clone(),
                        state: state_of(now),
                        previous: previous.map(state_of),
                    }),
                }
            }
        }
        for (n, state) in merged {
            out[n].state = state;
        }
        out.append(&mut added);
        out.retain(|l| l.previous != Some(l.state));
        let answer = states_answer(&states);
        self.last = Some(Last { flags, keys, states, answer, at, serial });
    }
}

impl Services {
    /// The save's serial, and whether a save is played: `None` on the title screen, `Some(false)` while an area or a
    /// save loads (its flags being written: no read, what was read kept), `Some(true)` else.
    fn progress_save(&self) -> (u32, Option<bool>) {
        let serial = self.storage.borrow().save_serial();
        match self.game_mode() {
            GameMode::Title => (serial, None),
            GameMode::Loading => (serial, Some(false)),
            _ => (serial, Some(true)),
        }
    }

    /// The frame's part of the reads, and `changed` fired: after the frame's other events (order 35).
    pub(crate) fn progress_step(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        let listened = self.heard(scripts, EventId::ProgressChanged, crate::bindings::Permission::StateRead);
        // (no mod listening and nothing under way: the frame's usual case reads nothing, the game's mode included; a
        // save's change is still seen, by its serial, at the next read; the changes a read found while no listener could
        // be told wait in `pending` for the next one, dropped if the save changes before)
        let p = self.progress.get_mut();
        if !listened && p.reading.is_none() {
            return;
        }
        let (serial, mode) = self.progress_save();
        let p = self.progress.get_mut();
        if mode.is_none() || p.last.as_ref().is_some_and(|l| l.serial != serial) {
            p.last = None;
            p.reading = None;
            p.pending.clear();
        }
        if mode != Some(true) || (!listened && p.reading.is_none()) {
            return;
        }
        let resolution = self.progress_resolution();
        let Some(Ok(resolved)) = resolution.done.get() else { return };
        let c = &resolved.c;
        let p = self.progress.get_mut();
        let now = host_sys::time::now_ns();
        let mut changes = std::mem::take(&mut p.pending);
        if p.reading.as_ref().is_some_and(|r| r.serial != serial || now - r.at > LOST_NS) {
            p.reading = None;
        }
        if p.reading.is_none() && listened && now - p.started >= EVERY_NS {
            p.started = now;
            p.reading = Some(Reading { flags: Vec::with_capacity(c.hashes.len()), at: now, serial });
        }
        if let Some(r) = &mut p.reading {
            if r.flags.len() < c.hashes.len() {
                let end = (r.flags.len() + PART).min(c.hashes.len());
                r.flags.extend(read_flags(&c.hashes[r.flags.len()..end]));
            } else if let Some(r) = p.reading.take()
                && let Some(keys) = read_keys(&c.keys)
            {
                p.keep(c, r.flags, keys, now, serial, &mut changes);
            }
        }
        if !changes.is_empty() {
            if listened {
                let payload = ProgressChange { frame: self.frame_no(), lines: changes }.to_value();
                scripts.fire(main, self, EventId::ProgressChanged as u16, &payload, None);
            } else {
                p.pending = changes;
            }
        }
    }

    /// The catalogue's resolution: started at the first ask, on a thread of its own that reads the player's maps
    /// through the content reader (counted among the reads waiting, so the fake game's frame waits for it as for a
    /// mod's), then kept for the run.
    fn progress_resolution(&self) -> Arc<Resolution> {
        let mut p = self.progress.borrow_mut();
        if let Some(r) = &p.resolution {
            return Arc::clone(r);
        }
        let r = Arc::new(Resolution::default());
        p.resolution = Some(Arc::clone(&r));
        drop(p);
        let Some(reader) = self.hosts().reader.clone() else {
            finish(&r, Err("no reader of the game's data in this build".into()));
            return r;
        };
        let (theirs, hold) = (Arc::clone(&r), self.content_read_hold());
        let made = std::thread::Builder::new().name("lsmod-progress".into()).spawn(move || {
            finish(&theirs, resolve_with(reader.as_ref()));
            drop(hold);
        });
        if made.is_err() {
            finish(&r, Err("its thread could not be started".into()));
        }
        r
    }

    /// `catalogue()` (`details` false) or `details()` answered: now when the resolution is done, else when it is.
    fn progress_answer(&self, promise: Promise, details: bool) {
        let r = self.progress_resolution();
        let mut waiting = r.waiting.lock().unwrap_or_else(PoisonError::into_inner);
        if r.done.get().is_some() {
            drop(waiting);
            settle(&r, promise, details);
        } else {
            waiting.push((promise, details));
        }
    }
}

impl ProgressApi for Services {
    fn catalogue(&self, _cx: &mut CallCx<'_>, promise: Promise) -> ApiResult<()> {
        self.progress_answer(promise, false);
        Ok(())
    }

    fn lists(&self, _cx: &mut CallCx<'_>) -> ApiResult<Json> {
        LISTS.as_ref().cloned().map_err(|e| not_available(e))
    }

    fn details(&self, _cx: &mut CallCx<'_>, promise: Promise) -> ApiResult<()> {
        self.progress_answer(promise, true);
        Ok(())
    }

    fn text(&self, _cx: &mut CallCx<'_>, key: &str, options: &ProgressTextOptions) -> ApiResult<Option<String>> {
        let language = match &options.language {
            Some(l) => l.clone(),
            None => self.lang_now(),
        };
        Ok(progress::text(&language, key).map(str::to_owned))
    }

    fn states(&self, _cx: &mut CallCx<'_>) -> ApiResult<Json> {
        let resolution = self.progress_resolution();
        let c = match resolution.done.get() {
            Some(Ok(d)) => &d.c,
            Some(Err(e)) => return Err(not_available(e)),
            // (the placements still being resolved: as on the title screen, nothing yet)
            None => return Json::tree(serde_json::Value::Null),
        };
        let (serial, mode) = self.progress_save();
        let now = host_sys::time::now_ns();
        let mut p = self.progress.borrow_mut();
        let Some(readable) = mode else { return Json::tree(serde_json::Value::Null) };
        let known = p.last.as_ref().is_some_and(|l| l.serial == serial);
        if !readable && !known {
            // (a load under way and nothing read before it)
            return Json::tree(serde_json::Value::Null);
        }
        // (a load under way: what was read before it)
        let fresh = !readable || p.last.as_ref().is_some_and(|l| l.serial == serial && now - l.at <= STALE_NS);
        if fresh {
            // (a read for the next call, one a second at most)
            if readable && p.reading.is_none() && now - p.started >= EVERY_NS {
                p.started = now;
                p.reading = Some(Reading { flags: Vec::with_capacity(c.hashes.len()), at: now, serial });
            }
        } else {
            match read_keys(&c.keys) {
                Some(keys) => {
                    let mut changes = if known { std::mem::take(&mut p.pending) } else { Vec::new() };
                    p.reading = None;
                    p.keep(c, read_flags(&c.hashes), keys, now, serial, &mut changes);
                    p.pending = changes;
                }
                // (the placements not readable now: the last read's states, or none yet)
                None if !known => return Json::tree(serde_json::Value::Null),
                None => {}
            }
        }
        Ok(p.last.as_ref().map_or_else(|| states_answer(&[]), |l| l.answer.clone()))
    }
}

/// The states as `states()` answers them: their keys, in the catalogue's order.
fn states_answer(states: &[progress::State]) -> Json {
    let keys = states.iter().map(|s| serde_json::Value::String(s.key().to_owned())).collect();
    Json::tree(serde_json::Value::Array(keys)).expect("a flat list")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_catalogue_reads_and_names_each_line() {
        let c = &progress::Catalogue::read(
            &progress::resolve(progress::SOURCE, &progress::test_placements(progress::SOURCE)).text,
        )
        .expect("the catalogue, its placements made up");
        let Ok(lines) = lines_of(c) else { panic!("the lines") };
        let lines = lines.as_tree().and_then(serde_json::Value::as_array).expect("a list");
        assert_eq!(lines.len(), c.items.len());
        // every list in the crate's order, each entry with the key of its name, which the catalogue's texts have
        let Ok(answer) = LISTS.as_ref() else { panic!("the lists") };
        let answer = answer.as_tree().expect("a record");
        let places: Vec<&str> = c.places.iter().map(String::as_str).collect();
        let kinds: Vec<&str> = progress::KINDS.iter().map(|k| k.0).collect();
        let rewards: Vec<&str> = progress::REWARDS.iter().map(|r| r.0).collect();
        for (list, ours, prefix) in [
            ("kinds", &kinds[..], "kind"),
            ("rewards", &rewards[..], "reward"),
            ("areas", progress::AREA_ORDER, "place"),
            ("places", &places[..], "place"),
            ("needsWords", progress::NEEDS_WORDS, "needs"),
        ] {
            let told = answer[list].as_array().expect(list);
            assert_eq!(told.len(), ours.len(), "{list}");
            for (t, key) in told.iter().zip(ours) {
                let text_key = format!("{prefix}.{key}");
                assert_eq!((t["key"].as_str(), t["textKey"].as_str()), (Some(*key), Some(&*text_key)));
                assert!(progress::text("en", &text_key).is_some(), "{text_key}");
            }
        }
        assert_eq!(
            answer["kinds"][4],
            serde_json::json!({ "key": "chest", "textKey": "kind.chest", "rewardInName": false })
        );
        assert_eq!(answer["kinds"][5]["rewardInName"], true, "a Piece of Heart says what it gives");
        assert_eq!(answer["chapters"].as_array().map(Vec::len), Some(c.chapters));
        assert_eq!(answer["chapters"][1], serde_json::json!({ "key": 1, "textKey": "chapter.1" }));
        assert_eq!(answer["stats"][1], serde_json::json!({ "key": "PlayerStatus.MaxLife" }));
        // each line's test and effects apart, in the lines' order
        let Ok(details) = details_of(c) else { panic!("the details") };
        let details = details.as_tree().and_then(serde_json::Value::as_array).expect("a list");
        assert_eq!(details.len(), lines.len());
        assert!(details.iter().zip(lines).all(|(d, l)| d["id"] == l["id"]));
        assert_eq!(details[0]["test"].as_str().map(|t| t.starts_with("enum ")), Some(true));
        assert!(details.iter().any(|l| l["effects"].as_str().is_some_and(|e| e.contains("set IsGet."))));
        assert!(lines[0].get("effects").is_none(), "not copied with every line");
        assert_eq!(lines[0]["id"], "story.kokiri_forest.link_wakes_up");
        let chest =
            lines.iter().find(|l| l["id"] == "chest.shadow_temple.invisible_floormaster_chest").expect("a chest");
        let (_, item) = c.line("chest.shadow_temple.invisible_floormaster_chest").expect("its line");
        assert!(item.test_text.contains(&format!("IsTreasureBoxOpen.{}", item.placements[0])));
        assert_eq!(chest["placements"], serde_json::json!([format!("{:016x}", item.placements[0])]), "in hex");
        assert_eq!(chest["needs"][0][0][0], "bool IsGet.Item_Melody_ZeldaLullaby 0");
    }

    /// The placements come from the content reader (the player's game), map by map: what it reads is resolved, a map it
    /// cannot read leaves its lines never done, and the rest is read all the same. Made-up ids: no game data.
    #[test]
    fn the_placements_are_resolved_from_the_content_reader() {
        struct Maps(progress::Placements);
        impl ContentReader for Maps {
            fn read(&self, job: &ReadJob) -> Result<Option<String>, (ErrorClass, String)> {
                let ReadJob::Placements { map, actor: Some(actor), whole, .. } = job else { return Ok(None) };
                assert!(whole, "the catalogue's placements read whole: one left out would move the next ones up");
                if map == "GerudoValley_Adult" {
                    return Err((ErrorClass::Host, "broken".into()));
                }
                let rows: Vec<_> = self.0[&(map.clone(), actor.clone())]
                    .iter()
                    .map(|k| serde_json::json!({ "id": format!("{k:016x}"), "actor": actor }))
                    .collect();
                Ok(Some(serde_json::Value::Array(rows).to_string()))
            }
        }
        let made_up = progress::test_placements(progress::SOURCE);
        let r = resolve_with(&Maps(made_up.clone())).expect("resolved");
        let expected = progress::Catalogue::read(&progress::resolve(progress::SOURCE, &made_up).text).unwrap();
        let (_, fall) = r.c.line("heart.gerudo_valley.waterfall").expect("a line");
        let (_, poe) = r.c.line("chest.hyrule_field.north_poe_chest").expect("a line");
        assert_eq!(poe.placements, expected.line(&poe.id).unwrap().1.placements, "read and resolved");
        assert!(!poe.placements.is_empty());
        assert!(fall.placements.is_empty() && !fall.can_mark(), "its map not read: never done, never marked");
        assert_eq!(r.c.items.len(), expected.items.len());
    }

    /// A placement the reader gives without an id leaves its map and actor out whole, as an unreadable layer does: the
    /// next ones moved up a rank would name another chest. Made-up ids.
    #[test]
    fn a_placement_without_an_id_leaves_its_actor_unranked() {
        struct Gap(progress::Placements);
        impl ContentReader for Gap {
            fn read(&self, job: &ReadJob) -> Result<Option<String>, (ErrorClass, String)> {
                let ReadJob::Placements { map, actor: Some(actor), .. } = job else { return Ok(None) };
                let mut rows: Vec<_> = self.0[&(map.clone(), actor.clone())]
                    .iter()
                    .map(|k| serde_json::json!({ "id": format!("{k:016x}"), "actor": actor }))
                    .collect();
                // (the first placement's id unreadable)
                if let Some(first) = rows.first_mut() {
                    first["id"] = serde_json::Value::Null;
                }
                Ok(Some(serde_json::Value::Array(rows).to_string()))
            }
        }
        let r = resolve_with(&Gap(progress::test_placements(progress::SOURCE))).expect("resolved");
        assert!(
            r.c.items.iter().all(|l| l.placements.is_empty()),
            "no placement ranked past one without an id: {:?}",
            r.c.items.iter().find(|l| !l.placements.is_empty()).map(|l| &l.id)
        );
    }

    #[test]
    fn the_catalogue_hashes_a_flag_as_the_game_does() {
        for name in ["IsGet.Weapon_Sword_Master", "Step_Meet_DekuTree", "IsTreasureBoxOpen.1234"] {
            assert_eq!(progress::hash(name.as_bytes()), game_core::flags::hash(name.as_bytes()), "{name}");
        }
    }

    #[test]
    fn a_read_keeps_its_states_and_tells_only_what_moved() {
        let c = Box::leak(Box::new(
            progress::Catalogue::read(
                "#chapter\t0\nchest.field.a\t0\tField\tField\tchest\titem\tbool A 0\tbool N 0\t\n\
                 chest.field.b\t0\tField\tField\tchest\titem\tkey 9\t\t\n",
            )
            .unwrap(),
        ));
        let (a, n) = (progress::hash(b"A"), progress::hash(b"N"));
        let at = |h: u32| c.hashes.iter().position(|&x| x == h).unwrap();
        let flags = |va: i64, vn: i64| {
            let mut f = vec![None; c.hashes.len()];
            f[at(a)] = Some(va);
            f[at(n)] = Some(vn);
            f
        };
        let mut p = ProgressService::default();
        let mut out = vec![];
        p.keep(c, flags(0, 0), vec![Some(false)], 1, 7, &mut out);
        let told = |o: &[ProgressLineChange]| -> Vec<(String, ProgressState, Option<ProgressState>)> {
            o.iter().map(|l| (l.id.clone(), l.state, l.previous)).collect()
        };
        assert_eq!(
            told(&out),
            [
                ("chest.field.a".into(), ProgressState::Locked, None),
                ("chest.field.b".into(), ProgressState::Available, None)
            ],
            "a save's first read tells every line"
        );
        out.clear();
        p.keep(c, flags(0, 0), vec![Some(false)], 2, 7, &mut out);
        assert!(out.is_empty(), "the same values: nothing");
        assert_eq!(p.last.as_ref().map(|l| l.at), Some(2), "read again: fresh");
        p.keep(c, flags(0, 1), vec![Some(true)], 3, 7, &mut out);
        assert_eq!(
            told(&out),
            [
                ("chest.field.a".into(), ProgressState::Available, Some(ProgressState::Locked)),
                ("chest.field.b".into(), ProgressState::Done, Some(ProgressState::Available))
            ]
        );
        out.clear();
        p.keep(c, flags(0, 1), vec![Some(true)], 4, 8, &mut out);
        assert_eq!(out.len(), 2, "another save (its serial): every line again");
        assert!(out.iter().all(|l| l.previous.is_none()));
    }

    /// The changes kept while no listener is told (a mod that only calls `states()`): one entry a line however often
    /// it moves, its first `previous` and its latest state, and none once it is back where it was.
    #[test]
    fn changes_kept_for_no_listener_stay_one_a_line() {
        let c = Box::leak(Box::new(
            progress::Catalogue::read(
                "#chapter\t0\nchest.field.a\t0\tField\tField\tchest\titem\tbool A 0\tbool N 0\t\n\
                 chest.field.b\t0\tField\tField\tchest\titem\tkey 9\t\t\n",
            )
            .unwrap(),
        ));
        let (a, n) = (progress::hash(b"A"), progress::hash(b"N"));
        let at = |h: u32| c.hashes.iter().position(|&x| x == h).unwrap();
        let flags = |vn: i64| {
            let mut f = vec![None; c.hashes.len()];
            f[at(a)] = Some(0);
            f[at(n)] = Some(vn);
            f
        };
        let mut p = ProgressService::default();
        let mut waiting = vec![];
        p.keep(c, flags(0), vec![Some(false)], 1, 7, &mut waiting);
        waiting.clear();
        // (the need met and lost a thousand times, the key set once: what waits is still one entry a line)
        for t in 0..1000 {
            p.keep(c, flags(1), vec![Some(t > 500)], 2 + 2 * t, 7, &mut waiting);
            p.keep(c, flags(0), vec![Some(t > 500)], 3 + 2 * t, 7, &mut waiting);
        }
        let told: Vec<_> = waiting.iter().map(|l| (l.id.as_str(), l.state, l.previous)).collect();
        assert_eq!(
            told,
            [("chest.field.b", ProgressState::Done, Some(ProgressState::Available))],
            "a back where it was"
        );
        p.keep(c, flags(1), vec![Some(true)], 5000, 7, &mut waiting);
        let told: Vec<_> = waiting.iter().map(|l| (l.id.as_str(), l.state, l.previous)).collect();
        assert_eq!(
            told,
            [
                ("chest.field.b", ProgressState::Done, Some(ProgressState::Available)),
                ("chest.field.a", ProgressState::Available, Some(ProgressState::Locked))
            ]
        );
    }
}
