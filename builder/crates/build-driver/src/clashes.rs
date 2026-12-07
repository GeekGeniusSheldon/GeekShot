//! The mods' ExeFS patches against the game's hook sites: a patch file that would stop one resolving is refused,
//! naming the site (docs/dev/reference/hooks.md). Here, over game-files' patches and the sites' tables, so neither of
//! those crates depends on the other.

use build_core::{Error, Result};
use game_files::nso::Nso;
use game_files::patches::{Kind, PatchFile};
use std::collections::BTreeMap;

/// A site placed in main's shipped code: the site, its code site, its signature's word index (none for a site in
/// another's function), its function's entry (word index), and the words it needs ([`needs`]).
type Placed<'a> = (&'a sites::Site, &'a sites::CodeSite, Option<usize>, i64, BTreeMap<i64, Need>);

/// How a word a site needs may change.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Need {
    /// Not at all.
    Exact,
    /// Only in the bits its signature word ignores.
    Masked(sites::MaskedWord),
}

/// Any call (`bl`), as a signature word reads it.
const ANY_CALL: sites::MaskedWord = sites::MaskedWord { value: 0x9400_0000, mask: 0xfc00_0000 };

/// The words a site needs, by word index: its signature's and its guards' as their words read them (a change to a
/// bit a signature word ignores leaves the site found), the word it is hooked at, and a jump's target. The word it is
/// hooked at is needed as it is, but for one case: a call its signature takes with any target, where the site either
/// lets it run (`before`) or skips that call alone (a `jump` to the next instruction). Whichever function the call
/// reaches, the site then runs or skips it whole, so a mod may point it at its own. Any other instruction a site is
/// placed at stays: a site that replaces it, narrows its branch or runs after its call reads it, and a jump site's
/// branch pointed elsewhere would be passed by the site's jump to its own place. `entry`: its function's entry, a word
/// index; `at`: its signature's first word, when found by one.
fn needs(c: &sites::CodeSite, at: Option<usize>, entry: i64) -> BTreeMap<i64, Need> {
    let mut out = BTreeMap::new();
    let mut masked = |start: i64, sig: &sites::Signature| {
        for (j, m) in sig.words().iter().enumerate() {
            out.insert(start + j as i64, Need::Masked(*m));
        }
    };
    if let (Some(at), Some(sig)) = (at, &c.signature) {
        masked(at as i64, sig);
    }
    for g in &c.guards {
        masked(entry + (g.offset / 4) as i64, &g.signature);
    }
    if let Some(off) = c.offset {
        let k = entry + if c.form.at_offset() { (off / 4) as i64 } else { 0 };
        let runs_or_skips_it = match c.form {
            sites::Form::Before => true,
            sites::Form::Jump => c.to == Some(off + 4),
            _ => false,
        };
        if !(runs_or_skips_it && out.get(&k) == Some(&Need::Masked(ANY_CALL))) {
            out.insert(k, Need::Exact);
        }
    }
    if c.form == sites::Form::Jump
        && let Some(to) = c.to
    {
        out.insert(entry + (to / 4) as i64, Need::Exact);
    }
    out
}

/// The first word of `need` that `new` (the changed words, by word index) changes as the site cannot have it.
fn stopped(need: &BTreeMap<i64, Need>, new: &BTreeMap<i64, u32>) -> Option<i64> {
    need.iter()
        .find(|&(k, n)| {
            new.get(k).is_some_and(|&w| match n {
                Need::Exact => true,
                Need::Masked(m) => !m.matches(w),
            })
        })
        .map(|(&k, _)| k)
}

