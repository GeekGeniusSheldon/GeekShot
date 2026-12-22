//! Claims at run time (spec 9.8): what only one mod may own at a time, taken by the call that needs it and given back
//! when its handle is released or the mod stops. API 0.1 has two: `camera` (`camera.override`) and `input.pad` (an
//! exclusive `input.pad.intercept`).
//!
//! A manifest's `claims` are the resolver's: two loading mods that declare one claim are both kept off before the game
//! starts. This registry is the run-time half: a mod may take a claim it did not declare while no other running mod
//! holds it or declares it (a claim a mod declares is kept for it, so the first mod to call cannot take what another
//! mod was promised), and a second claimant is refused with `ClaimError` naming the holder. A mod may take a claim it
//! holds again: it is counted, and given back with its last release. Main thread only; the Mods tab reads each mod's
//! note from the published snapshot.
//!
//! A shared claim ([`Claims::take_shared`]: `items.rewards`, `items.prices`) is held by every mod that takes it at
//! once: the service that takes it refuses only a clash inside it (two mods' rewards at one place). A mod that
//! declares it in its manifest holds it alone, as an exclusive claim: a randomizer keeps every place for itself. The
//! loader keeps such a mod off while others share the claim ([`Claims::sharers`]), and tries again once a claim is
//! given back ([`Claims::take_freed`]). The declarer's refusals in [`Claims::take_as`] and the rules service stay as
//! the defence behind it: for a claim the loader does not wait on (taken alone by a mod that does not declare it, a
//! native mod's `ModClaims::take`), and for any start that would skip the loader's check.

use std::collections::BTreeMap;

use game_sites::MainThread;

use crate::error::{ApiError, ErrorClass};

/// Claims held at once.
pub const CLAIMS: usize = 16;
/// The mods whose last refusal the Mods tab notes: as many as a profile's mods list holds
/// ([`crate::services::mods_host::SET_MODS_MAX`]).
pub const NOTES: usize = 256;
/// The most bytes of a claim's name.
pub const CLAIM_MAX: usize = 127;

#[derive(Debug, Clone)]
struct Held {
    /// Its holders in the order they took it, each with its count (one, unless shared).
    holders: Vec<(String, u32)>,
    /// Several mods may hold it at once.
    shared: bool,
}

impl Held {
    fn holds(&self, id: &str) -> bool {
        self.holders.iter().any(|(h, _)| h == id)
    }

    /// The first holder other than `id`.
    fn other(&self, id: &str) -> Option<&str> {
        self.holders.iter().map(|(h, _)| h.as_str()).find(|h| *h != id)
    }
}

/// The claims registry.
#[derive(Debug, Default)]
pub struct Claims {
    held: BTreeMap<String, Held>,
    /// The claims each pending or running mod declares (the loader's).
    declared: BTreeMap<String, Vec<String>>,
    /// The last claim each mod was refused, for its note (kept for the session, at most [`NOTES`] mods).
    refused: Vec<(String, String)>,
    /// A claim was given back since the loader last asked ([`Claims::take_freed`]).
    freed: bool,
}

impl Claims {
    /// An empty registry.
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    /// A mod that starts (or waits to) declares these claims.
    pub fn declare(&mut self, id: &str, claims: &[String]) {
        if claims.is_empty() {
            self.declared.remove(id);
        } else {
            self.declared.insert(id.to_owned(), claims.to_vec());
        }
    }

    /// A mod that no longer starts or runs declares none.
    pub fn undeclare(&mut self, id: &str) {
        self.declared.remove(id);
    }

    /// A pending or running mod other than `except` that declares `claim`.
    #[must_use]
    pub fn declarer(&self, claim: &str, except: &str) -> Option<&str> {
        self.declared
            .iter()
            .find(|(id, c)| id.as_str() != except && c.iter().any(|x| x == claim))
            .map(|(id, _)| id.as_str())
    }

    /// The holder of `claim` now (of a shared claim, the first that took it).
    #[must_use]
    pub fn holder(&self, claim: &str) -> Option<&str> {
        self.held.get(claim).and_then(|h| h.holders.first()).map(|(h, _)| h.as_str())
    }

