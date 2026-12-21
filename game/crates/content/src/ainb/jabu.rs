//! Jabu-Jabu's head waits four game frames before settling on the closed pose. Above 60 fps the
//! actor can switch to distant updates before the wait finishes. Hold full updates in the pending
//! branch only. The game still decides when the mouth opens and when the wait ends.

use std::path::{Path, PathBuf};

use super::model::Model;
use crate::bin::{u16_at, u32_at};
use crate::fnv::{SEED, mix};
use crate::merge::{FILES_DIR, HostRom, Rom};
use crate::sarc;

pub(crate) const PACK: &str = "Pack/Actor/Npc_JabuJabu.pack.zs";
pub(crate) const TREE: &str = "AI/Npc_JabuJabu_DefaultActor.root.ainb";

fn class(m: &Model, i: usize) -> Option<&str> {
    let rec = &m.nodes.get(i)?.rec;
    (u16_at(rec, 0)? == 0).then_some(())?;
    m.str(u32_at(rec, 8)?)
}

fn child(m: &Model, i: usize, k: usize, label: &str) -> Option<usize> {
    let link = m.link(i, 2, k)?;
    (m.str(u32_at(link, 4)?)? == label).then_some(u32_at(link, 0)? as usize)
}

/// Both sides of the timer ask the same question and take the same open-mouth path on true.
fn pending(m: &Model, timer: usize) -> Option<usize> {
    if class(m, timer)? != "SelectorGenericFrameCounter" || m.link_count(timer, 2) != 2 {
        return None;
    }
    let frames = m.range_of(timer, 2)?;
    if m.str(u32_at(frames, 0)?)? != "CountFrames" || u32_at(frames, 8)? != 4.0f32.to_bits() {
        return None;
    }
    let waiting = child(m, timer, 0, "NotFinish")?;
    let done = child(m, timer, 1, "Finish")?;
    for i in [waiting, done] {
        if u16_at(&m.nodes.get(i)?.rec, 0)? != 7 || m.link_count(i, 2) != 2 || m.link_count(i, 0) != 1 {
            return None;
        }
    }
    let query = u32_at(m.link(waiting, 0, 0)?, 0)?;
    let idle = child(m, waiting, 1, "False")?;
    (query == u32_at(m.link(done, 0, 0)?, 0)?
        && class(m, query as usize)? == "QueryLogicGetBool"
        && child(m, waiting, 0, "True")? == child(m, done, 0, "True")?
        && idle != child(m, done, 1, "False")?
        && class(m, idle)? == "OneshotDoNothing")
        .then_some(idle)
}

pub(crate) fn hold_until_ready(tree: &[u8]) -> Option<Vec<u8>> {
    let mut m = Model::read(tree).ok()?;
    let mut matches = (0..m.nodes.len()).filter_map(|i| pending(&m, i));
    let target = matches.next()?;
    if matches.next().is_some() {
        return None;
    }
    let parents = (0..m.nodes.len()).flat_map(|i| (0..m.link_count(i, 2)).map(move |k| (i, k)));
    if parents.filter(|&(i, k)| m.link(i, 2, k).and_then(|l| u32_at(l, 0)) == Some(target as u32)).count() != 1 {
        return None;
    }
    // Keep the pending leaf's identity so its hold ends independently of the other holds.
    // Only copy a terminal action with no parameters, inputs or outputs of its own.
    let leaf = &m.nodes[target];
    if leaf.nlinks != 0 {
        return None;
    }
    let (_, action) = m.nodes.iter().enumerate().find(|&(i, node)| {
        class(&m, i) == Some("ExecuteLODHoldDisableCounter")
            && node.nlinks == 0
            && node.rec[4..8] == leaf.rec[4..8]
            && (0..m.imm.len() + m.io.len()).all(|k| m.range_of(i, k) == Some(&[]))
    })?;
    let action = action.clone();
    let leaf = &mut m.nodes[target];
    leaf.rec[8..16].copy_from_slice(&action.rec[8..16]);
    leaf.body = action.body;
    m.write().ok()
}

/// Keep the archive and every member the same size so the game's resource size table still fits.
fn corrected(rom: &dyn Rom, source: Option<&Path>) -> Option<Vec<u8>> {
    let mut pack = match source {
        Some(path) => rom.host(path, true)?,
        None => rom.game_original(PACK)?,
    };
    let members = sarc::members(&pack).ok()?;
    let mut trees = members.iter().filter(|member| member.name == TREE.as_bytes());
    let tree = trees.next()?.data;
    if trees.next().is_some() {
        return None;
    }
    // SARC members can share bytes even when their names differ.
    let start = tree.as_ptr().addr();
    let end = start + tree.len();
    if members.iter().any(|member| {
        let at = member.data.as_ptr().addr();
        member.name != TREE.as_bytes() && !member.data.is_empty() && at < end && start < at + member.data.len()
    }) {
        return None;
    }
    // A mod can supply a tree through a whole pack, a member or an IPS patch.
    if source.is_some() {
        let original = rom.game_original(PACK)?;
        if sarc::find(&original, TREE.as_bytes()).ok()? != [tree] {
            return None;
        }
    }
    let held = hold_until_ready(tree)?;
    if held.len() != tree.len() {
        return None;
    }
    // The member data is a subslice of this pack.
    let at = start - pack.as_ptr().addr();
    pack[at..at + held.len()].copy_from_slice(&held);
    Some(pack)
}

/// Called on a read-only open after resolving the mod layers, unless a developer overlay wins.
/// Read the selected file each time so an in-place mod edit or a reload takes effect on the next open.
#[must_use]
pub fn open(guest: &str, host: &str) -> Option<PathBuf> {
    let (_, rel) = guest.split_once(':')?;
    if !rel.trim_start_matches('/').eq_ignore_ascii_case(PACK) {
        return None;
    }
    let game = host_sys::paths::dir(host_sys::paths::Dir::Game)?;
    // The host normalizes resolved paths to backslashes even on Linux.
    #[cfg(unix)]
    let native = host.replace('\\', "/");
    #[cfg(unix)]
    let host = native.as_str();
    let source = host_sys::files::romfs_rel(host).is_none().then(|| Path::new(host));
    serve(&HostRom::new(), &game.join("modcache"), source)
}

pub(crate) fn serve(rom: &dyn Rom, cache: &Path, source: Option<&Path>) -> Option<PathBuf> {
    let start = host_sys::time::now_ns();
    let pack = corrected(rom, source)?;
    let key = mix(mix(SEED, b"longshot jabu head"), &pack);
    let path = cache.join(FILES_DIR).join(format!("{key:016x}.Npc_JabuJabu.pack.zs"));
    let matches = || rom.exists(&path) && rom.host(&path, true).as_deref() == Some(pack.as_slice());
    let action = if matches() {
        "reused"
    } else if rom.write(&path, &pack, true) {
        "wrote"
    } else if matches() {
        // On Windows a competing writer may already have the corrected pack open.
        "reused"
    } else {
        host_sys::log::warn("game fix: could not cache Jabu-Jabu's pack, using the selected file");
        return None;
    };
    let ms = (host_sys::time::now_ns() - start) / 1_000_000;
    host_sys::log::info(&format!("game fix: Jabu-Jabu's initial head pose, {action} cached pack, {ms} ms"));
    Some(path)
}
