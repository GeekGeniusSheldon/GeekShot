//! A mod's listing in its manifest: its `icon`, its `images` (the first one its cover) and its `longDescription`, each a
//! file inside the mod (docs/modding/manifest.md#the-mods-listing). The manifest names them ([`super::read`] checks the
//! paths and the count); the files themselves are judged here, by `mod check` against the files a package ships, and by
//! the builder when it hands a picture to the launcher. One place for the limits, the builder's index media
//! (`modtool::media`) included.

/// The most pictures in `images`.
pub const IMAGES_MAX: usize = 8;
/// The most bytes a picture (`icon`, one of `images`) may have.
pub const IMAGE_BYTES_MAX: u64 = 4 << 20;
/// The fewest pixels on a picture's side.
pub const IMAGE_SIDE_MIN: u32 = 16;
/// The most pixels on a picture's side.
pub const IMAGE_SIDE_MAX: u32 = 4096;
/// The most bytes `longDescription`'s Markdown may have.
pub const LONG_DESCRIPTION_MAX: u64 = 64 << 10;

/// What kind of image the bytes are (`"png"` or `"jpg"`) and its width and height, read from its header (PNG's IHDR,
/// JPEG's first frame header, SOF0 to SOF15 but DHT, JPG and DAC); `None` for another kind or a header cut short: a PNG's
/// whole IHDR chunk (its CRC included) and a JPEG's whole frame header, of the length it gives, must be there.
#[must_use]
pub fn image_size(b: &[u8]) -> Option<(&'static str, u32, u32)> {
    if b.starts_with(b"\x89PNG\r\n\x1a\n") && b.get(8..16) == Some(b"\0\0\0\x0dIHDR") {
        // (8 bytes of signature, then the chunk: length, type, 13 bytes of data, CRC)
        if b.len() < 33 {
            return None;
        }
        let w = u32::from_be_bytes(b.get(16..20)?.try_into().ok()?);
        let h = u32::from_be_bytes(b.get(20..24)?.try_into().ok()?);
        return Some(("png", w, h));
    }
    if b.starts_with(&[0xFF, 0xD8]) {
        let mut i = 2usize;
        while i.checked_add(4)? <= b.len() {
            if b[i] != 0xFF {
                return None;
            }
            let marker = b[i + 1];
            if marker == 0xFF {
                i += 1;
                continue;
            }
            let len = usize::from(u16::from_be_bytes([b[i + 2], b[i + 3]]));
            if (0xC0..=0xCF).contains(&marker) && !matches!(marker, 0xC4 | 0xC8 | 0xCC) {
                // (the length, precision, height, width, the count of components, then 3 bytes for each: all there)
                let n = usize::from(*b.get(i + 9)?);
                if n == 0 || len != 8 + 3 * n || i.checked_add(2)?.checked_add(len)? > b.len() {
                    return None;
                }
                let h = u16::from_be_bytes([*b.get(i + 5)?, *b.get(i + 6)?]);
                let w = u16::from_be_bytes([*b.get(i + 7)?, *b.get(i + 8)?]);
                return Some(("jpg", u32::from(w), u32::from(h)));
            }
            i = i.checked_add(2)?.checked_add(len)?;
        }
    }
    None
}

/// Whether a picture's bytes may be one of the listing's: a PNG or a JPEG of at most [`IMAGE_BYTES_MAX`] bytes, each
/// side [`IMAGE_SIDE_MIN`] to [`IMAGE_SIDE_MAX`] pixels; the kind and size, or why not.
pub fn check_picture(b: &[u8]) -> Result<(&'static str, u32, u32), String> {
    if b.len() as u64 > IMAGE_BYTES_MAX {
        return Err(format!("{} bytes, more than {IMAGE_BYTES_MAX} (4 MiB)", b.len()));
    }
    let Some((kind, w, h)) = image_size(b) else {
        return Err("not a PNG or a JPEG (or its header is cut short)".into());
    };
    let side = IMAGE_SIDE_MIN..=IMAGE_SIDE_MAX;
    if !side.contains(&w) || !side.contains(&h) {
        return Err(format!("{w}x{h} pixels: each side must be {IMAGE_SIDE_MIN} to {IMAGE_SIDE_MAX}"));
    }
    Ok((kind, w, h))
}

