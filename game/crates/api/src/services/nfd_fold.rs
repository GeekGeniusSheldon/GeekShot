//! The UI kit's search folding of each character (`folded` in game/modapi/ui/kit.tsx), for the game's own search
//! (`modsHost.find`, [`super::mods_host::folded`]): `nfd_fold.txt` beside this file, which scripts/gen_nfd_fold.mjs
//! makes with the Unicode of the kit's QuickJS-ng, read once.

use std::sync::OnceLock;

/// What `nfd_fold.txt` holds, each list by code point.
struct Tables {
    /// Each character whose NFD differs: its fold (NFD, then U+0300 to U+036F dropped).
    fold: Vec<(u32, String)>,
    /// Each combining mark's rank in canonical order (its combining class's place among the classes).
    ranks: Vec<(u32, u8)>,
}

fn tables() -> &'static Tables {
    static TABLES: OnceLock<Tables> = OnceLock::new();
    TABLES.get_or_init(|| read(include_str!("nfd_fold.txt")))
}

/// The tables of the file's text: tokens a space apart, `cp:fold` (the fold's code points joined by `+`, none for
/// nothing) and `first-last=rank` or `cp=rank`, every number but a rank in hex; `#` starts a comment line.
fn read(text: &str) -> Tables {
    let hex = |s: &str| u32::from_str_radix(s, 16).unwrap_or_else(|_| panic!("nfd_fold.txt: {s:?} is no hex number"));
    let mut t = Tables { fold: Vec::new(), ranks: Vec::new() };
    for token in text.lines().filter(|l| !l.starts_with('#')).flat_map(str::split_whitespace) {
        if let Some((cp, fold)) = token.split_once(':') {
            let fold = fold.split('+').filter(|c| !c.is_empty()).map(|c| char::from_u32(hex(c)).unwrap_or('\u{fffd}'));
            t.fold.push((hex(cp), fold.collect()));
        } else if let Some((cps, rank)) = token.split_once('=') {
            let (first, last) = cps.split_once('-').unwrap_or((cps, cps));
            let rank: u8 = rank.parse().unwrap_or_else(|_| panic!("nfd_fold.txt: {token:?}'s rank"));
            t.ranks.extend((hex(first)..=hex(last)).map(|cp| (cp, rank)));
        } else {
            panic!("nfd_fold.txt: {token:?} is neither a fold nor a rank");
        }
    }
    t
}

/// The fold of the character `cp`, when its NFD differs.
pub(super) fn fold(cp: u32) -> Option<&'static str> {
    let fold = &tables().fold;
    fold.binary_search_by_key(&cp, |e| e.0).ok().map(|i| fold[i].1.as_str())
}

/// The rank of the combining mark `cp` in canonical order; 0 for a character that is none.
pub(super) fn mark_rank(cp: u32) -> u8 {
    let ranks = &tables().ranks;
    ranks.binary_search_by_key(&cp, |e| e.0).map_or(0, |i| ranks[i].1)
}

#[cfg(test)]
mod tests {
    use std::fmt::Write as _;

    use super::*;

    /// The file reads as the Rust table it replaced, entry for entry: both lists written out as that table's lines
    /// were (`    (0xc0, "A"),`, a character that is not printable ASCII, `\` or `"` as `\u{..}`) hash as its lines did.
    #[test]
    fn every_entry_reads_as_the_old_tables() {
        let t = tables();
        assert_eq!((t.fold.len(), t.ranks.len()), (2081, 964));
        assert!(t.fold.windows(2).all(|w| w[0].0 < w[1].0) && t.ranks.windows(2).all(|w| w[0].0 < w[1].0));
        let mut lines = String::new();
        for (cp, fold) in &t.fold {
            let esc: String = fold
                .chars()
                .map(|c| match c {
                    ' '..='~' if c != '\\' && c != '"' => c.to_string(),
                    c => format!("\\u{{{:x}}}", u32::from(c)),
                })
                .collect();
            let _ = writeln!(lines, "    (0x{cp:x}, \"{esc}\"),");
        }
        for (cp, rank) in &t.ranks {
            let _ = writeln!(lines, "    (0x{cp:x}, {rank}),");
        }
        let fnv =
            lines.bytes().fold(0xcbf2_9ce4_8422_2325_u64, |h, b| (h ^ u64::from(b)).wrapping_mul(0x0100_0000_01b3));
        assert_eq!(fnv, 0x0f13_7dbe_c5ad_9d1b);
        assert_eq!((fold(0xc0), fold(0x41), fold(0x1e9b)), (Some("A"), None, Some("\u{17f}")));
        assert_eq!((mark_rank(0x300), mark_rank(0x41), mark_rank(0x1e94a)), (51, 0, 3));
    }
}
