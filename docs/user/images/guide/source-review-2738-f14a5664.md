# Graphics guide image: #2738 rebased onto #2183 on main f14a5664

Retain `settings-graphics.png` after rebasing #2738 (the menu's NVIDIA Streamline wording) onto #2183's 238ffbcec, itself
on `main` f14a5664. The PNG, its dimensions and SHA-256, its caption, capture date, version, `captured_source` and
capture conditions are unchanged; no new capture was made.

`main` brought #1585 (the 45 FPS game frame rate cap) and #152 (the Keyboard row's Auto/On/Off policy). Of the
capture's inputs this branch changes, #1585 changes three: `gpu/vk/menu/framegen.cpp` (the 45 value of Game frame rate
cap and its help), `gpu/vk/menu_i18n.h` (that help's and Game speed's translations) and `gpu/vk/vk_menu.cpp` (the cap's
stepping in rising frame rate order); #152 changes `vk_menu.cpp` too (the keyboard policy in the menu's key handling).
The pictured Game frame rate cap still shows its default, 60, its help is not the one pictured (Quality preset's is),
and #152's row is on the Controls tab, so nothing pictured changes. #2183's records for the same rebase are in
[source-review-2183-f14a5664.md](source-review-2183-f14a5664.md). #2738's own changes to these files (the Frame
generation by row's DLSS FG (Streamline), its lines, help and restart name, NVIDIA Reflex's lines under Streamline, the
FPS counter's name) are reviewed in [source-review-menu-streamline-wording.md](source-review-menu-streamline-wording.md);
the rebase adds no change of its own to them (their added and removed lines over #2183 are the same before and after
it).

The inputs recorded:

| Source | Why |
|---|---|
| `gpu/vk/menu/framegen.cpp` | both sides: #2738's Streamline rows, lines and FPS counter name; `main`: #1585's 45 FPS cap value |
| `gpu/vk/menu_i18n.h` | both sides: #2738's texts' translations; `main`: #1585's cap and Game speed help translations |
| `gpu/vk/vk_menu.cpp` | both sides: #2738's restart name and FPS counter comment; `main`: #1585's cap stepping, #152's keyboard policy |

The files only one side changed keep that side's recorded fingerprint. The review revision in `manifest.json`
(`sha256:541bf65a...`) is the SHA-256 of the sorted `<path> <sha256>` lines (UTF-8, final newline), for all 147 entries
in `reviewed_source.files`.

`scripts/check_guide_screenshots.py --review-sources` reports four `REVIEW REQUIRED` inputs for this image after the
rebase (`gpu/vk/fps_stats.h`, `gpu/vk/menu/controller.cpp`, `gpu/vk/menu/gameplay.cpp`, `gpu/vk/vk_api.h`), changed by
#1585 or #152 alone; `main` f14a5664 reports the same four among its eight, and #2183 the same four and
`gpu/vk/menu_i18n.h`, which this branch changes too. They are `main`'s to record, so this rebase leaves their
fingerprints as `main` has them.