    /// Every holder of `claim` now, in the order they took it.
    #[must_use]
    pub fn holders(&self, claim: &str) -> Vec<&str> {
        self.held.get(claim).map(|h| h.holders.iter().map(|(h, _)| h.as_str()).collect()).unwrap_or_default()
    }

    /// The mods other than `id` that share `claim` now (it is held shared), in the order they took it: what keeps a
    /// mod that declares it from starting (the loader's, at a turn-on or a Start again).
    #[must_use]
    pub fn sharers(&self, claim: &str, id: &str) -> Vec<&str> {
        self.held
            .get(claim)
            .filter(|h| h.shared)
            .map(|h| h.holders.iter().map(|(m, _)| m.as_str()).filter(|m| *m != id).collect())
            .unwrap_or_default()
    }

    /// Whether a claim was given back since the last call: a mod kept off by its sharers may start now.
    pub fn take_freed(&mut self) -> bool {
        std::mem::take(&mut self.freed)
    }

    /// Whether mod `id` declares `claim` in its manifest.
    #[must_use]
    pub fn declares(&self, id: &str, claim: &str) -> bool {
        self.declared.get(id).is_some_and(|c| c.iter().any(|x| x == claim))
    }

    /// Mod `id` takes `claim`: `ClaimError` naming the claim and the holder (its two fields) when another holds or
    /// declares it.
    pub fn take(&mut self, _main: &MainThread, id: &str, claim: &str) -> Result<(), ApiError> {
        self.take_as(id, claim, false)
    }

    /// Mod `id` takes `claim` beside the other mods that take it so: refused only while a mod holds it alone (took it
    /// with [`Claims::take`], or declares it), and taken alone when `id` itself declares it.
    pub fn take_shared(&mut self, _main: &MainThread, id: &str, claim: &str) -> Result<(), ApiError> {
        let shared = !self.declares(id, claim);
        self.take_as(id, claim, shared)
    }

    fn take_as(&mut self, id: &str, claim: &str, shared: bool) -> Result<(), ApiError> {
        if claim.len() > CLAIM_MAX {
            return Err(ApiError::argument(format!("a claim's name is at most {CLAIM_MAX} bytes")));
        }
        // (a claim another mod declares is kept for it, shared or not: a declarer running while others share it (the
        // loader's check missed) takes it once they are gone)
        let declarer = self.declarer(claim, id).map(str::to_owned);
        let who = match self.held.get_mut(claim) {
            Some(h) if h.shared && shared && declarer.is_some() => declarer,
            // (held: again by its holder, or beside the others when everyone shares it)
            Some(h) if h.shared && shared => {
                match h.holders.iter_mut().find(|(m, _)| m == id) {
                    Some((_, n)) => *n += 1,
                    None => h.holders.push((id.to_owned(), 1)),
                }
                return Ok(());
            }
            // (again by its only holder: counted. A shared one taken alone (`take`) is held alone from now on,
            // with the takes it had: its other releases still count)
            Some(h) if h.holders.len() == 1 && h.holders[0].0 == id => {
                h.holders[0].1 += 1;
                h.shared &= shared;
                return Ok(());
            }
            Some(h) => h.other(id).map(str::to_owned),
            None => self.declarer(claim, id).map(str::to_owned),
        };
        if let Some(who) = who {
            self.refuse(id, format!("Refused the claim {claim}: {who} holds it."));
            host_sys::log::warn(&format!(
                "script runtime: {id} asked for the claim {claim}, which {who} holds: refused"
            ));
            return Err(ApiError::new(ErrorClass::Claim, format!("{who} holds the claim {claim}"))
                .with_field(0, claim)
                .with_field(1, who));
        }
        if self.held.len() >= CLAIMS {
            return Err(ApiError::new(ErrorClass::Claim, "no room for another claim")
                .with_field(0, claim)
                .with_field(1, "(no room for another claim)"));
        }
        self.held.insert(claim.to_owned(), Held { holders: vec![(id.to_owned(), 1)], shared });
        let how = if shared { " (shared)" } else { "" };
        host_sys::log::info(&format!("script runtime: {id} takes the claim {claim}{how}"));
        Ok(())
    }

