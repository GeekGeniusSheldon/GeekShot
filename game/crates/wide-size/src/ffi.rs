//! The C side (`host/hos_wide_size.h`): what `host/nn_applet.c`, `host/hos_main.c` and `host/rx_backend.c` call.
//! Each is the crate's own function, so the host's sizes are the menu's and the widescreen mod's, bit for bit. A null
//! out-pointer is left alone; nothing here allocates, locks or panics.
#![allow(unsafe_code)]

use core::ffi::{CStr, c_char, c_int, c_uint};

use crate::{Ratio, Size};

/// Writes `size` to `w` and `h`, each when it is not null.
///
/// # Safety
///
/// `w` and `h` null or writable.
unsafe fn put(size: Size, w: *mut c_uint, h: *mut c_uint) {
    // SAFETY: the caller's contract: each null or writable.
    unsafe {
        if let Some(w) = w.as_mut() {
            *w = size.0;
        }
        if let Some(h) = h.as_mut() {
            *h = size.1;
        }
    }
}

/// [`crate::output_size_valid`]: 1 for a custom output size the game accepts.
#[unsafe(no_mangle)]
pub extern "C" fn hos_output_size_valid(w: u32, h: u32) -> c_int {
    c_int::from(crate::output_size_valid((w, h)))
}

/// [`crate::output_default`]: the Output resolution when none is chosen, for a main screen of `sw` x `sh` (0 x 0: not
/// known), to `*w` x `*h`.
///
/// # Safety
///
/// `w` and `h` null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_output_default(sw: u32, sh: u32, w: *mut u32, h: *mut u32) {
    // SAFETY: the caller's contract.
    unsafe { put(crate::output_default((sw, sh)), w, h) };
}

/// The shape `HOS_ASPECT`'s text says ([`Ratio::parse`]: `21:9`, `2.3889`) to `*num` / `*den`, in lowest terms: 1, or 0
/// for none (null, nothing written, 0, a negative), both then 0.
///
/// # Safety
///
/// `text` null or a NUL-terminated string; `num` and `den` null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_wide_ratio_parse(text: *const c_char, num: *mut u32, den: *mut u32) -> c_int {
    // SAFETY: the caller's contract.
    let bytes = (!text.is_null()).then(|| unsafe { CStr::from_ptr(text) }.to_bytes());
    // (the text as far as it is UTF-8: a shape is ASCII, and nothing is copied)
    let text = bytes.map(|b| {
        core::str::from_utf8(b).unwrap_or_else(|e| core::str::from_utf8(&b[..e.valid_up_to()]).unwrap_or_default())
    });
    let r = text.and_then(Ratio::parse).unwrap_or(Ratio::NONE);
    // SAFETY: the caller's contract.
    unsafe { put((r.num(), r.den()), num, den) };
    c_int::from(r.is_known())
}

/// The budget `HOS_WIDE_MAX_PX`'s text sets ([`crate::max_switch`], the start's and the menu's reading), 0 for none
/// (null, under 640 x 360's pixels, text no number starts): `hos_wide_max_env`'s, so the renderer's fallback picture
/// takes the start's budget (`0x800000` none, as the start reads it; C's `atof` read 8388608).
///
/// # Safety
///
/// `text` null or a NUL-terminated string.
#[unsafe(no_mangle)]
#[allow(clippy::cast_precision_loss, reason = "a pixel count within LEAST_PX..MOST_PX, exact in an f64")]
pub unsafe extern "C" fn hos_wide_max_parse(text: *const c_char) -> f64 {
    // SAFETY: the caller's contract.
    let bytes = (!text.is_null()).then(|| unsafe { CStr::from_ptr(text) }.to_bytes());
    // (the text as far as it is UTF-8: a number is ASCII, and nothing is copied)
    let text = bytes.map(|b| {
        core::str::from_utf8(b).unwrap_or_else(|e| core::str::from_utf8(&b[..e.valid_up_to()]).unwrap_or_default())
    });
    crate::max_switch(text).map_or(0.0, |px| px as f64)
}

/// [`crate::shown`]: the picture an output of `ow` x `oh` shows, worked out without the start's, for a screen of
/// `sw` x `sh` (0 x 0: not known) and the Aspect ratio (`ultrawide`: the monitor's shape), to `*w` x `*h`.
/// `headset`: the VR Headset row as the run started (not 0: on), which lets the picture be narrower than 5:4.
/// `max_switch_px`: `HOS_WIDE_MAX_PX`'s value as the host read it (`hos_wide_max_env`, 0 when not set).
///
/// # Safety
///
/// `w` and `h` null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_wide_shown(
    ow: c_uint,
    oh: c_uint,
    ultrawide: c_int,
    headset: c_int,
    sw: c_uint,
    sh: c_uint,
    max_switch_px: f64,
    w: *mut c_uint,
    h: *mut c_uint,
) {
    let max = crate::max_of(max_switch_px);
    let size = crate::shown(
        (ow, oh),
        ultrawide != 0,
        (sw, sh),
        max.unwrap_or(crate::WIDE_MAX_PX),
        max.is_some(),
        headset != 0,
    );
    // SAFETY: the caller's contract.
    unsafe { put(size, w, h) };
}
