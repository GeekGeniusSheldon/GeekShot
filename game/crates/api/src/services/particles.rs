//! The game's particle effects by name (`gfx.particles.replace`, `gfx.particles.hide`): the mods' rules, each a handle,
//! and the frame's step that publishes them for the site where the game's effect links read an effect's name
//! (`game_core::particles::publish`). The rules stand together: the later mod in the load order wins, and of one mod's,
//! the one made later. A replacement the game lacks where it plays (its effect not loaded there) plays the game's own
//! effect: counted for the rule (`unplayed()`) and said once a map in the mod's log.

use std::collections::BTreeMap;

use game_sites::MainThread;

use crate::bindings::{GfxParticlesApi, HandleType, ParticleRuleApi, Permission};
use crate::call::{CallCx, ModId};
use crate::error::{ApiError, ApiResult};
use crate::journal::LiveKey;
use crate::value::Handle;

use super::slots::Slots;
use super::{LogLevel, Services};

use game_core::particles::{self as core, NameError, NameRule};

/// The rules a mod may hold at once.
pub(crate) const RULES_PER_MOD: usize = 256;

/// The mods' rules.
pub(crate) struct ParticlesService {
    rules: Slots<Rule>,
    /// The next rule's number: a later one wins over an earlier one of the same mod.
    next: u64,
    /// The standing rules' keys ([`standing_key`]) as last published, the one that wins first: a frame whose keys are
    /// these publishes nothing and copies no text.
    up: Vec<u64>,
    /// The frame's keys, each with its rule's place among `rules`, kept for the next frame's (no allocation a frame).
    keys: Vec<(u64, usize)>,
    /// Each mod's replacements (by the text's address) while a rule of its gives them: what was said of their misses.
    told: BTreeMap<(ModId, u64), Told>,
}

/// One rule: the effects it takes (a name or a pattern), the text they are given (an interned name's address), when it
/// was made, its live effect's key, and the plays that text had missed before it was made (a hide's never misses).
struct Rule {
    from: String,
    to: u64,
    made: u64,
    live: LiveKey,
    missed_before: u32,
}

/// What a mod's log was last told of a replacement: its name, the misses then (`game_core::particles::unplayed`,
/// which counts by name), and the map it was last said in (`None`: not said yet; `Some(None)`: said before any map).
struct Told {
    name: String,
    missed: u32,
    said: Option<Option<String>>,
}

impl Rule {
    /// The plays since it was made that could not take its replacement.
    fn unplayed(&self) -> u32 {
        core::unplayed(self.to).wrapping_sub(self.missed_before)
    }
}

impl Default for ParticlesService {
    fn default() -> Self {
        Self {
            rules: Slots::new(HandleType::ParticleRule, core::RULES_MAX),
            next: 0,
            up: Vec::new(),
            keys: Vec::new(),
            told: BTreeMap::new(),
        }
    }
}

/// A standing rule's key: its mod's place in the load order (a mod the load order does not name yet: past the end, the
/// newest) above, the rule's number below, so the larger key wins. A rule's text never changes, so equal keys are equal
/// rules.
fn standing_key(rank: usize, made: u64) -> u64 {
    (rank.min(0xffff) as u64) << 48 | (made & 0xffff_ffff_ffff)
}

/// The ArgumentError for a `from` (or `hide`'s name) that is no name or pattern.
fn check_from(what: &str, s: &str) -> ApiResult<()> {
    if core::pattern_ok(s) {
        return Ok(());
    }
    Err(ApiError::argument(format!(
        "{what} must be 1 to {} printable ASCII characters, no spaces, at most {} `*` and not only `*`: {s:?}",
        core::NAME_MAX,
        core::STARS_MAX
    )))
}

