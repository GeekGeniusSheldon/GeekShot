# Graphics guide image: #2183 rebased onto main 9a23e32e

Retain `settings-graphics.png` after rebasing #2183 (the Debug tab's Game queue priority row) onto `main` 9a23e32e. The
PNG, its dimensions and SHA-256, its caption, capture date, version, `captured_source` and capture conditions are
unchanged; no new capture was made.

Of the inputs #2183 changes, `main` changed one since a845154d: `gpu/vk/vk_menu.cpp`, where #2637 (a 7680x2160 output
kept instead of scaled to 6256x1760) rewrites `output_field_apply`'s message for a custom output size the game cannot
draw (at most 7680x2160's pixels instead of 5120x2880's). That message is returned only when Enter is pressed on the
Custom output size field with a size the game refuses, while the field is edited; the fixture edits no field, so the
pictured Graphics tab does not show it. #2183's own changes to this file are reviewed in the earlier records (see
[source-review-2183-a845154d.md](source-review-2183-a845154d.md) and the reviews it lists); the rebase adds no change of
its own to them (the file's added and removed lines over `main` are the same before and after it).

The input recorded at the rebase:

| Source | Why |
|---|---|
| `gpu/vk/vk_menu.cpp` | both sides: #2183's Game queue priority row and Frame generation's restart; `main`: #2637's custom output size message |

The files only one side changed keep that side's recorded fingerprint. The review revision in `manifest.json`
(`sha256:8262b4de...`) is, as in #2183's reviews, the SHA-256 of the sorted `<path> <sha256>` lines (UTF-8, final
newline), for all 146 entries in `reviewed_source.files`.

`scripts/check_guide_screenshots.py --review-sources` still reports ten `REVIEW REQUIRED` inputs for this image: the seven
listed in source-review-2183-a845154d.md, and `gpu/vk/display_modes.h`, `gpu/vk/menu/output.cpp` and
`host/hos_wide_size.h`, which #2637 changed and #2183 does not. `main` 9a23e32e reports all ten among its fifteen, for
changes `main` made without a review of this image; #2637 changes the Output resolution row's list, so whether the image
still matches is left to `main`'s owners.
