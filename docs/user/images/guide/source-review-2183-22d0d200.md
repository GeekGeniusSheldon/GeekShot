# Graphics guide image: #2183 rebased onto main 22d0d200, and Frame generation under NVIDIA Streamline

Retain `settings-graphics.png` after rebasing #2183 (the Debug tab's Game queue priority row) onto `main` 22d0d200, and
after its change for NVIDIA Streamline. The PNG, its dimensions and SHA-256, its caption, capture date, version,
`captured_source` and capture conditions are unchanged; no new capture was made.

`main` brought #2182 (the present probe and `RX_VK_QUEUE_PRIORITY`, squashed: its commits were below #2183's, so
`gpu/vk/device_policy.h`'s lines are the ones #2183 already had), #2456 (DLSS Frame Generation through NVIDIA Streamline:
the Frame generation by row's restart and lines in `gpu/vk/menu/framegen.cpp`, the Upscaler row waiting for the restart
under Streamline in `gpu/vk/vk_menu.cpp`, `menu_restart.h`'s `kMax` raised to 24, `framegen_now`'s note in
`gpu/vk/vk_framegen.h`, and the fixture's stand-ins for Streamline in `scripts/screenshots/menu.cpp`) and #2414 (10-bit
frame generation in Native HDR: `present_image`'s format in `gpu/vk/vk_framegen.h`). #2456's own reviews of this image
([source-review-e98ac5f2.md](source-review-e98ac5f2.md), [source-review-a852f1bc.md](source-review-a852f1bc.md)) retain
it: the capture has Frame generation Off, so the Frame generation by row is not pictured, and without Streamline the
Upscaler row draws as before. #2183's own changes to these files are reviewed in the earlier records (see
[source-review-2183-9a23e32e.md](source-review-2183-9a23e32e.md) and those it lists); the rebase adds no change of its own
to them (their added and removed lines over `main` are the same before and after it), apart from `menu_restart.h`'s
comment, which now counts 19 rows that take a restart (`tests/test_menu_restart_slots.py` counts them), `kMax` staying
`main`'s 24.

#2183's change for Streamline, after the rebase: while Streamline makes DLSS FG's frames, Frame generation's row holds
nothing and asks for no restart for the replay's queue. In `gpu/vk/menu/framegen.cpp` the row's `restart_value` is
`framegen_row_restart`: `vk_framegen.cpp`'s `framegen_restart_now` in the game's build, and `framegen_restart_value`, as
before, in the layout-only build the capture's fixture compiles. `gpu/vk/vk_framegen.h` declares `framegen_restart_now`
and says when the hold does not apply. The row's label, values, help and line are unchanged, and nothing of it is drawn
differently with Frame generation Off.

The inputs recorded:

| Source | Why |
|---|---|
| `gpu/vk/device_policy.h` | both sides: #2183's Game queue priority row; `main`: #2182's squash, the same lines |
| `gpu/vk/menu/framegen.cpp` | both sides: #2183's Frame generation restart, and its `framegen_row_restart` for Streamline; `main`: #2456's Frame generation by row |
| `gpu/vk/menu_restart.h` | both sides: #2183's rows that take a restart; `main`: #2456's `kMax` 24 |
| `gpu/vk/vk_framegen.h` | both sides: #2183's hold, and `framegen_restart_now` for Streamline; `main`: #2456's note, #2414's format |
| `gpu/vk/vk_menu.cpp` | both sides: #2183's Game queue priority row and Frame generation's restart; `main`: #2456's Upscaler row under Streamline |
| `scripts/screenshots/menu.cpp` (fixture) | both sides: #2183's stand-in for `framegen_running`; `main`: #2456's stand-ins for Streamline |

`gpu/vk/vk_menu.h` keeps the fingerprint recorded at the earlier rebases (`main` has not changed it since 9a23e32e). The
files only one side changed keep that side's recorded fingerprint. The review revision in `manifest.json` (`sha256:5aa5a88a...`) is, as in
#2183's reviews, the SHA-256 of the sorted `<path> <sha256>` lines (UTF-8, final newline), for all 146 entries in
`reviewed_source.files`.

`scripts/check_guide_screenshots.py --review-sources` still reports twelve `REVIEW REQUIRED` inputs for this image, all
among the fourteen `main` 22d0d200 reports, for changes `main` made without a review of this image: `game/game.h`,
`gpu/render/rx_nvn.h`, `gpu/vk/display_modes.h`, `gpu/vk/menu/controller.cpp`, `gpu/vk/menu/output.cpp`,
`gpu/vk/menu_i18n.h`, `gpu/vk/vk_api.h`, `gpu/vk/vk_dlss.h`, `gpu/vk/vk_menu_i18n.cpp`, `gpu/vk/vk_paths.h`,
`gpu/vk/vk_texture.h` and `host/hos_wide_size.h`. #2183 changes none of them; whether the image still matches is left to
`main`'s owners.