impl Services {
    /// `gfx.particles.replace` (`to` an effect's name) and `hide` (`to` none): a rule of this mod's, standing until it is
    /// released or the mod stops.
    pub(crate) fn particles_add(&self, cx: &CallCx<'_>, from: &str, to: Option<&str>) -> ApiResult<Handle> {
        let main = cx.main()?;
        let id = cx.mod_id.clone();
        if !core::available() {
            return Err(ApiError::not_available("gfx.particles (this game build has no place for it)"));
        }
        check_from(if to.is_some() { "replace's from" } else { "hide's name" }, from)?;
        if let Some(to) = to
            && core::is_blank(to.as_bytes())
        {
            return Err(ApiError::argument(format!(
                "replace's to must not begin with @Blank, the game's own name for no effect: gfx.particles.hide() hides one: {to:?}"
            )));
        }
        if let Some(to) = to
            && !core::name_ok(to)
        {
            return Err(ApiError::argument(format!(
                "replace's to must be an effect's name, 1 to {} printable ASCII characters, no spaces and no `*`: {to:?}",
                core::NAME_MAX
            )));
        }
        {
            let s = self.particles.borrow();
            let mine = s.rules.count_of(&id);
            if mine >= RULES_PER_MOD {
                return Err(ApiError::limit(format!(
                    "a mod holds at most {RULES_PER_MOD} particle rules at once: release one first"
                )));
            }
            if s.rules.len() >= core::RULES_MAX {
                return Err(ApiError::limit(format!(
                    "{} particle rules stand already (every mod's): one must be released first",
                    core::RULES_MAX
                )));
            }
        }
        let text = to.unwrap_or(core::HIDDEN);
        let at = core::intern(main, text).map_err(|e| match e {
            NameError::Full => ApiError::limit(format!(
                "the game keeps {} replacement names a session, all taken: use one of those",
                core::NAMES_MAX
            )),
            NameError::NoMemory => ApiError::limit("the game's system memory has no room for another name"),
            NameError::Invalid => ApiError::argument(format!("not an effect's name: {text:?}")),
        })?;
        let live = self.live_key();
        let h = {
            let mut s = self.particles.borrow_mut();
            let made = s.next;
            s.next += 1;
            let missed = core::unplayed(at);
            let h = s
                .rules
                .insert(&id, Rule { from: from.to_owned(), to: at, made, live, missed_before: missed })
                .ok_or_else(|| ApiError::limit("the mods' particle rules are full"))?;
            if let Some(to) = to {
                s.told.entry((id.clone(), at)).or_insert_with(|| Told { name: to.to_owned(), missed, said: None });
            }
            h
        };
        let owner = id.clone();
        let what = match to {
            Some(to) => format!("particle effects {from} played as {to} (gfx.particles.replace)"),
            None => format!("particle effects {from} hidden (gfx.particles.hide)"),
        };
        host_sys::log::info(&format!("mods: {id}: {what}"));
        self.live_hold(main, &id, live, what, move |s, _| {
            s.particles_drop(&owner, h);
        });
        Ok(h)
    }

    /// This mod's rule `h` taken out: its live effect's key, if it was one of the mod's.
    fn particles_drop(&self, id: &ModId, h: Handle) -> Option<LiveKey> {
        let mut s = self.particles.borrow_mut();
        let r = s.rules.remove(id, h)?;
        if !s.rules.iter().any(|(_, owner, x)| owner == id && x.to == r.to) {
            s.told.remove(&(id.clone(), r.to));
        }
        Some(r.live)
    }

    /// The frame's step, after every update listener and the journal's undos: the rules that stand now, the one that
    /// wins first, published for the site when they changed. Each stands that is of a running mod holding
    /// `gfx.particles` (or of its tests: `tests:<id>`, which hold as their mod while it runs): the later mod in the load
    /// order first, and of one mod's, the later made first. With no rule and none up, nothing is done; otherwise the
    /// keys are compared (no text copied) and the rules built only when they differ from the last published.
    pub(crate) fn particles_step(&self, main: &MainThread) {
        let mut s = self.particles.borrow_mut();
        if s.rules.len() == 0 && s.up.is_empty() {
            return;
        }
        let order = std::rc::Rc::clone(&self.load_order.borrow());
        let s = &mut *s;
        let mut keys = std::mem::take(&mut s.keys);
        keys.clear();
        // (a mod's rules lie mostly side by side: its place is worked out once for each run of them)
        let mut last: Option<(&ModId, Option<usize>)> = None;
        for (i, (_, owner, r)) in s.rules.iter().enumerate() {
            let place = match last {
                Some((of, place)) if of == owner => place,
                _ => self.particles_place(&order, owner),
            };
            last = Some((owner, place));
            if let Some(rank) = place {
                keys.push((standing_key(rank, r.made), i));
            }
        }
        keys.sort_unstable_by_key(|k| std::cmp::Reverse(k.0));
        if !keys.is_empty() {
            core::tick();
        }
        let same = keys.len() == s.up.len() && keys.iter().zip(&s.up).all(|(k, u)| k.0 == *u);
        if !same {
            let all: Vec<&Rule> = s.rules.iter().map(|(_, _, r)| r).collect();
            let rules: Vec<NameRule> =
                keys.iter().map(|&(_, i)| NameRule { from: all[i].from.clone(), to: all[i].to }).collect();
            s.up.clear();
            // (not published, for want of memory: tried again the next frame)
            if core::publish(main, &rules) == rules.len() {
                s.up.extend(keys.iter().map(|k| k.0));
            }
        }
        s.keys = keys;
        self.particles_tell(s, game_core::travel::current_map);
    }

    /// The place in the load order of the mod whose rules (or whose tests') `owner`'s are, while they stand: the mod
    /// runs and holds `gfx.particles`. One the order does not name yet: past its end.
    fn particles_place(&self, order: &[ModId], owner: &ModId) -> Option<usize> {
        let id = owner.as_str().strip_prefix("tests:").unwrap_or(owner.as_str());
        (self.runs_id(id) && self.holds_p(owner, Permission::GfxParticles))
            .then(|| order.iter().position(|o| o.as_str() == id).unwrap_or(usize::MAX))
    }