    /// What a mod was last refused, for its note in the Mods tab (a claim's, or a clash inside a shared claim's): one
    /// note a mod, at most [`NOTES`] mods (the oldest note let go past them).
    pub fn refuse(&mut self, id: &str, text: String) {
        if let Some(r) = self.refused.iter_mut().find(|(m, _)| m == id) {
            r.1 = text;
            return;
        }
        if self.refused.len() >= NOTES {
            self.refused.remove(0);
        }
        self.refused.push((id.to_owned(), text));
    }

    /// Mod `id` releases `claim` once: given back at its last release.
    pub fn release(&mut self, _main: &MainThread, id: &str, claim: &str) {
        let Some(h) = self.held.get_mut(claim) else { return };
        let Some(i) = h.holders.iter().position(|(m, _)| m == id) else { return };
        h.holders[i].1 -= 1;
        if h.holders[i].1 == 0 {
            h.holders.remove(i);
            host_sys::log::info(&format!("script runtime: {id} gives back the claim {claim}"));
        }
        if h.holders.is_empty() {
            self.held.remove(claim);
            self.freed = true;
        }
    }

    /// A mod stopped: every claim it holds is free (a shared one stays the others').
    pub fn gone(&mut self, id: &str) {
        let before = self.held.len();
        self.held.retain(|c, h| {
            if h.holds(id) {
                h.holders.retain(|(m, _)| m != id);
                if h.holders.is_empty() {
                    host_sys::log::info(&format!("script runtime: {id} stopped: the claim {c} is free"));
                } else {
                    let others = h.holders.iter().map(|(m, _)| m.as_str()).collect::<Vec<_>>().join(", ");
                    host_sys::log::info(&format!(
                        "script runtime: {id} stopped: it no longer holds the shared claim {c} ({others} still do)"
                    ));
                }
            }
            !h.holders.is_empty()
        });
        self.freed |= self.held.len() < before;
        self.declared.remove(id);
    }

    /// The claims a mod holds, in order.
    #[must_use]
    pub fn held_by(&self, id: &str) -> Vec<&str> {
        self.held.iter().filter(|(_, h)| h.holds(id)).map(|(c, _)| c.as_str()).collect()
    }

