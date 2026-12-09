use std::path::{Path, PathBuf};

/// One of the launch's accepted Guide resources, kept together until restart.
#[must_use]
pub fn startup_file(key: &str) -> Option<PathBuf> {
    #[cfg(not(feature = "fake"))]
    {
        if !(key.starts_with("mals/")
            || key.starts_with("ui/layout2archive/common.")
            || key.starts_with("font2/scalable/external."))
        {
            return None;
        }
        let key = crate::c_string(key);
        let mut out = [0 as core::ffi::c_char; 1024];
        // SAFETY: the key is NUL-terminated, and the output holds the supplied capacity.
        if unsafe { crate::ffi::hos_prompts_startup_file(key.as_ptr(), out.as_mut_ptr(), out.len()) } == 0 {
            return None;
        }
        // SAFETY: the host returns a NUL-terminated path on success.
        Some(PathBuf::from(unsafe { core::ffi::CStr::from_ptr(out.as_ptr()) }.to_string_lossy().into_owned()))
    }
    #[cfg(feature = "fake")]
    {
        let _ = key;
        None
    }
}

/// The System page's Guide for this launch (`host/prompt_guides.c` `pg_prepare_startup`): laid out from the controls'
/// `geometry` and the 16 bindings `bind` (`HOS_SW_*` order), its placement written to `placement` and its pictures drawn
/// into the five `textures` (`gobs`: each one's block height in GOBs); true when a page was made. The stand-in host's:
/// false, the game's own Guide kept (as with no controller), so the game side's tests link without the host.
///
/// # Safety
/// `placement` is writable and laid out as `host/prompt_guides.h`'s `PgStartupPlacement` (the prompts mod's
/// `guide::Placement`). The solver keeps none of the pointers after the call.
#[must_use]
pub unsafe fn guide_startup(
    geometry: &[u8],
    bind: &[i32; 16],
    placement: *mut core::ffi::c_void,
    textures: [&mut [u8]; 5],
    gobs: &[i32; 5],
) -> bool {
    #[cfg(not(feature = "fake"))]
    {
        unsafe extern "C" {
            fn pg_prepare_startup(
                geometry: *const u8,
                size: usize,
                bind: *const i32,
                result: *mut core::ffi::c_void,
                textures: *const *mut u8,
                lengths: *const usize,
                gobs: *const i32,
            ) -> i32;
        }
        let lengths = textures.each_ref().map(|t| t.len());
        let pointers = textures.map(<[u8]>::as_mut_ptr);
        // SAFETY: the geometry and its length, 16 bindings, the caller's placement, five buffers with their lengths
        // and five GOB heights: the solver's fixed array sizes, all alive for the call and kept by none of it.
        unsafe {
            pg_prepare_startup(
                geometry.as_ptr(),
                geometry.len(),
                bind.as_ptr(),
                placement,
                pointers.as_ptr(),
                lengths.as_ptr(),
                gobs.as_ptr(),
            ) != 0
        }
    }
    #[cfg(feature = "fake")]
    {
        let _ = (geometry, bind, placement, textures, gobs);
        false
    }
}

/// The entry the prompts' font needs in a size table whose entry for the game's font is `entry`: `entry` when
/// that fits, 0 when no prompts' font is served. The stand-in host's: `entry`.
#[must_use]
pub fn font_entry(entry: u32) -> u32 {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call; the host reads its own files.
        unsafe { crate::ffi::hos_prompts_font_entry(entry) }
    }
    #[cfg(feature = "fake")]
    {
        entry
    }
}

/// The prompts' file for a RomFS path by its key (lower case, '/'), `None` when they replace none. `mod_file`: a
/// mod's file for the path: the prompts give way to it, but for the size table, which gets their entries merged in.
#[must_use]
pub fn romfs(key: &str, mod_file: Option<&Path>) -> Option<PathBuf> {
    #[cfg(not(feature = "fake"))]
    {
        let k = crate::c_string(key);
        let m = mod_file.map(|p| crate::c_string(&p.to_string_lossy()));
        let mut out = [0 as core::ffi::c_char; 1024];
        // SAFETY: NUL-terminated strings (or null) and a buffer of out.len() bytes, all outliving the call.
        let found = unsafe {
            crate::ffi::hos_prompts_romfs(
                k.as_ptr(),
                m.as_ref().map_or(core::ptr::null(), |m| m.as_ptr()),
                out.as_mut_ptr(),
                out.len(),
            )
        };
        if found == 0 {
            return None;
        }
        // SAFETY: the host wrote a NUL-terminated path into out (zeroed, so it ends anyway).
        Some(PathBuf::from(unsafe { core::ffi::CStr::from_ptr(out.as_ptr()) }.to_string_lossy().into_owned()))
    }
    #[cfg(feature = "fake")]
    {
        let _ = (key, mod_file);
        None
    }
}