/// Whether `longDescription`'s bytes may be: UTF-8 of at most [`LONG_DESCRIPTION_MAX`] bytes; why not.
pub fn check_long_description(b: &[u8]) -> Result<(), String> {
    if b.len() as u64 > LONG_DESCRIPTION_MAX {
        return Err(format!("{} bytes, more than {LONG_DESCRIPTION_MAX} (64 KiB)", b.len()));
    }
    std::str::from_utf8(b).map(|_| ()).map_err(|e| format!("not UTF-8 ({e})"))
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// A PNG's first bytes, of this size (enough for [`image_size`]).
    pub(crate) fn png(w: u32, h: u32) -> Vec<u8> {
        let mut b = b"\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR".to_vec();
        b.extend_from_slice(&w.to_be_bytes());
        b.extend_from_slice(&h.to_be_bytes());
        b.extend_from_slice(&[8, 6, 0, 0, 0]);
        b.extend_from_slice(&[0, 0, 0, 0]); // (the CRC, not checked)
        b
    }

    /// A JPEG's first bytes (an APP0, then a whole SOF0 of this size, one component).
    pub(crate) fn jpeg(w: u16, h: u16) -> Vec<u8> {
        let mut b = vec![0xFF, 0xD8, 0xFF, 0xE0, 0, 4, 0, 0, 0xFF, 0xC0, 0, 11, 8];
        b.extend_from_slice(&h.to_be_bytes());
        b.extend_from_slice(&w.to_be_bytes());
        b.extend_from_slice(&[1, 1, 0x11, 0]);
        b
    }

    #[test]
    fn headers_read() {
        assert_eq!(image_size(&png(64, 32)), Some(("png", 64, 32)));
        assert_eq!(image_size(&jpeg(40, 20)), Some(("jpg", 40, 20)));
        // (fill bytes before a marker, and a SOF2)
        let mut j = jpeg(1920, 1080);
        j[9] = 0xC2;
        j.insert(8, 0xFF);
        assert_eq!(image_size(&j), Some(("jpg", 1920, 1080)));
        assert_eq!(image_size(b"GIF89a"), None);
        assert_eq!(image_size(&[0xFF, 0xD8, 0xFF, 0xE0, 0xFF, 0xFF]), None);
    }

    #[test]
    fn truncated_headers_are_none() {
        let p = png(64, 64);
        let j = jpeg(64, 64);
        for n in 0..p.len() {
            assert_eq!(image_size(&p[..n]), None, "png cut at {n}");
        }
        for n in 0..j.len() {
            assert_eq!(image_size(&j[..n]), None, "jpeg cut at {n}");
        }
        // (a length that runs past the end)
        assert_eq!(image_size(&[0xFF, 0xD8, 0xFF, 0xE0, 0xFF, 0xFF, 0, 0]), None);
        // (a frame header whose length is not its components')
        let mut j = jpeg(64, 64);
        j[11] = 17;
        assert_eq!(image_size(&j), None);
    }

    #[test]
    fn pictures_judged() {
        assert_eq!(check_picture(&png(512, 512)), Ok(("png", 512, 512)));
        assert_eq!(check_picture(&jpeg(1920, 1080)), Ok(("jpg", 1920, 1080)));
        assert!(check_picture(&png(15, 512)).unwrap_err().contains("16 to 4096"));
        assert!(check_picture(&png(4097, 512)).unwrap_err().contains("16 to 4096"));
        assert!(check_picture(b"GIF89a....").unwrap_err().contains("PNG or a JPEG"));
        let mut big = png(64, 64);
        big.resize(usize::try_from(IMAGE_BYTES_MAX).unwrap() + 1, 0);
        assert!(check_picture(&big).unwrap_err().contains("4 MiB"));
    }

    #[test]
    fn markdown_judged() {
        assert!(check_long_description("# Hi\n\nÉcrit.".as_bytes()).is_ok());
        assert!(check_long_description(b"\xff\xfe").unwrap_err().contains("UTF-8"));
        let big = vec![b'a'; usize::try_from(LONG_DESCRIPTION_MAX).unwrap() + 1];
        assert!(check_long_description(&big).unwrap_err().contains("64 KiB"));
    }
}
