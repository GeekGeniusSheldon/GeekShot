# Graphics guide image: Frame generation's Auto by NVIDIA DLSS FG rebased onto #2738

Retain `settings-graphics.png` after rebasing Frame generation's Auto by NVIDIA DLSS FG onto #2738's head 864593a6 (the
menu's NVIDIA Streamline wording, on #2183's d23091e6 and `main` 01d6878b). The PNG, its dimensions and SHA-256, its
caption, capture date, version, `captured_source` and capture conditions are unchanged; no new capture was made.

This change's own inputs are reviewed in [source-review-auto-dlss.md](source-review-auto-dlss.md); the rebase adds no
change of its own to them (their added and removed lines over the base are the same before and after it). What the
rebase changes is the base's record: #2738's review records `gpu/vk/menu_i18n.h`, which the earlier base left
unrecorded, so this change's edits to it are recorded here.

The inputs recorded:

| Source | Why |
|---|---|
| `gpu/vk/menu_i18n.h` | both sides: #2738's translations of the Streamline lines; this change: the translations of Auto's four new texts (`Auto (DLSS FG)`, Auto's line at DLSS FG, and the Frame generation by row's two reasons for Auto) in every language, and the one they replace dropped. Each is on Frame generation's value and lines or the Frame generation by row, hidden in the capture, which has Frame generation Off |

The other inputs this change touches (`gpu/vk/menu/framegen.cpp`, `gpu/vk/framegen_rows.h`, `gpu/vk/vk_framegen.h`,
`gpu/vk/vk_menu.h`, the fixture's `scripts/screenshots/menu.cpp`) keep the fingerprints recorded at the rebase, each the
file at this head. The review revision in `manifest.json` (`sha256:025c9d53...`) is, as in #2183's reviews, the SHA-256
of the sorted `<path> <sha256>` lines (UTF-8, final newline), for all 147 entries in `reviewed_source.files`.

`scripts/check_guide_screenshots.py --review-sources` reports one `REVIEW REQUIRED` input for this image after the
rebase, `game/oot_cheat_items.h`, and `main` 01d6878b and #2738's 864593a6 report the same one. It is `main`'s to
record, so this rebase leaves its fingerprint as the base has it.
