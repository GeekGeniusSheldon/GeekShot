/// The Output resolution's size, `(width, height)`: 2560 x 1440 as the game ships (`hos_output_size`). Under the
/// stand-in host, the shipped size.
#[must_use]
pub fn output_size() -> (u32, u32) {
    // SAFETY: value calls; the host reads its own settings.
    unsafe { (crate::host::hos_output_size(0), crate::host::hos_output_size(1)) }
}

/// The render targets' GPU pool for this output, from the game's `game` bytes (`hos_rt_pool_size`: the host's
/// policy, scaled with the output's pixels, at least 512 MB, with the sun shadows' room). Under the stand-in host,
/// `game`.
#[must_use]
pub fn rt_pool_size(game: u64) -> u64 {
    // SAFETY: a value call.
    unsafe { crate::host::hos_rt_pool_size(game) }
}

/// The temporal upscalers' camera jitter for the projection at guest address `projection` this frame, in clip
/// space; `None` when none is added.
#[must_use]
pub fn jitter_clip(projection: u64) -> Option<[f32; 2]> {
    let mut out = [0f32; 2];
    // SAFETY: out holds the two floats the host writes.
    (unsafe { crate::host::hos_dlss_jitter_clip(projection, out.as_mut_ptr()) } != 0).then_some(out)
}
