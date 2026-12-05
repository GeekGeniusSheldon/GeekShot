/// The thread's nn::os TLS slot, as `GetTlsValue` reads it: 0 off a guest thread or past the slots.
#[must_use]
pub fn tls_get(slot: u32) -> u64 {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call on the calling thread's own slots.
        unsafe { crate::ffi::hos_guest_tls_get(slot) }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::tls_get(slot)
    }
}

/// Sets the thread's nn::os TLS slot, as `SetTlsValue` writes it: nothing off a guest thread or past the slots.
pub fn tls_set(slot: u32, value: u64) {
    #[cfg(not(feature = "fake"))]
    // SAFETY: a value call on the calling thread's own slots.
    unsafe {
        crate::ffi::hos_guest_tls_set(slot, value);
    }
    #[cfg(feature = "fake")]
    crate::fake::tls_set(slot, value);
}
