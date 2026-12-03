//! The ReShade presets installed, gathered at the start and again when a mod's change moves them, and handed to the
//! renderer (`game.h`'s `game_reshade_presets`): Longshot's own, embedded in the program from `game/mods/*/reshade/`,
//! then each mod's that loads and holds `gfx.shader`. The renderer reads the files from the list it is handed, never
//! from a folder: it asks [`game_reshade_generation`], takes the list, copies it and gives it back.

use std::ffi::{CString, c_char};
use std::sync::Arc;

use api::reshade::{Installed, Pack, SYSTEM_MOD};

/// `GameReshadeFile` of `game.h`.
#[repr(C)]
#[derive(Debug)]
pub struct GameReshadeFile {
    /// Its path in the pack, `/` between parts.
    pub path: *const c_char,
    /// Its bytes.
    pub data: *const u8,
    /// How many.
    pub size: u64,
}

/// `GameReshadePack` of `game.h`.
#[repr(C)]
#[derive(Debug)]
pub struct GameReshadePack {
    /// The pack's files.
    pub files: *const GameReshadeFile,
    /// How many.
    pub count: u32,
}

/// `GameReshadePreset` of `game.h`.
#[repr(C)]
#[derive(Debug)]
pub struct GameReshadePreset {
    /// What the menu shows.
    pub name: *const c_char,
    /// Its INI's path in its pack.
    pub file: *const c_char,
    /// Its id, `<mod id>:<file name without .ini>`: the same preset after the list changes.
    pub id: *const c_char,
    /// Its pack's place in `packs`.
    pub pack: u32,
}

/// `GameReshadeList` of `game.h`.
#[repr(C)]
#[derive(Debug)]
pub struct GameReshadeList {
    /// Every mod's files.
    pub packs: *const GameReshadePack,
    /// The presets, in the preset row's order after Off and User.
    pub presets: *const GameReshadePreset,
    /// How many packs.
    pub pack_count: u32,
    /// How many presets.
    pub preset_count: u32,
}

/// The built-in packs (Longshot's own first), then `mods`' in their order.
#[must_use]
pub fn packs(mods: Vec<Pack>) -> Vec<Pack> {
    let mut out: Vec<Pack> = crate::registry::NATIVE_RESHADE
        .iter()
        .map(|(id, files)| Pack {
            mod_id: (*id).to_owned(),
            files: files.iter().map(|(p, b)| ((*p).to_owned(), std::borrow::Cow::Borrowed(*b))).collect(),
        })
        .collect();
    out.sort_by_key(|p| p.mod_id != SYSTEM_MOD);
    out.extend(mods);
    out
}

/// Gathers the presets and publishes the list the settings and the menu read: `true` when it is another than before.
pub fn publish(loader: &mut api::loader::Loader) -> bool {
    let before = api::reshade::installed();
    let installed = api::reshade::list(packs(loader.reshade_packs(&before.packs)));
    let (presets, mods) = (installed.presets.len(), installed.packs.len());
    let changed = api::reshade::publish(installed);
    if changed {
        host_sys::log::info(&format!("game: {presets} ReShade presets from {mods} mods"));
    }
    changed
}

/// While the game runs: the presets gathered again when the loader says a mod's switch or files moved them, and the
/// settings handed to the renderer again, so the preset chosen keeps its name's place.
pub fn frame(loader: &mut api::loader::Loader) {
    if loader.take_reshade_changed()
        && publish(loader)
        && let Some(options) = crate::settings_now::opened()
    {
        options.presets_changed();
    }
}

/// The C strings and arrays a list handed over points into. `list` is first, so that the pointer to the list is the
/// pointer to the whole, which [`game_reshade_release`] lets go.
#[repr(C)]
struct Handed {
    list: GameReshadeList,
    _strings: Vec<CString>,
    _files: Vec<Vec<GameReshadeFile>>,
    _packs: Vec<GameReshadePack>,
    _presets: Vec<GameReshadePreset>,
    _installed: Arc<Installed>,
}