/// A code or data file that changes the code a hook site is found by or hooked at, or makes its signature match a
/// second place, is refused, its note naming the site: the site is the engine's, and without this the lift would stop.
/// Each file is checked on its own against main as it ships. Returns the refused files' indexes.
pub fn refuse(main: &Nso, tables: &sites::Tables, files: &mut [PatchFile]) -> Result<Vec<usize>> {
    let host = tables.host().map_err(|e| Error::format("hooks", e.to_string()))?;
    let Some(loaded) =
        sites::load(tables, &main.build_id, host.as_ref()).map_err(|e| Error::format("hooks", e.to_string()))?
    else {
        return Ok(Vec::new());
    };
    let sites = loaded.sites;
    let text_end = (main.segments[0].offset + main.segments[0].size) as usize;
    let words: Vec<u32> = main.image[..text_end.min(main.image.len())]
        .as_chunks::<4>()
        .0
        .iter()
        .map(|c| u32::from_le_bytes(*c))
        .collect();
    let n = words.len();
    let code: Vec<(&sites::Site, &sites::CodeSite)> = sites.iter().filter_map(|s| s.code().map(|c| (s, c))).collect();
    // (site, signature at (word index), entry, the words it needs as they are)
    let mut placed: Vec<Placed> = Vec::new();
    let mut entries = BTreeMap::new();
    for &(s, c) in &code {
        let Some(sig) = &c.signature else { continue };
        let hits = sig.find(&words, 0, 2);
        if hits.len() == 1 {
            let at = (hits[0] / 4) as usize;
            let entry = at as i64 - c.signature_offset / 4;
            entries.insert(s.name.clone(), entry);
            placed.push((s, c, Some(at), entry, needs(c, Some(at), entry)));
        }
    }
    for &(s, c) in &code {
        if let Some(inside) = &c.inside
            && let Some(&e) = entries.get(inside)
        {
            placed.push((s, c, None, e, needs(c, None, e)));
        }
    }
    let mut refused = std::collections::BTreeSet::new();
    for (i, f) in files.iter_mut().enumerate() {
        if !f.kind.applies() {
            continue;
        }
        let mut new: BTreeMap<i64, u32> = BTreeMap::new();
        for &(off, byte) in &f.writes {
            let k = off as usize;
            if k < 4 * n {
                let w = new.get(&((k / 4) as i64)).copied().unwrap_or(words[k / 4]);
                let shift = 8 * (k % 4);
                new.insert((k / 4) as i64, (w & !(0xff << shift)) | (u32::from(byte) << shift));
            }
        }
        new.retain(|&k, w| *w != words[k as usize]);
        if new.is_empty() {
            continue;
        }
        let word_at = |t: usize| new.get(&(t as i64)).copied().unwrap_or(words[t]);
        let mut why = None;
        for (s, c, at, e, need) in &placed {
            if let Some(hit) = stopped(need, &new) {
                why = Some(format!(
                    "it changes f_{:x}+{:#x}, the code the site is found by or hooked at: it would stop the game's hook site {} \
                     (docs/dev/reference/hooks.md)",
                    c.function,
                    4 * (hit - e),
                    s.name
                ));
                break;
            }
            let (Some(at), Some(sig)) = (at, &c.signature) else { continue };
            let starts: std::collections::BTreeSet<i64> =
                new.keys().flat_map(|&k| (0..sig.len() as i64).map(move |j| k - j)).collect();
            let second = starts.iter().any(|&t| {
                t >= 0
                    && t as usize != *at
                    && t as usize + sig.len() <= n
                    && sig.words().iter().enumerate().all(|(j, m)| m.matches(word_at(t as usize + j)))
            });
            if second {
                why = Some(format!(
                    "it makes the site's signature match a second place, so the site cannot be found: it would stop the game's \
                     hook site {} (docs/dev/reference/hooks.md)",
                    s.name
                ));
                break;
            }
        }
        if let Some(note) = why {
            f.kind = Kind::Refused;
            f.note = note;
            refused.insert(i);
        }
    }
    Ok(refused.into_iter().collect())
}

#[cfg(test)]
mod tests {
    use super::*;

    // (an invented site: three plain words, then any call at +0x18 or, in `BRANCH`, any branch there, then a word;
    // the function at a made-up address)
    const CALL: &str = "11111111 22222222 33333333 94000000/fc000000 44444444";
    const BRANCH: &str = "11111111 22222222 33333333 14000000/fc000000 44444444";

    fn site(form: sites::Form, signature: &str, to: Option<u64>) -> sites::CodeSite {
        sites::CodeSite {
            function: 0x8012_3400,
            form,
            offset: Some(0x18),
            point: None,
            to,
            can_return: false,
            rule: None,
            wrapper: None,
            signature: Some(sites::Signature::parse(signature).unwrap()),
            signature_offset: 0xc,
            inside: None,
            fingerprint: None,
            guards: Vec::new(),
        }
    }

