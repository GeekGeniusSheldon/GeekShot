# Graphics guide image: retained at main 018dd2ef

Retain `settings-graphics.png` at `main` 018dd2ef. The PNG, its dimensions and SHA-256, its caption, capture date,
version, `captured_source` and capture conditions are unchanged.

After the last review (`main` a436f642, #2183, [source-review-2183-cb0a2763.md](source-review-2183-cb0a2763.md)), eight
merged changes edited the image's recorded inputs without recording them, so
`scripts/check_guide_screenshots.py --review-sources` reports `REVIEW REQUIRED` for eleven inputs and the fixture on
`main` 018dd2ef.

## The capture helper links again

`scripts/screenshots/capture_menu.py` has not linked on `main` since #2738 (450e63b8). #2738 made the Frame generation
row's restart `framegen_restart_now` in the game build (`gpu/vk/menu/framegen.cpp`), and the fixture never got a
stand-in for it. In the game, `framegen_restart_now` returns `framegen_restart_value` unless NVIDIA Streamline makes the
frames (`vk_framegen.cpp`). The fixture has no Streamline (`dlssg_active` is false), so its new stand-in in
`scripts/screenshots/menu.cpp` returns `framegen_restart_value` too, like the fixture's other hardware stand-ins.

## Rendered comparison

Graphics, Audio and Controls were rendered with the maintained UI-only helper on Ubuntu 24.04 under WSL 2 (clang 18.1.3,
SDL 2.30.0, libpng 1.6.43), from two clean checkouts:

- `28cb22b9`: `main` before #2843, #2897, #2926 and #2899, every recorded input as last reviewed, with the same stand-in
  (a local commit, not published) so it links.
- `833ef79b`: `main` 018dd2ef with the stand-in (this pull request's fixture commit).

| Images | Difference |
|---|---|
| Graphics, Audio and Controls, `28cb22b9` against `833ef79b` | The version text's box alone (x 1138-1259, y 20-30) |
| Published Graphics image against `28cb22b9`'s render | The version text's box alone (x 1094-1259, y 20-30) |

The pictured rows, labels and values, the Quality preset help, the tab strip, the scroll bar and the footer are
unchanged, so the published image is kept and no new capture replaces it.

## What each change does

| Source | Change | On the pictured page |
|---|---|---|
| `gpu/vk/menu/framegen.cpp`, `gpu/vk/menu_i18n.h`, `gpu/vk/menu_restart.h`, `gpu/vk/vk_dlss.h`, `gpu/vk/vk_dlssg.h`, `gpu/vk/vk_menu.h`, `scripts/screenshots/menu.cpp`, new input `gpu/vk/dlssg_rules.h` | #2926 (cdd25a56): the DLSS FG through row (Streamline or NGX), its texts in 13 languages, its restart, and the fixture's stand-ins for it | Hidden: the row shows only with Frame generation on by DLSS FG and both Streamline and NGX present. The fixture has neither, and the pictured Frame generation is Off |
| `gpu/vk/vk_menu.cpp`, new input `host/fullscreen_style.h` | #2897 (d1ce3f3f): the Fullscreen row tells a framed fullscreen window from a window | Reads the window's style on Windows only; the row still reads Off |
| `gpu/vk/target_pool.h` | #2843 (0cbccaa3): the render-target pool's hold for shapes asked for again and again | None: renderer code |
| `gpu/vk/vk_internal.h` | #2860 (c18c0011): `replay_flush_upload` takes its command buffer by reference; #2899 (018dd2ef): `state_ubo_gen`'s declaration | None: renderer code |
| `gpu/vk/device_policy.h` | #2836 (53ab0ceb): the comment on `nv_checkpoints` (markers off unless `RX_VK_CHECKPOINTS` asks) | None: a comment |
| `gpu/vk/vk_texture.h` | #2789 (9b342b46): a `retiring` field in `Texture`; #2810 (3b18a4a9): a `sieve_visited` field | None: renderer code |

## The record

`reviewed_source` names `833ef79b` and lists the helper's 149 compiler-discovered inputs there, with their fingerprints
(LF blobs), now including `gpu/vk/dlssg_rules.h` and `host/fullscreen_style.h`. `fixture_files` records the stand-in's
`scripts/screenshots/menu.cpp`. `scripts/check_guide_screenshots.py --review-sources` reports no `REVIEW REQUIRED` input
for this image at this head.

## Rebased onto main 4908cc6d

#2929 (4908cc6d) changes `gpu/vk/grass_distance.h`, `gpu/vk/vk_draw.cpp`, a test and two docs pages, none of them one of
the 149 inputs, so every recorded fingerprint still matches and `--review-sources` reports no `REVIEW REQUIRED` input for
this image on the rebased head. The record stays at `833ef79b`, where the renders were made.

No game run, live GPU check or official-binary capture is claimed.
