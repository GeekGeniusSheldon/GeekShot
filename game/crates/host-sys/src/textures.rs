/// What the decoder made of a texture's level 0.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Decoded {
    /// RGBA8, its values as stored.
    Done(Vec<u8>),
    /// A format it does not take (float, signed, 16-bit).
    NotTaken,
    /// Data shorter than the level, or a size it refuses.
    Bad,
    /// No decoder yet: the renderer may still load (ask again later).
    Later,
    /// No decoder, and there will be none.
    Never,
}

/// Level 0 of a texture (its BRTI's format, `width` x `height`, its blocks' height as log2 of GOBs, its data)
/// made RGBA8. The stand-in host has no renderer: [`Decoded::Never`].
#[must_use]
pub fn decode(format: u32, width: u32, height: u32, gobs: u32, data: &[u8]) -> Decoded {
    let Some(n) = (width as usize).checked_mul(height as usize).and_then(|n| n.checked_mul(4)) else {
        return Decoded::Bad;
    };
    if width > 16384 || height > 16384 {
        return Decoded::Bad;
    }
    let mut rgba = vec![0u8; n];
    // SAFETY: data and rgba are live buffers of the sizes given (rgba width * height * 4 bytes, as the
    // decoder writes).
    let r = unsafe {
        crate::host::hos_texture_decode(
            format,
            width,
            height,
            gobs,
            data.as_ptr().cast(),
            data.len() as u64,
            rgba.as_mut_ptr(),
        )
    };
    match r {
        1 => Decoded::Done(rgba),
        0 => Decoded::NotTaken,
        -2 => Decoded::Later,
        -3 => Decoded::Never,
        _ => Decoded::Bad,
    }
}

/// The game's texture heap compaction copies a texture's storage next, `size` bytes from `src` to `dst`.
pub fn storage_copying(src: u64, dst: u64, size: u64) {
    // SAFETY: numbers only; the renderer checks them.
    unsafe { crate::host::hos_texture_storage_copying(src, dst, size) }
}

/// The game's texture heap compaction has copied a round's textures and gives them their new addresses next.
pub fn storage_moves() {
    // SAFETY: no arguments; the renderer takes the pages written so far.
    unsafe { crate::host::hos_texture_storage_moves() }
}

/// The game gives a moved texture its new address next, on this thread: its storage, `size` bytes, was copied from `src` to
/// `dst`, into the work area (`to_work`) or to its new place. The renderer keeps the texture's image over the move.
pub fn storage_moving(src: u64, dst: u64, size: u64, to_work: bool) {
    // SAFETY: numbers only; the renderer checks them.
    unsafe { crate::host::hos_texture_storage_moving(src, dst, size, i32::from(to_work)) }
}

/// ... and has made the texture there.
pub fn storage_moved() {
    // SAFETY: as storage_moving.
    unsafe { crate::host::hos_texture_storage_moving(0, 0, 0, 0) }
}

/// Slots of [`ui_texture_make`], each one texture at a time.
pub const UI_TEXTURES: u32 = 256;
/// A side of a [`ui_texture_make`] texture, at most pixels.
pub const UI_TEXTURE_SIDE: u32 = 256;

/// The pixels of a texture the host makes for the game's 2D UI.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum UiFormat {
    /// RGBA8 in sRGB, 4 bytes a pixel (a picture).
    Rgba8Srgb,
    /// One channel, 1 byte a pixel (a shadow, as the game's own are).
    R8,
}

/// Slot `slot`'s texture made (again) of `width` x `height` pixels, rows top first, in guest memory of the slot's own
/// and registered in the game's texture pool past the game's own descriptors: its id there, the handle the game's UI
/// binds; `None` when it cannot be (no texture pool yet, a slot or size out of range, pixels of another length). The
/// stand-in host keeps it ([`crate::fake::ui_textures`]) under id `1_000_000 + slot`.
#[must_use]
pub fn ui_texture_make(slot: u32, format: UiFormat, width: u32, height: u32, pixels: &[u8]) -> Option<u32> {
    let bpp = match format {
        UiFormat::Rgba8Srgb => 4,
        UiFormat::R8 => 1,
    };
    if slot >= UI_TEXTURES
        || !(1..=UI_TEXTURE_SIDE).contains(&width)
        || !(1..=UI_TEXTURE_SIDE).contains(&height)
        || pixels.len() != (width * height * bpp) as usize
    {
        return None;
    }
    let f = match format {
        UiFormat::Rgba8Srgb => 0,
        UiFormat::R8 => 1,
    };
    // SAFETY: `pixels` is a live buffer of width * height * bpp bytes, as the host reads for the format.
    let id = unsafe { crate::host::hos_ui_texture_make(slot, f, width, height, pixels.as_ptr()) };
    (id != 0).then_some(id)
}