    /// Each replacement a mod's rules give whose plays missed since it was last looked at, said in the mod's log once
    /// for the map (`map` is asked only when one missed). By replacement, not by rule: the misses are counted so.
    fn particles_tell(&self, s: &mut ParticlesService, map: impl Fn() -> Option<String>) {
        let mut here: Option<Option<String>> = None;
        for ((owner, to), told) in &mut s.told {
            let missed = core::unplayed(*to);
            if missed == told.missed {
                continue;
            }
            told.missed = missed;
            // (a mod whose rules do not stand now: another's of the same name missed)
            if !self.holds_p(owner, Permission::GfxParticles) {
                continue;
            }
            let here = here.get_or_insert_with(&map);
            if told.said.as_ref() == Some(here) {
                continue;
            }
            let line = format!(
                "gfx.particles: {:?} is not loaded here{}: the game's own effect plays in its place",
                told.name,
                here.as_deref().map(|m| format!(" ({m})")).unwrap_or_default(),
            );
            told.said = Some(here.clone());
            self.log_rings.push(owner, LogLevel::Warn, &line);
            host_sys::log::warn(&format!("mod runtime: {owner}: {line}"));
        }
    }
}

impl GfxParticlesApi for Services {
    fn replace(&self, cx: &mut CallCx<'_>, from: &str, to: &str) -> ApiResult<Handle> {
        self.particles_add(cx, from, Some(to))
    }

    fn hide(&self, cx: &mut CallCx<'_>, name: &str) -> ApiResult<Handle> {
        self.particles_add(cx, name, None)
    }
}

impl ParticleRuleApi for Services {
    fn unplayed(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<f64> {
        let s = self.particles.borrow();
        let r = s.rules.get(cx.mod_id, this).ok_or_else(|| ApiError::stale("particle rule"))?;
        Ok(r.unplayed().into())
    }

    fn release(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<()> {
        if let Some(k) = self.particles_drop(cx.mod_id, this) {
            self.live_end(k);
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use std::sync::Arc;

    use super::*;
    use crate::disk::MemDisk;

    /// A replacement's misses are said once a map (before any map too), by replacement and not by rule, and only for
    /// a mod that holds the permission; a rule counts those since it was made.
    #[test]
    fn a_replacement_not_loaded_is_counted_and_said_once_a_map() {
        host_sys::fake::reset();
        host_sys::fake::set_build("t", game_core::layout::queries::BUILD);
        let main = MainThread::for_tests();
        let s = Services::for_tests(Arc::new(MemDisk::new()));
        let (a, b) = (ModId::new("local/a"), ModId::new("local/b"));
        s.perms.borrow_mut().started(a.as_str(), crate::perms::Grants::from_names(["gfx.particles"]));
        let to = core::intern(&main, "Fire_Big").expect("kept");
        let missed = || assert_eq!(core::site_id(to, 0, 1, 2), 1 | 2 << 16, "the game's own pair");
        missed();
        let rule = |from: &str, made: u64| Rule {
            from: from.into(),
            to,
            made,
            live: s.live_key(),
            missed_before: core::unplayed(to),
        };
        let mut p = ParticlesService::default();
        let told = || Told { name: "Fire_Big".into(), missed: core::unplayed(to), said: None };
        let first = p.rules.insert(&a, rule("RctHit_*", 0)).expect("room");
        p.rules.insert(&a, rule("Enm_*", 1)).expect("room");
        p.told.insert((a.clone(), to), told());
        p.told.insert((b.clone(), to), told());
        let lines = |id: &ModId| s.log_rings.lines(id, 99).into_iter().map(|l| l.text).collect::<Vec<_>>();

        s.particles_tell(&mut p, || None);
        assert!(lines(&a).is_empty(), "missed before the rules only: nothing said");
        for _ in 0..3 {
            missed();
            s.particles_tell(&mut p, || None);
        }
        assert_eq!(lines(&a).len(), 1, "before any map: once, and once for both rules");
        for map in ["KokiriForest", "KokiriForest", "LakeHylia", "LakeHylia"] {
            missed();
            s.particles_tell(&mut p, || Some(map.into()));
            s.particles_tell(&mut p, || panic!("the map is asked only when one missed"));
        }
        let said = lines(&a);
        assert_eq!(said.len(), 3, "once a map: {said:?}");
        assert!(said[1].contains("\"Fire_Big\"") && said[1].contains("(KokiriForest)"), "{said:?}");
        assert!(lines(&b).is_empty(), "a mod without the permission is not told");
        assert_eq!(p.rules.get(&a, first).map(Rule::unplayed), Some(7), "since the rule was made");
    }
}
