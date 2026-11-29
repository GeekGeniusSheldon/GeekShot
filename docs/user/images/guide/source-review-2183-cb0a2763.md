# Graphics guide image: #2183 rebased onto main cb0a2763

Retain `settings-graphics.png` after rebasing #2183 onto `main` cb0a2763, with the present probe's retirement. The PNG,
its dimensions and SHA-256, its caption, capture date, version, `captured_source` and capture conditions are unchanged;
no new capture was made.

`main` 450e63b8 is #2738's squash. #2738 was stacked on #2183, so the squash brought #2183's Game queue priority row and
#2738's NVIDIA Streamline wording to `main`, with their notes in `manifest.json`, but with this image's fingerprints of
`gpu/vk/vk_dlssg.h` and `gpu/vk/vk_menu.h` as `main` a425fa2a had them. Their contents on `main` are those the earlier
reviews found: `vk_dlssg.h` is #2738's 8e4c37d0 blob, which declares `dlssg_upscaler_keeps_out`
([source-review-menu-streamline-wording.md](source-review-menu-streamline-wording.md)); `vk_menu.h` is the blob of
#2738's 8e4c37d0 and #2183's 6fb8a8db, which adds the Debug tab's `game_queue_priority` option and declares
`menu_row_takes_restart` ([source-review-2183-6f5f99fc.md](source-review-2183-6f5f99fc.md) and those it lists).
Neither changes a row, label, value or help on the pictured Graphics page.

`main` cb0a2763 adds #2821, which changed `gpu/vk/device_policy.h` without recording it: two device policy fields for
AMD's Windows driver on GCN (`a2c_in_pipeline`, its switch `RX_VK_A2C_IN_PIPELINE`, and `bc_array_no_cube`), their
rule and their log lines. No menu row reads them, and nothing on the pictured page changes.

The present probe's retirement (RX_VK_PRESENT_PROBE's fences, command pool and query pool destroyed at the window's
close) adds three declarations to `gpu/vk/vk_internal.h` (`device_idle_for_probe_locked`,
`present_probe_has_resources`, `present_probe_retire`): renderer code the menu does not call, nothing on the pictured
page.

The inputs recorded:

| Source | Why |
|---|---|
| `gpu/vk/vk_dlssg.h` | #2738's `dlssg_upscaler_keeps_out`, reviewed there; its fingerprint left at a425fa2a's by the squash |
| `gpu/vk/vk_menu.h` | #2183's Game queue priority option and `menu_row_takes_restart`, reviewed there; its fingerprint left at a425fa2a's by the squash |
| `gpu/vk/device_policy.h` | #2821's AMD GCN policy fields, not recorded by it |
| `gpu/vk/vk_internal.h` | this change: the present probe's retirement declarations |

The other inputs keep `main`'s recorded fingerprints. The fingerprints are those of the commit's blobs (LF). The review
revision in `manifest.json` (`sha256:0b99ef10...`) is, as in #2183's reviews, the SHA-256 of the sorted
`<path> <sha256>` lines (UTF-8, final newline), for all 147 entries in `reviewed_source.files`.

`scripts/check_guide_screenshots.py --review-sources` reports no `REVIEW REQUIRED` input for this image at this head;
`main` cb0a2763 reports the three above that `main` changed.