    /// What the Mods tab says of a mod's claims: what it holds, and the last it was refused.
    #[must_use]
    pub fn note(&self, id: &str) -> String {
        let held = self.held_by(id);
        let mut out = if held.is_empty() { String::new() } else { format!("Holds the claim {}.", held.join(", ")) };
        if let Some((_, r)) = self.refused.iter().find(|(m, _)| m == id) {
            if !out.is_empty() {
                out.push(' ');
            }
            out.push_str(r);
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn one_holder_counted_and_declared_claims_kept() {
        let main = MainThread::for_tests();
        let mut c = Claims::new();
        c.declare("b/cam", &["camera".into()]);
        let e = c.take(&main, "a/x", "camera").unwrap_err();
        assert_eq!(e.class, ErrorClass::Claim);
        assert_eq!(e.fields, [Some("camera".into()), Some("b/cam".into())], "the claim, then its holder");
        assert_eq!(c.note("a/x"), "Refused the claim camera: b/cam holds it.");
        c.take(&main, "b/cam", "camera").unwrap();
        c.take(&main, "b/cam", "camera").unwrap();
        c.release(&main, "b/cam", "camera");
        assert_eq!(c.holder("camera"), Some("b/cam"), "given back with its last release");
        assert_eq!(c.note("b/cam"), "Holds the claim camera.");
        c.gone("b/cam");
        assert_eq!(c.holder("camera"), None);
        c.take(&main, "a/x", "camera").unwrap();
    }

    #[test]
    fn a_shared_claim_is_every_takers_and_a_declarer_holds_it_alone() {
        let main = MainThread::for_tests();
        let mut c = Claims::new();
        c.take_shared(&main, "a/x", "items.rewards").unwrap();
        c.take_shared(&main, "b/y", "items.rewards").unwrap();
        c.take_shared(&main, "b/y", "items.rewards").unwrap();
        assert_eq!(c.holders("items.rewards"), ["a/x", "b/y"]);
        assert_eq!(c.note("b/y"), "Holds the claim items.rewards.");
        let e = c.take(&main, "c/z", "items.rewards").unwrap_err();
        assert_eq!(e.fields, [Some("items.rewards".into()), Some("a/x".into())], "no one takes it alone now");
        c.release(&main, "a/x", "items.rewards");
        c.release(&main, "b/y", "items.rewards");
        assert_eq!(c.holders("items.rewards"), ["b/y"], "counted");
        c.gone("b/y");
        assert_eq!(c.holder("items.rewards"), None);
        // (a randomizer declares it: alone, whoever asks first)
        c.declare("r/rando", &["items.rewards".into()]);
        let e = c.take_shared(&main, "a/x", "items.rewards").unwrap_err();
        assert_eq!(e.fields[1].as_deref(), Some("r/rando"));
        c.take_shared(&main, "r/rando", "items.rewards").unwrap();
        c.undeclare("r/rando");
        assert!(c.take_shared(&main, "a/x", "items.rewards").is_err(), "held alone");
    }

    /// The sole holder of a shared claim taking it alone (`take`: a native mod's `ModClaims::take`) keeps what it
    /// holds: the count of its shared takes stays, so a release of one of them does not free the claim its other
    /// rules still hold; and it is not refused for want of room, the claim being held already.
    #[test]
    fn the_sole_holder_of_a_shared_claim_taking_it_alone_keeps_its_count() {
        let main = MainThread::for_tests();
        let mut c = Claims::new();
        c.take_shared(&main, "a/x", "items.rewards").unwrap();
        c.take_shared(&main, "a/x", "items.rewards").unwrap();
        for k in 1..CLAIMS {
            c.take(&main, "b/fill", &format!("fill.{k}")).unwrap();
        }
        c.take(&main, "a/x", "items.rewards").expect("held already: no room needed");
        assert!(c.take_shared(&main, "c/z", "items.rewards").is_err(), "held alone now");
        c.release(&main, "a/x", "items.rewards");
        c.release(&main, "a/x", "items.rewards");
        assert_eq!(c.holder("items.rewards"), Some("a/x"), "its third take is still held");
        c.release(&main, "a/x", "items.rewards");
        assert_eq!(c.holder("items.rewards"), None, "given back with its last release");
    }

    /// A stopped mod's shared claim that other mods still hold is not said to be free.
    #[test]
    fn a_stopped_mod_s_shared_claim_still_held_is_not_said_free() {
        let main = MainThread::for_tests();
        let mut c = Claims::new();
        c.take_shared(&main, "a/x", "items.prices").unwrap();
        c.take_shared(&main, "b/y", "items.prices").unwrap();
        c.take(&main, "a/x", "camera").unwrap();
        c.gone("a/x");
        assert_eq!(c.holders("items.prices"), ["b/y"]);
        let lines: Vec<String> = host_sys::fake::log_lines().into_iter().map(|(_, t)| t).collect();
        assert!(lines.iter().any(|t| t == "script runtime: a/x stopped: the claim camera is free"), "{lines:?}");
        assert!(!lines.iter().any(|t| t.contains("the claim items.prices is free")), "b/y holds it still: {lines:?}");
    }

    /// Each mod's last refusal stays its note in the Mods tab, whatever the number of mods refused: a 17th mod refused
    /// does not take the 16th's note (the notes are a mod's each, not bound by the claims held at once).
    #[test]
    fn each_refused_mod_keeps_its_note() {
        let main = MainThread::for_tests();
        let mut c = Claims::new();
        c.take(&main, "h/holder", "camera").unwrap();
        for i in 0..=CLAIMS {
            assert!(c.take(&main, &format!("m/{i}"), "camera").is_err());
        }
        for i in 0..=CLAIMS {
            assert_eq!(c.note(&format!("m/{i}")), "Refused the claim camera: h/holder holds it.", "m/{i}");
        }
    }
}
