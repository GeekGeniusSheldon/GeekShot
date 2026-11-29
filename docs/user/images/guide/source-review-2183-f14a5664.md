# Graphics guide image: #2183 rebased onto main f14a5664

Retain `settings-graphics.png` after rebasing #2183 (the Debug tab's Game queue priority row) onto `main` f14a5664. The
PNG, its dimensions and SHA-256, its caption, capture date, version, `captured_source` and capture conditions are
unchanged; no new capture was made.

`main` brought #1585 (the 45 FPS game frame rate cap) and #152 (the Keyboard row's Auto/On/Off policy shared with the
menu's navigation). #1585 adds a 45 value to Game frame rate cap (`tx_fps_cap` and the row's range in
`gpu/vk/menu/framegen.cpp`, the `fps_cap` comment in `gpu/vk/vk_menu.h`) and makes `gpu/vk/vk_menu.cpp` step that row
in rising frame rate order and set it, like Frame generation, to the value asked; the pictured row still shows its
default, 60, and its help is not the one pictured (Quality preset's is), so nothing pictured changes, as `main`'s own
note for #1585 says. #152 adds the `keyboard` option and the `keyboard_policy` value it publishes (`vk_menu.h`,
`vk_menu.cpp`) and the policy's checks in the menu's key handling (`vk_menu.cpp`); its row is on the Controls tab
(`gpu/vk/menu/controller.cpp`), so no Graphics row's label, value or help changes. #2183's own changes to these files
(the Game queue priority row, frame generation's restart) are reviewed in the earlier records (see
[source-review-2183-01d6878b.md](source-review-2183-01d6878b.md) and those it lists); the rebase adds no change of its
own to them (their added and removed lines over `main` are the same before and after it).

The inputs recorded:

| Source | Why |
|---|---|
| `gpu/vk/menu/framegen.cpp` | both sides: #2183's frame generation restart; `main`: #1585's 45 FPS cap value |
| `gpu/vk/vk_menu.cpp` | both sides: #2183's Game queue priority row and frame generation's restart; `main`: #1585's cap stepping, #152's keyboard policy |
| `gpu/vk/vk_menu.h` | both sides: #2183's Game queue priority row; `main`: #1585's `fps_cap` comment, #152's `keyboard` option |

The files only one side changed keep that side's recorded fingerprint. The review revision in `manifest.json`
(`sha256:a1f1b198...`) is, as in #2183's reviews, the SHA-256 of the sorted `<path> <sha256>` lines (UTF-8, final
newline), for all 147 entries in `reviewed_source.files`.

`scripts/check_guide_screenshots.py --review-sources` reports five `REVIEW REQUIRED` inputs for this image after the
rebase (`gpu/vk/fps_stats.h`, `gpu/vk/menu/controller.cpp`, `gpu/vk/menu/gameplay.cpp`, `gpu/vk/menu_i18n.h`,
`gpu/vk/vk_api.h`), changed by #1585 or #152 alone; `main` f14a5664 reports the same five and the three above. They are
`main`'s to record, so this rebase leaves their fingerprints as `main` has them.