fn hand(installed: Arc<Installed>) -> Box<Handed> {
    let mut strings = Vec::new();
    // (a CString's bytes stay where they are when it moves into the list)
    let mut string = |s: &str| {
        let c = CString::new(s.replace('\0', "")).unwrap_or_default();
        let p = c.as_ptr();
        strings.push(c);
        p
    };
    let files: Vec<Vec<GameReshadeFile>> = installed
        .packs
        .iter()
        .map(|pack| {
            pack.files
                .iter()
                .map(|(path, bytes)| GameReshadeFile {
                    path: string(path),
                    data: bytes.as_ptr(),
                    size: bytes.len() as u64,
                })
                .collect()
        })
        .collect();
    let presets: Vec<GameReshadePreset> = installed
        .presets
        .iter()
        .map(|p| GameReshadePreset {
            name: string(&p.name),
            file: string(&p.file),
            id: string(&p.id),
            pack: u32::try_from(p.pack).unwrap_or(u32::MAX),
        })
        .collect();
    let packs: Vec<GameReshadePack> = files
        .iter()
        .map(|f| GameReshadePack { files: f.as_ptr(), count: u32::try_from(f.len()).unwrap_or(0) })
        .collect();
    let list = GameReshadeList {
        packs: packs.as_ptr(),
        presets: presets.as_ptr(),
        pack_count: u32::try_from(packs.len()).unwrap_or(0),
        preset_count: u32::try_from(presets.len()).unwrap_or(0),
    };
    Box::new(Handed { list, _strings: strings, _files: files, _packs: packs, _presets: presets, _installed: installed })
}

/// The ReShade presets installed now, the caller's own until [`game_reshade_release`]. Any thread, after the game's
/// start.
#[unsafe(no_mangle)]
pub extern "C" fn game_reshade_presets() -> *const GameReshadeList {
    // (the whole box: `list` is at its start)
    Box::into_raw(hand(api::reshade::installed())).cast::<GameReshadeList>().cast_const()
}

/// Lets go of a list [`game_reshade_presets`] gave. Any thread.
///
/// # Safety
///
/// `list` is null or a pointer `game_reshade_presets` returned, not released before and not read after.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_reshade_release(list: *const GameReshadeList) {
    if !list.is_null() {
        // SAFETY: the caller's contract: `list` is the start of a box `game_reshade_presets` let out.
        drop(unsafe { Box::from_raw(list.cast_mut().cast::<Handed>()) });
    }
}

/// A number that moves on when the list changes, cheap to ask each frame. Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_reshade_generation() -> u64 {
    api::reshade::generation()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn longshots_own_presets_are_embedded_and_keep_every_old_choice() {
        let l = api::reshade::list(packs(Vec::new()));
        assert_eq!(l.presets.len(), 25);
        // (each number the setting had names an embedded preset, off or user)
        for n in 0..27 {
            let text = api::reshade::canonical(&n.to_string());
            assert!(l.value_of(&text).is_some(), "{n}: {text}");
        }
        for p in &l.presets {
            let files = &l.packs[p.pack].files;
            let ini = files.iter().find(|(f, _)| *f == p.file).expect("its INI");
            let ini = std::str::from_utf8(&ini.1).expect("UTF-8");
            let shader = ini.lines().find_map(|l| l.strip_prefix("Techniques=")).expect("Techniques");
            let shader = format!("shaders/{}", shader.split_once('@').expect("technique@shader").1);
            assert!(files.iter().any(|(f, _)| *f == shader), "{}: no {shader}", p.id);
        }
    }

    #[test]
    fn the_renderer_is_handed_each_preset_and_its_packs_files() {
        let l = Arc::new(api::reshade::list(packs(Vec::new())));
        let handed = hand(l.clone());
        assert_eq!(handed.list.preset_count as usize, l.presets.len());
        assert_eq!(handed._files[0].len(), l.packs[0].files.len());
    }

    #[test]
    fn a_list_handed_over_is_the_callers_until_released_whatever_is_published_after() {
        let first = Arc::new(api::reshade::list(packs(Vec::new())));
        let list = Box::into_raw(hand(first.clone())).cast::<GameReshadeList>().cast_const();
        assert_eq!(Arc::strong_count(&first), 2);
        // SAFETY: handed above, released below.
        assert_eq!(unsafe { (*list).preset_count } as usize, first.presets.len());
        // SAFETY: once, and not read after.
        unsafe { game_reshade_release(list) };
        assert_eq!(Arc::strong_count(&first), 1, "released whole");
        // SAFETY: null is allowed.
        unsafe { game_reshade_release(core::ptr::null()) };
    }
}
