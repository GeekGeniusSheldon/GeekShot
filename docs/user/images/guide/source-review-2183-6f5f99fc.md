# Graphics guide image: #2183 rebased onto main 6f5f99fc

Retain `settings-graphics.png` after rebasing #2183 (the Debug tab's Game queue priority row) onto `main` 6f5f99fc. The
PNG, its dimensions and SHA-256, its caption, capture date, version, `captured_source` and capture conditions are
unchanged; no new capture was made.

`main` brought #2794 (the game's language kept with the player's settings) and #2772 (simulated turf around Link) in
the two inputs both sides changed. #2794 makes `gpu/vk/vk_menu.cpp` save the Game language row's choice as
`game_language=` in the settings file, read it back at the start and log when it cannot be saved, and rewords the
`game_lang` and `menu_lang` comments in `gpu/vk/vk_menu.h`; no row's label, value or help changes in these two files,
and the Game language row is on the Gameplay tab. #2772 adds the Simulated turf
page's workgroup box to `vk_menu.cpp` (drawn only on that tab) and moves its settings' start and flush out of the menu's
save, start and tick; nothing on the pictured Graphics page changes. #2183's own changes to these files (the Game queue
priority row, frame generation's restart) are reviewed in the earlier records (see
[source-review-2183-f14a5664.md](source-review-2183-f14a5664.md) and those it lists); the rebase adds no change of its
own to them (their added and removed lines over `main` are the same before and after it).

The inputs recorded:

| Source | Why |
|---|---|
| `gpu/vk/vk_menu.cpp` | both sides: #2183's Game queue priority row and frame generation's restart; `main`: #2794's `game_language=` save and start, #2772's workgroup box and settings |
| `gpu/vk/vk_menu.h` | both sides: #2183's Game queue priority row; `main`: #2794's `game_lang` and `menu_lang` comments |

The files only one side changed keep that side's recorded fingerprint. The review revision in `manifest.json`
(`sha256:a72d9f27...`) is, as in #2183's reviews, the SHA-256 of the sorted `<path> <sha256>` lines (UTF-8, final
newline), for all 147 entries in `reviewed_source.files`.

`scripts/check_guide_screenshots.py --review-sources` reports seven `REVIEW REQUIRED` inputs for this image after the
rebase (`game/game.h`, `gpu/vk/menu/sim_turf.cpp`, `gpu/vk/menu/sim_turf.h`, `gpu/vk/menu/sim_turf_settings.h`, now
absent, `gpu/vk/vk_api.h`, `gpu/vk/vk_draw.h`, `gpu/vk/vk_internal.h`), changed by #2772 alone; `main` 6f5f99fc reports
the same seven and `gpu/vk/vk_menu.cpp`. They are `main`'s to record, so this rebase leaves their fingerprints as `main`
has them.
