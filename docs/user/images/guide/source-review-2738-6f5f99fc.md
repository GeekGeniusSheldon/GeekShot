# Graphics guide image: #2738 rebased onto #2183 on main 6f5f99fc

Retain `settings-graphics.png` after rebasing #2738 (the menu's NVIDIA Streamline wording) onto #2183's 6fb8a8db7, itself
on `main` 6f5f99fc. The PNG, its dimensions and SHA-256, its caption, capture date, version, `captured_source` and
capture conditions are unchanged; no new capture was made.

`main` brought #2794 (the game's language kept with the player's settings) and #2772 (simulated turf around Link). Of
the capture's inputs this branch changes, #2794 changes two: `gpu/vk/menu_i18n.h` (the Menu language row's Auto help,
which no longer names language.txt, in every translation) and `gpu/vk/vk_menu.cpp` (the Game language row's choice
saved as `game_language=` in the settings and read back at the start); #2772 changes `vk_menu.cpp` too (the Simulated
turf page's workgroup box, drawn only on that tab, and its settings' start and flush). The Menu language row's help is
not the one pictured (Quality preset's is), the Game language row is on the Gameplay tab and the workgroup box on the
Simulated turf tab, so nothing pictured changes, as `main`'s own notes for #2794 say. #2183's records for the same
rebase are in [source-review-2183-6f5f99fc.md](source-review-2183-6f5f99fc.md). #2738's own changes to these files (the
texts' translations, the restart name, the FPS counter comment) are reviewed in
[source-review-menu-streamline-wording.md](source-review-menu-streamline-wording.md); the rebase adds no change of its
own to them (their added and removed lines over #2183 are the same before and after it).

The inputs recorded:

| Source | Why |
|---|---|
| `gpu/vk/menu_i18n.h` | both sides: #2738's texts' translations; `main`: #2794's Menu language Auto help translations |
| `gpu/vk/vk_menu.cpp` | both sides: #2738's restart name and FPS counter comment; `main`: #2794's `game_language=` save and start, #2772's workgroup box and settings |

The files only one side changed keep that side's recorded fingerprint. The review revision in `manifest.json`
(`sha256:c7d039e9...`) is the SHA-256 of the sorted `<path> <sha256>` lines (UTF-8, final newline), for all 147 entries
in `reviewed_source.files`.

`scripts/check_guide_screenshots.py --review-sources` reports seven `REVIEW REQUIRED` inputs for this image after the
rebase (`game/game.h`, `gpu/vk/menu/sim_turf.cpp`, `gpu/vk/menu/sim_turf.h`, `gpu/vk/menu/sim_turf_settings.h`, now
absent, `gpu/vk/vk_api.h`, `gpu/vk/vk_draw.h`, `gpu/vk/vk_internal.h`), changed by #2772 alone; `main` 6f5f99fc reports
the same seven among its eight, and #2183 the same seven. They are `main`'s to record, so this rebase leaves their
fingerprints as `main` has them.
