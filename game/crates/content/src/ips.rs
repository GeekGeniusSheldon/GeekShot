//! IPS and IPS32 patches, as the emulators apply a mod's `romfs_ext/<path>.ips` to a RomFS file (yuzu's lineage,
//! `ips_layer.cpp`'s `PatchIPS`): on the file's bytes as stored (a `.zs` file's compressed frame), never growing it.
//! [`crate::merge`] applies them; docs/modding/files.md says what an emulator mod's folders do here.
//!
//! The format: `PATCH` (IPS) or `IPS32`, then records until `EOF` (IPS) or `EEOF` (IPS32). A record is a big-endian
//! offset of 3 bytes (IPS) or 4 (IPS32) and a big-endian length of 2: a length of 0 is a run, a big-endian count of 2
//! and the byte to repeat; else that many bytes to write. As the emulators do: an offset past the file's end refuses
//! the whole patch, a record that runs past the end is cut at it, a patch cut short or with no end marker is refused,
//! and an empty file is not patched. A refused patch leaves the file as it was.

/// `ips` applied to `data`: the patched bytes, or `None` when the emulators would not apply it (see the module's doc).
#[must_use]
pub fn apply(data: &[u8], ips: &[u8]) -> Option<Vec<u8>> {
    let wide = match ips.get(..5)? {
        b"PATCH" => false,
        b"IPS32" => true,
        _ => return None,
    };
    if data.is_empty() {
        return None;
    }
    let mut out = data.to_vec();
    let (head, end): (usize, &[u8]) = if wide { (4, b"EEOF") } else { (3, b"EOF") };
    let mut at = 5;
    let take = |at: &mut usize, n: usize| -> Option<&[u8]> {
        let s = ips.get(*at..at.checked_add(n)?)?;
        *at += n;
        Some(s)
    };
    loop {
        let rec = take(&mut at, head)?;
        if rec == end {
            return Some(out);
        }
        let offset = rec.iter().fold(0usize, |v, &b| (v << 8) | usize::from(b));
        if offset > out.len() {
            return None;
        }
        let room = out.len() - offset;
        let len = take(&mut at, 2).map(|b| usize::from(u16::from_be_bytes([b[0], b[1]])))?;
        if len == 0 {
            let run = take(&mut at, 2).map(|b| usize::from(u16::from_be_bytes([b[0], b[1]])))?;
            let byte = take(&mut at, 1)?[0];
            out[offset..offset + run.min(room)].fill(byte);
        } else {
            let bytes = take(&mut at, len)?;
            let n = len.min(room);
            out[offset..offset + n].copy_from_slice(&bytes[..n]);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn records_runs_and_ends() {
        let data = b"0123456789".to_vec();
        let ips = [&b"PATCH"[..], &[0, 0, 2, 0, 3], b"abc", &[0, 0, 7, 0, 0, 0, 9, b'z'], b"EOF"].concat();
        assert_eq!(apply(&data, &ips).unwrap(), b"01abc56zzz");
        let ips32 = [&b"IPS32"[..], &[0, 0, 0, 9, 0, 4], b"WXYZ", b"EEOF"].concat();
        assert_eq!(apply(&data, &ips32).unwrap(), b"012345678W", "cut at the end, never grown");
        // (an offset at the end writes nothing; past it refuses)
        assert_eq!(apply(&data, &[&b"PATCH"[..], &[0, 0, 10, 0, 1], b"q", b"EOF"].concat()).unwrap(), data);
        assert_eq!(apply(&data, &[&b"PATCH"[..], &[0, 0, 11, 0, 1], b"q", b"EOF"].concat()), None);
    }

    #[test]
    fn refused_as_the_emulators_refuse() {
        let data = b"0123456789";
        assert_eq!(apply(data, b"PATCH"), None, "no end marker");
        assert_eq!(apply(data, b"NOPE!EOF"), None);
        assert_eq!(apply(b"", b"PATCHEOF"), None, "an empty file");
        assert_eq!(apply(data, &[&b"PATCH"[..], &[0, 0, 1, 0, 5], b"ab"].concat()), None, "cut short");
        assert_eq!(apply(data, b"IPS32EOF"), None, "IPS32 ends with EEOF");
        // (every cut of a good patch, and random bytes: no panic)
        let ips = [&b"IPS32"[..], &[0, 0, 0, 1, 0, 0, 0xff, 0xff, b'r', 0, 0, 0, 2, 0, 2], b"xy", b"EEOF"].concat();
        assert_eq!(apply(data, &ips).unwrap(), b"0rxyrrrrrr", "records in order, the run cut at the end");
        for n in 0..ips.len() {
            assert_eq!(apply(data, &ips[..n]), None);
        }
        let mut x = 1u32;
        for _ in 0..2000 {
            let mut p = b"PATCH".to_vec();
            for _ in 0..(x % 40) {
                x = x.wrapping_mul(1_103_515_245).wrapping_add(12345);
                p.push((x >> 16) as u8);
            }
            let _ = apply(data, &p);
        }
    }
}
