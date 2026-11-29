# Graphics guide image: #2183 rebased onto main 01d6878b

Retain `settings-graphics.png` after rebasing #2183 (the Debug tab's Game queue priority row) onto `main` 01d6878b. The
PNG, its dimensions and SHA-256, its caption, capture date, version, `captured_source` and capture conditions are
unchanged; no new capture was made.

`main` brought #2786 (Pause in background): `gpu/vk/vk_menu.h` gains the `pause_background` option and the
`pause_background_now` value it publishes, and `gpu/vk/vk_menu.cpp` defines that value, loads it in `menu_init` and
takes the host's `HOS_OPT_BACKGROUND_PAUSED` in `menu_option_set`. Its row is on the Gameplay tab
(`gpu/vk/menu/gameplay.cpp`), and the lines it adds to other rows are on the Audio and Controls tabs (`volume.cpp`,
`controller.cpp`, which `main` recorded itself); none is on the Graphics tab, and it changes no Graphics row's label,
value or help, so nothing pictured changes. #2183's own changes to these files
(the Game queue priority row, frame generation's restart) are reviewed in the earlier records (see
[source-review-2183-e203e04b.md](source-review-2183-e203e04b.md) and those it lists); the rebase adds no change of its
own to them (their added and removed lines over `main` are the same before and after it).

The inputs recorded:

| Source | Why |
|---|---|
| `gpu/vk/vk_menu.cpp` | both sides: #2183's Game queue priority row and frame generation's restart; `main`: #2786's `pause_background_now` |
| `gpu/vk/vk_menu.h` | both sides: #2183's Game queue priority row; `main`: #2786's `pause_background` option |

The files only one side changed keep that side's recorded fingerprint. The review revision in `manifest.json`
(`sha256:22972d46...`) is, as in #2183's reviews, the SHA-256 of the sorted `<path> <sha256>` lines (UTF-8, final
newline), for all 147 entries in `reviewed_source.files`.

`scripts/check_guide_screenshots.py --review-sources` reports one `REVIEW REQUIRED` input for this image after the
rebase, `game/oot_cheat_items.h`, and `main` 01d6878b reports the same one: #2785 (the Debug tab's Empty Bottle row)
changed that file after `main` recorded it. It is `main`'s to record, so this rebase leaves its fingerprint as `main`
has it.
