//! The mods' ExeFS patches switched at the start (`api::loader::switch`): the build's table (`exefs_switch.txt` in
//! the game folder) read, each switch set as the loader found its mod ([`hos_patch_on`]), and the bytes written into
//! the game's main image before any of its code runs. Without a readable table, the flags and image stay all on.

use api::loader::{Loader, switch};
use std::path::Path;
use std::sync::atomic::{AtomicU8, Ordering};

/// Each switch's byte, by number: 1 while its mod is on at this start. A function a switched mod's code changes was
/// translated for every state of its switches and tests theirs at its entry (the lift's `switch::FLAGS`): all on, it
/// runs as built; else it goes to the version for their state. Set once, before the guest's first instruction.
#[unsafe(no_mangle)]
#[allow(non_upper_case_globals)]
pub static hos_patch_on: [AtomicU8; 256] = [const { AtomicU8::new(1) }; 256];

/// The switches set and their bytes written: on the host's main thread at `game_init`, after the loader's scan and
/// before the guest's first instruction. How many bytes were written.
pub fn apply(loader: &Loader, game_dir: &Path) -> usize {
    apply_at_start(game_dir, |id| loader.switch_on(id), &hos_patch_on)
}

fn apply_at_start(game_dir: &Path, on: impl Fn(&str) -> bool, flags: &[AtomicU8; 256]) -> usize {
    let path = game_dir.join(switch::FILE);
    // A fresh guest image always contains every switched patch, including on a second initialization.
    for flag in flags {
        flag.store(1, Ordering::Relaxed);
    }
    let parsed = match read_table(&path) {
        Ok(p) => p,
        Err(why) if why.kind() == std::io::ErrorKind::NotFound => return 0,
        Err(why) => {
            host_sys::log::warn(&format!(
                "mods: {} cannot be read ({why}): the switched mods' patches stay as the build left them (all on)",
                path.display()
            ));
            return 0;
        }
    };
    let decided = switch::apply(&parsed.tables(), |n| on(&parsed.mods[n]));
    for (n, &on) in decided.on.iter().enumerate() {
        flags[n].store(u8::from(on), Ordering::Relaxed);
    }
    let base = host_sys::info::main_image().base;
    let (mut set, mut outside) = (0usize, 0usize);
    for (off, byte) in &decided.writes {
        match host_sys::mem::range(base.wrapping_add(u64::from(*off)), 1) {
            Some(p) => {
                // SAFETY: one byte of the guest window, mapped for the whole run; no guest code runs yet.
                unsafe { p.as_ptr().write(*byte) };
                set += 1;
            }
            None => outside += 1,
        }
    }
    for (n, m) in parsed.mods.iter().enumerate() {
        let on = decided.on.get(n).copied().unwrap_or(false);
        host_sys::log::info(&format!(
            "mods: {m}: its ExeFS patches are {} at this start (built in behind a switch)",
            if on { "on" } else { "off" }
        ));
    }
    host_sys::log::info(&format!(
        "mods: ExeFS patches: {} of {} switched mods on; {set} bytes of the game's data set to match{}",
        decided.count_on(),
        parsed.mods.len(),
        if outside > 0 { " (some lie outside the game's memory: left)" } else { "" }
    ));
    set
}

/// Read at most one byte beyond the build's size limit before committing any switches.
fn read_table(path: &Path) -> std::io::Result<switch::Parsed> {
    use std::io::{Error, ErrorKind, Read};
    let mut text = String::new();
    std::fs::File::open(path)?.take(switch::FILE_MAX as u64 + 1).read_to_string(&mut text)?;
    if text.len() > switch::FILE_MAX {
        return Err(Error::new(ErrorKind::InvalidData, "table exceeds the size limit"));
    }
    switch::parse(&text).map_err(|e| Error::new(ErrorKind::InvalidData, e))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_unreadable_table_keeps_the_all_on_image_and_dispatch() {
        let dir = std::env::temp_dir().join(format!("longshot-switch-table-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join(switch::FILE);
        let flags = [const { AtomicU8::new(0) }; 256];
        let start = || apply_at_start(&dir, |_| false, &flags);
        host_sys::fake::reset();
        host_sys::fake::map(0x10, 1);
        for bad in [Some("switch\t0\tmissing\nwrite\t10\t"), Some("switch\t0\tmissing\n"), None] {
            std::fs::write(&path, "switch\t0\tmissing\nwrite\t10\taa\tgame\nwrite\t10\t01\t0\n").unwrap();
            assert_eq!(start(), 1);
            assert_eq!(flags[0].load(Ordering::Relaxed), 0, "the absent mod is off");
            assert_eq!(host_sys::fake::read(0x10, 1), [0xaa]);
            host_sys::fake::write(0x10, &[1]); // fresh all-on image for the next start
            match bad {
                Some(text) => std::fs::write(&path, text).unwrap(),
                None => std::fs::remove_file(&path).unwrap(),
            }
            assert_eq!(start(), 0);
            assert_eq!(host_sys::fake::read(0x10, 1), [1], "keep the image's bytes");
            assert_eq!(flags[0].load(Ordering::Relaxed), 1, "dispatch the image's code");
        }
        std::fs::remove_dir(&dir).unwrap();
    }
}
