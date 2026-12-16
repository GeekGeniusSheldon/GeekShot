//! FNV-1a, the hash the mods' cache keys, words and placement ids are made of. Its values are kept in files, saves
//! and the mods' own data, so they never change.

/// FNV-1a 64's offset basis.
pub const SEED: u64 = 0xcbf2_9ce4_8422_2325;
/// FNV-1a 32's offset basis.
pub const SEED32: u32 = 0x811c_9dc5;
const PRIME: u64 = 0x100_0000_01b3;
const PRIME32: u32 = 0x0100_0193;

/// FNV-1a 64 over `bytes`, from `h`.
#[must_use]
#[inline]
pub fn mix(h: u64, bytes: &[u8]) -> u64 {
    bytes.iter().fold(h, |h, &c| (h ^ u64::from(c)).wrapping_mul(PRIME))
}

/// FNV-1a 64 over one part of several, from `h`: its bytes and a NUL after them.
#[must_use]
#[inline]
pub fn mix_part(h: u64, part: &[u8]) -> u64 {
    mix(mix(h, part), &[0])
}

/// [`mix_part`] of a string.
#[must_use]
#[inline]
pub fn mix_str(h: u64, s: &str) -> u64 {
    mix_part(h, s.as_bytes())
}

/// FNV-1a 64 of `bytes`.
#[must_use]
#[inline]
pub fn hash(bytes: &[u8]) -> u64 {
    mix(SEED, bytes)
}

/// FNV-1a 32 over `bytes`, from `h`.
#[must_use]
#[inline]
pub fn mix32(h: u32, bytes: &[u8]) -> u32 {
    bytes.iter().fold(h, |h, &c| (h ^ u32::from(c)).wrapping_mul(PRIME32))
}

/// FNV-1a 32 of `bytes`.
#[must_use]
#[inline]
pub fn hash32(bytes: &[u8]) -> u32 {
    mix32(SEED32, bytes)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hashes_as_fnv_1a() {
        assert_eq!(hash(b""), SEED);
        assert_eq!(hash(b"abc"), 0xe71f_a219_0541_574b);
        assert_eq!(mix_str(hash(b"ab"), "c"), hash(b"abc\0"));
        assert_eq!(hash32(b""), SEED32);
        assert_eq!(hash32(b"a"), 0xe40c_292c);
    }
}
