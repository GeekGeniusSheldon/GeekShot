//! Distance choices keep their original indices. Auto resolves at use.
use std::sync::atomic::{AtomicUsize, Ordering};
/// Saved choice of distance tier.
pub const PRESET: &str = "view_distance_preset";
/// Distance keys with the index of Auto in each choice.
pub const ROWS: [(&str, i64); 5] = [
    ("lod_distance", 6),
    ("foliage_distance", 5),
    ("ground_detail_distance", 0),
    ("grass_distance", 4),
    ("shadow_distance", 0),
];
// Model, foliage, ground decorations, decorative grass and sun shadows.
const TABLE: [[i64; 5]; 6] =
    [[0, 1, 1, 0, 1], [2, 2, 1, 0, 2], [3, 3, 3, 1, 2], [4, 4, 5, 1, 3], [5, 4, 7, 2, 4], [5, 4, 7, 3, 4]];
static ACTIVE: AtomicUsize = AtomicUsize::new(1);
#[must_use]
/// Resolve the page preset against the overall quality and retained tier.
pub fn tier(get: impl Fn(&str) -> Option<i64>) -> usize {
    match get(PRESET).unwrap_or(0) {
        p @ 1..=6 => usize::try_from(p - 1).unwrap_or(1),
        _ => match get("quality_preset").unwrap_or(0) {
            1 => 0,
            2 | 3 => 1,
            4 => 2,
            5 => 4,
            _ => match get("memory_budget") {
                Some(1) => 0,
                Some(4) => 2,
                Some(5) => 4,
                _ => 1,
            },
        },
    }
}
/// Publish with the game snapshot. Native mods sample the tier on the main thread.
pub fn publish(get: impl Fn(&str) -> Option<i64>) {
    // One word lets sibling mods notice a page reset even if it leaves the tier unchanged.
    // Low three bits are the tier, followed by a bit per manual override.
    let mut state = tier(&get);
    for (i, &(key, auto)) in ROWS.iter().enumerate() {
        if get(key).is_some_and(|v| v != auto) {
            state |= 1 << (i + 3);
        }
    }
    ACTIVE.store(state, Ordering::Release);
}
/// A page reset can change several mods' choices without a direct edit to their rows.
#[must_use]
pub fn revision() -> usize {
    ACTIVE.load(Ordering::Acquire)
}
#[must_use]
/// The published tier for the native mods.
pub fn current() -> usize {
    revision() & 7
}
#[must_use]
/// Resolve one row against its tier, leaving manual choices alone.
pub fn resolve(row: usize, choice: i64, t: usize) -> i64 {
    if choice == ROWS[row].1 { TABLE[t][row] } else { choice }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn all_tiers_keep_overrides() {
        for (i, expected) in TABLE.iter().enumerate() {
            let t = tier(|k| (k == PRESET).then_some(i64::try_from(i).unwrap() + 1));
            for (j, (_, auto)) in ROWS.iter().enumerate() {
                assert_eq!(resolve(j, *auto, t), expected[j]);
                assert_eq!(resolve(j, TABLE[1][j], t), TABLE[1][j]);
            }
        }
        assert_eq!(tier(|_| None), 1);
        assert_eq!(tier(|k| (k == "memory_budget").then_some(5)), 4);
    }
}
