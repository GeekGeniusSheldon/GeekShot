use core::sync::atomic::Ordering::Relaxed;

/// The scene buffer is to be RGBA16F (`hos_scene_rgba16f`): a mod asked for it and HDR is Native.
#[must_use]
pub fn scene_rgba16f() -> bool {
    // SAFETY: an atomic read of the host's switch (a volatile int it writes).
    unsafe { crate::host::hos_scene_rgba16f.load(Relaxed) != 0 }
}

/// A mod asks for the RGBA16F scene, or no more (`hos_scene_rgba16f_wanted`): the host takes it with Native HDR
/// alone, at its next present (`scene_rgba16f`).
pub fn want_scene_rgba16f(on: bool) {
    // SAFETY: an atomic store to the host's word (a volatile int only the game side writes).
    unsafe { crate::host::hos_scene_rgba16f_wanted.store(i32::from(on), Relaxed) }
}

/// Whether a mod asks for the RGBA16F scene (`hos_scene_rgba16f_wanted`).
#[must_use]
pub fn scene_rgba16f_wanted() -> bool {
    // SAFETY: an atomic read of the word.
    unsafe { crate::host::hos_scene_rgba16f_wanted.load(Relaxed) != 0 }
}

/// A PNG of the next frame shown at the picture's own size, written to `path` on the renderer's thread
/// (`hos_mod_screenshot`): its ticket, `None` when not taken (no renderer, too many waiting, or a path with a NUL).
#[must_use]
pub fn screenshot(path: &std::path::Path) -> Option<i64> {
    let c = std::ffi::CString::new(path.to_string_lossy().into_owned()).ok()?;
    // SAFETY: a NUL-ended path the host copies before it returns.
    let t = unsafe { crate::host::hos_mod_screenshot(c.as_ptr()) };
    (t > 0).then_some(t)
}

/// A screenshot's state by its ticket (`hos_mod_screenshot_state`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Shot {
    /// Not written yet.
    Waiting,
    /// The file is written whole.
    Written,
    /// Not written (the disk refused it, the renderer gave it up, or the ticket is too old to be known).
    Failed,
}

/// Where the screenshot of that ticket is.
#[must_use]
pub fn screenshot_state(ticket: i64) -> Shot {
    // SAFETY: a plain read of the host's ring.
    let s = unsafe { crate::host::hos_mod_screenshot_state(ticket) };
    match s {
        0 => Shot::Waiting,
        1 => Shot::Written,
        _ => Shot::Failed,
    }
}

/// Whether the host holds the fixed resolution path (`hos_fixed_resolution`).
#[must_use]
pub fn fixed_resolution() -> bool {
    // SAFETY: an atomic read of the host's switch (a volatile int it writes).
    unsafe { crate::host::hos_fixed_resolution.load(Relaxed) != 0 }
}

/// The fixed path's scale, a float's bits (`hos_fixed_scale_bits`; 1.0 as shipped).
#[must_use]
pub fn fixed_scale_bits() -> u32 {
    // SAFETY: an atomic read of the host's value (a volatile uint32_t it writes).
    unsafe { crate::host::hos_fixed_scale_bits.load(Relaxed) }
}

/// One more frame of the dynamic path (`hos_dynres_runs`, which host/nn_vi.c reads: it holds the fixed path once
/// the dynamic one has filled the 3D's fields).
pub fn count_dynamic_frame() {
    // SAFETY: an atomic add to the host's counter (a volatile int only this site writes).
    unsafe {
        crate::host::hos_dynres_runs.fetch_add(1, Relaxed);
    }
}

/// The 3D's resolution object, for the host's log of its fields (`hos_res_module`).
pub fn publish_res_module(object: u64) {
    // SAFETY: an atomic store to the host's word (a volatile uint64_t only this site writes).
    unsafe { crate::host::hos_res_module.store(object, Relaxed) }
}
