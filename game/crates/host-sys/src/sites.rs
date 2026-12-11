use core::ffi::c_int;

/// A C site callback of the host's.
pub type CSiteFn = unsafe extern "C" fn(*mut crate::Ctx) -> c_int;

/// The stand-in host's callback for every site: nothing done.
#[cfg(feature = "fake")]
unsafe extern "C" fn none(_: *mut crate::Ctx) -> c_int {
    0
}

macro_rules! site_fns {
    ($($(#[$m:meta])* $name:ident => $c:ident;)*) => {$(
        $(#[$m])*
        #[must_use]
        pub fn $name() -> CSiteFn {
            #[cfg(not(feature = "fake"))]
            {
                crate::ffi::$c
            }
            #[cfg(feature = "fake")]
            {
                none
            }
        }
    )*};
}

site_fns! {
    /// `zstd.stream`: the decode on the host's libzstd (host/hos_zstd.c).
    zstd_stream => hos_zstd_stream;
    /// `zstd.frames`: the whole-buffer decode (host/hos_zstd.c).
    zstd_frames => hos_zstd_frames;
    /// `present.eventPoll` and `present.eventPollLoop`: the game's present poll answered at once with the render thread,
    /// else the call made (host/nvn_native.c).
    present_event_poll => hos_site_present_event_poll;
    /// `frame.limiterWait`: the frame limiter's wait up to the frame before's upscale with HOS_FRAME_SKIP_TAIL, else the call
    /// made (host/nvn_native.c).
    frame_limiter_wait => hos_site_frame_limiter_wait;
    /// `shadow.characterSide`: a character's shadow map side rounded up to a multiple of 64, HOS_SHADOW_SIDE (host/nvn_native.c).
    shadow_character_side => hos_site_shadow_character_side;
    /// `present.pollSleep`: the next sleep counted as the present poll's (host/hos_thread.c).
    present_poll_sleep => hos_site_present_poll_sleep;
    /// `present.queueWait`: the presentation thread's idle wait watched (host/nvn_native.c).
    present_queue_wait => hos_site_present_queue_wait;
    /// `present.preAcquire`: the preview window published or swapped back (host/nvn_native.c).
    present_pre_acquire => hos_site_present_pre_acquire;
    /// `present.windowMade`: the call made, the window's owner recorded (host/nvn_native.c).
    present_window_made => hos_site_present_window_made;
    /// `output.nativeRebuild`: the native output's rebuild deferred while a detached output is published
    /// (host/nvn_native.c, which keeps that state).
    defer_native_output_rebuild => hos_defer_native_output_rebuild;
}