    /// A mod that points a call to its own code where a site runs before that call, or skips that call alone, and its
    /// signature takes any call there (Super Hero Boost's quick select at items.shortcutConfirm, a jump past one `bl`):
    /// the site is still found and still runs or skips the call whole, so the patch is not refused. Refused: a change
    /// to a bit the signature reads, to a jump's target, to a branch where a jump site is placed (its jump would pass
    /// the branch's new place), to a call a jump skips more than, and to the call a site replaces or runs after.
    #[test]
    fn a_call_retargeted_where_the_site_runs_or_skips_it_whole_is_no_clash() {
        // (the signature at word 0x40, the entry 0xc / 4 words before it, the site's word at entry + 0x18 / 4)
        let (at, entry) = (0x40_usize, 0x40_i64 - 3);
        let word = entry + 6;
        let changed = |k: i64, w: u32| BTreeMap::from([(k, w)]);
        let jump = needs(&site(sites::Form::Jump, CALL, Some(0x1c)), Some(at), entry);
        assert_eq!(stopped(&jump, &changed(word, 0x9461_2345)), None, "another call where the jump skips only it");
        assert_eq!(stopped(&jump, &changed(word, 0x1461_2345)), Some(word), "a branch where the signature has a call");
        assert_eq!(stopped(&jump, &changed(word - 1, 0x3333_3334)), Some(word - 1), "a word the signature reads");
        assert_eq!(stopped(&jump, &changed(word + 1, 0x9461_2345)), Some(word + 1), "the jump's target");
        let past_more = needs(&site(sites::Form::Jump, CALL, Some(0x20)), Some(at), entry);
        assert_eq!(stopped(&past_more, &changed(word, 0x9461_2345)), Some(word), "a jump past more than the call");
        let branch = needs(&site(sites::Form::Jump, BRANCH, Some(0x1c)), Some(at), entry);
        assert_eq!(stopped(&branch, &changed(word, 0x1461_2345)), Some(word), "a jump site's branch pointed elsewhere");
        let before = needs(&site(sites::Form::Before, CALL, None), Some(at), entry);
        assert_eq!(stopped(&before, &changed(word, 0x9461_2345)), None, "a call a site runs before");
        let before_branch = needs(&site(sites::Form::Before, BRANCH, None), Some(at), entry);
        assert_eq!(stopped(&before_branch, &changed(word, 0x1461_2345)), Some(word), "a branch a site runs before");
        for form in [sites::Form::Replace, sites::Form::After, sites::Form::Branch, sites::Form::Allow] {
            let n = needs(&site(form, CALL, None), Some(at), entry);
            assert_eq!(stopped(&n, &changed(word, 0x9461_2345)), Some(word), "{form:?}: the call itself");
        }
    }

    /// The repository's own Save slots site at a screen button wait's enter (`save.listWaitOpen`, as the supported
    /// build has it): a mod that makes the copy of the screen name's hash (`mov w1, w0`, at +0x34) a call to its own
    /// code, which makes the copy and returns (Unrestricted Items & Equipment's `bl age_title`), leaves the site found
    /// and hooked, so its patch file is not refused. The site swaps the hash where the lookup reads it, in w1 before
    /// +0x38, so it still reaches the lookup. Refused: a change to the hash's call, to the instruction the site is
    /// hooked at, or to the lookup that reads w1.
    #[test]
    fn a_call_in_place_of_the_save_list_wait_s_hash_copy_is_no_clash() {
        let tables = sites::Tables::new(concat!(env!("CARGO_MANIFEST_DIR"), "/../../../game"));
        let host = tables.host().unwrap();
        let loaded = sites::load(&tables, "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348", host.as_ref()).unwrap().unwrap();
        let s = loaded.sites.iter().find(|s| s.name == "save.listWaitOpen").expect("save.listWaitOpen");
        let c = s.code().expect("a code site");
        // (the function's entry at a made-up word index; its signature where the table says)
        let entry = 0x400_i64;
        let need = needs(c, Some((entry + c.signature_offset / 4) as usize), entry);
        let word = |off: i64| entry + off / 4;
        let changed = |k: i64, w: u32| BTreeMap::from([(k, w)]);
        assert_eq!(stopped(&need, &changed(word(0x34), 0x9461_2345)), None, "a call in place of the hash's copy");
        assert_eq!(stopped(&need, &changed(word(0x30), 0x1461_2345)), Some(word(0x30)), "the hash's call, a branch");
        assert_eq!(stopped(&need, &changed(word(0x38), 0x9461_2345)), Some(word(0x38)), "where the site is hooked");
        assert_eq!(stopped(&need, &changed(word(0x44), 0x9461_2345)), Some(word(0x44)), "the lookup's call");
    }
}
