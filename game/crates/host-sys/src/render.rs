#[cfg(not(feature = "fake"))]
use core::sync::atomic::Ordering::Relaxed;

/// The scene buffer is to be RGBA16F (`hos_scene_rgba16f`): a mod asked for it and HDR is Native.
#[must_use]
pub fn scene_rgba16f() -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: an atomic read of the host's switch (a volatile int it writes).
        unsafe { crate::ffi::hos_scene_rgba16f.load(Relaxed) != 0 }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::render().scene_rgba16f
    }
}

/// A mod asks for the RGBA16F scene, or no more (`hos_scene_rgba16f_wanted`): the host takes it with Native HDR
/// alone, at its next present (`scene_rgba16f`).
pub fn want_scene_rgba16f(on: bool) {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: an atomic store to the host's word (a volatile int only the game side writes).
        unsafe { crate::ffi::hos_scene_rgba16f_wanted.store(i32::from(on), Relaxed) }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::with_render(|r| r.scene_rgba16f_wanted = on);
    }
}

/// Whether a mod asks for the RGBA16F scene (`hos_scene_rgba16f_wanted`).
#[must_use]
pub fn scene_rgba16f_wanted() -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: an atomic read of the word.
        unsafe { crate::ffi::hos_scene_rgba16f_wanted.load(Relaxed) != 0 }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::render().scene_rgba16f_wanted
    }
}

/// Whether the host holds the fixed resolution path (`hos_fixed_resolution`).
#[must_use]
pub fn fixed_resolution() -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: an atomic read of the host's switch (a volatile int it writes).
        unsafe { crate::ffi::hos_fixed_resolution.load(Relaxed) != 0 }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::render().fixed_resolution
    }
}

/// The fixed path's scale, a float's bits (`hos_fixed_scale_bits`; 1.0 as shipped).
#[must_use]
pub fn fixed_scale_bits() -> u32 {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: an atomic read of the host's value (a volatile uint32_t it writes).
        unsafe { crate::ffi::hos_fixed_scale_bits.load(Relaxed) }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::render().fixed_scale_bits
    }
}

/// One more frame of the dynamic path (`hos_dynres_runs`, which host/nn_vi.c reads: it holds the fixed path once
/// the dynamic one has filled the 3D's fields).
pub fn count_dynamic_frame() {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: an atomic add to the host's counter (a volatile int only this site writes).
        unsafe {
            crate::ffi::hos_dynres_runs.fetch_add(1, Relaxed);
        }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::with_render(|r| r.dynamic_frames = r.dynamic_frames.wrapping_add(1));
    }
}

/// The 3D's resolution object, for the host's log of its fields (`hos_res_module`).
pub fn publish_res_module(object: u64) {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: an atomic store to the host's word (a volatile uint64_t only this site writes).
        unsafe { crate::ffi::hos_res_module.store(object, Relaxed) }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::with_render(|r| r.res_module = object);
    }
}
