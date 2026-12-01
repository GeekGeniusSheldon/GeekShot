# Graphics guide image: Frame generation's Auto by NVIDIA DLSS FG rebased onto main 450e63b8

Retain `settings-graphics.png` after rebasing Frame generation's Auto by NVIDIA DLSS FG onto `main` 450e63b8, where
#2738 (and #2183 with it) is merged, with the answer to BeanBot's review (L1 and L2). The PNG, its dimensions and
SHA-256, its caption, capture date, version, `captured_source` and capture conditions are unchanged; no new capture was
made.

The rebase's conflicts were this guide's record and the Settings table of `docs/user/graphics-and-controls.md` (`main`'s
45 fps cap is kept in the Game frame rate cap row). The inputs recorded here are the three this change edits after the
earlier reviews:

| Source | Why |
|---|---|
| `gpu/vk/vk_menu.cpp` | L1: the frame rate cap in effect is published in an atomic under `menu_mu` (`publish_fps_cap`, at `menu_init`, every `menu_tick` and the control bridge's setting) and `menu_fps_cap` reads it. No text, row, value or layout of the page changes; the rest of the file is `main`'s |
| `gpu/vk/vk_menu.h` | L1: the comment of `menu_fps_cap`, saying where its value comes from. Nothing drawn; the fingerprint recorded before was already `main`'s file with this change's declaration |
| `gpu/vk/vk_framegen.h` | L2: the declaration of `framegen_auto_dlss_keeps` and its comment. Nothing drawn |

The other inputs this change touches keep the fingerprints recorded at the earlier reviews
([source-review-auto-dlss.md](source-review-auto-dlss.md),
[source-review-auto-dlss-864593a6.md](source-review-auto-dlss-864593a6.md)). The review revision in `manifest.json`
(`sha256:4d246351...`) is, as before, the SHA-256 of the sorted `<path> <sha256>` lines (UTF-8, final newline), for all
147 entries in `reviewed_source.files`.

`scripts/check_guide_screenshots.py --review-sources` reports one `REVIEW REQUIRED` input for this image after the
rebase, `gpu/vk/vk_dlssg.h`, which this change does not touch; `main` 450e63b8 reports it too, with `gpu/vk/vk_menu.h`
(its own comment of the 45 fps cap, recorded here with this change's). It is `main`'s to record, so this rebase leaves
its fingerprint as it was.

Rebased again onto `main` cb0a2763 (#2821 and #2819), with no conflict and no input of this image changed on both sides.
The check then also reports `gpu/vk/device_policy.h`, which #2821 changes and this change does not; `main` cb0a2763
reports it too, so it is also left as it was.

Rebased again onto `main` 46291934 (#2183 merged, and #2833), where the record's conflicts were resolved from `main`'s
version (#2183's record of `gpu/vk/device_policy.h`, `gpu/vk/vk_dlssg.h`, `gpu/vk/vk_internal.h` and `gpu/vk/vk_menu.h`,
see [source-review-2183-cb0a2763.md](source-review-2183-cb0a2763.md)), with this change's own fingerprints replayed
over it: `gpu/vk/vk_menu.h` stays recorded at this head, `main`'s file with this change's declaration and comment. No
input of this image changed on both sides, and the check reports no `REVIEW REQUIRED` input for it, as on `main`. The
review revision is now `sha256:533531d8...`.
