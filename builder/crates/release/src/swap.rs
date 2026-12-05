//! A file Windows holds a moment tried again (an antivirus scanning a program just written: the Longshot Launcher's
//! Core/SelfUpdate.cs WhileHeld, ported), and a Windows program made a windowed one. The swap of a running builder
//! went with `longshot-builder self-update`.

use std::time::Duration;

/// The waits between tries while Windows holds a file just written (an antivirus scanning it): about 10 s in all.
pub const HELD_WAITS_MS: [u64; 8] = [100, 250, 500, 1000, 2000, 2000, 2000, 2000];

/// A Windows failure of a file another process has open: a sharing or lock violation, or the access denied a rename
/// answers for a file an antivirus holds.
#[must_use]
pub fn is_held(e: &std::io::Error) -> bool {
    cfg!(windows) && matches!(e.raw_os_error(), Some(5 | 32 | 33))
}

/// `action` tried again while the file is held ([`is_held`]), waiting a little longer each time; any other failure,
/// or one held longer, returned.
pub fn while_held(mut action: impl FnMut() -> std::io::Result<()>, wait: &dyn Fn(Duration)) -> std::io::Result<()> {
    for ms in HELD_WAITS_MS {
        match action() {
            Err(e) if is_held(&e) => wait(Duration::from_millis(ms)),
            r => return r,
        }
    }
    action()
}

/// A Windows program's PE subsystem set to `to` (2: windowed, 3: console): the one before. That one field changes:
/// the image carries no signature, and Windows checks no checksum of a program.
pub fn set_subsystem(exe: &mut [u8], to: u16) -> Result<u16, String> {
    let u16_at = |b: &[u8], i: usize| b.get(i..i + 2).map(|s| u16::from_le_bytes([s[0], s[1]]));
    let pe = exe.get(0x3c..0x40).map(|s| u32::from_le_bytes([s[0], s[1], s[2], s[3]]) as usize);
    let pe = pe.filter(|&pe| exe.starts_with(b"MZ") && exe.get(pe..pe + 4) == Some(b"PE\0\0".as_slice()));
    let Some(pe) = pe else { return Err("the Windows program is not a PE image".into()) };
    // (the optional header after the 24 bytes of signature and file header; its subsystem at 68, PE32 or PE32+)
    let (optional, subsystem) = (pe + 24, pe + 24 + 68);
    if !matches!(u16_at(exe, optional), Some(0x10b | 0x20b)) {
        return Err("the Windows program has no optional header".into());
    }
    match u16_at(exe, subsystem) {
        Some(was @ (2 | 3)) => {
            exe[subsystem..subsystem + 2].copy_from_slice(&to.to_le_bytes());
            Ok(was)
        }
        other => Err(format!("the Windows program's subsystem is {other:?}, not a console's or a window's")),
    }
}

/// The Windows program `exe` made a windowed one: its PE subsystem 2 (Windows GUI), not 3 (console). Started by
/// RecompLauncher, a shortcut or Steam it then opens no console window, and what it starts shares a hidden one
/// (build-core's `hidden_console`); its output still reaches whoever reads its stdout (RecompLauncher's prepare).
pub fn windowed(mut exe: Vec<u8>) -> Result<Vec<u8>, String> {
    set_subsystem(&mut exe, 2)?;
    Ok(exe)
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    pub fn fake_pe(subsystem: u16) -> Vec<u8> {
        let mut v = vec![0u8; 0x200];
        v[..2].copy_from_slice(b"MZ");
        v[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
        v[0x80..0x84].copy_from_slice(b"PE\0\0");
        v[0x80 + 24..0x80 + 26].copy_from_slice(&0x20bu16.to_le_bytes());
        v[0x80 + 24 + 68..0x80 + 24 + 70].copy_from_slice(&subsystem.to_le_bytes());
        v
    }

    #[test]
    fn the_windows_program_is_made_a_windowed_one() {
        assert_eq!(windowed(fake_pe(3)).unwrap(), fake_pe(2));
        assert_eq!(windowed(fake_pe(2)).unwrap(), fake_pe(2));
        assert!(windowed(fake_pe(1)).is_err(), "a driver's");
        assert!(windowed(b"the program".to_vec()).is_err());
        let mut no_header = fake_pe(3);
        no_header[0x98] = 0;
        assert!(windowed(no_header).is_err());
    }

    #[test]
    fn the_subsystem_is_flipped_and_nothing_else() {
        let mut pe = fake_pe(3);
        let before = pe.clone();
        assert_eq!(set_subsystem(&mut pe, 2), Ok(3));
        assert_eq!(pe.iter().zip(&before).filter(|(a, b)| a != b).count(), 1);
        assert_eq!(set_subsystem(&mut pe, 3), Ok(2));
        assert_eq!(pe, before);
        assert!(set_subsystem(&mut b"ELF".to_vec(), 2).is_err());
    }

    #[test]
    fn a_held_file_is_tried_again_then_given_up() {
        let tries = std::cell::Cell::new(0);
        let r = while_held(
            || {
                tries.set(tries.get() + 1);
                Err(std::io::Error::other("not held"))
            },
            &|_| {},
        );
        assert!(r.is_err());
        assert_eq!(tries.get(), 1, "a failure that is not a held file is not tried again");
    }
}
