# Graphics guide image: Frame generation's Auto by NVIDIA DLSS FG rebased onto main 55773e36

Retain `settings-graphics.png` after rebasing Frame generation's Auto by NVIDIA DLSS FG onto `main` 55773e36, where
#2871 retained the image at 833ef79b and recorded the capture helper's 149 inputs there. The PNG, its dimensions and
SHA-256, its caption, capture date, version, `captured_source` and capture conditions are unchanged; no new capture was
made.

The rebase's only conflict was this guide's record, in each commit of this change that records the image's inputs. Each
was resolved from `main`'s version (#2871's record, see
[source-review-main-018dd2ef.md](source-review-main-018dd2ef.md)), with this change's own fingerprints replayed over it
and recomputed from the rebased files. The notes keep #2871's sentence after this change's.

`scripts/screenshots/menu.cpp` and `docs/user/graphics-and-controls.md` merged without a conflict. The fixture now has
#2871's `framegen_restart_now` stand-in and this change's `framegen_now` and `framegen_auto_dlss_why` stand-ins side by
side, all three declared in `gpu/vk/vk_framegen.h`. The fixture is recorded at this head.

| Source | Why |
|---|---|
| `gpu/vk/menu/framegen.cpp` | #2871 recorded `main`'s file; this change's Auto value, lines and reasons are on rows hidden with Frame generation Off |
| `gpu/vk/menu_i18n.h` | #2871 recorded `main`'s file; this change's texts are on rows hidden in the capture |
| `gpu/vk/vk_menu.cpp`, `gpu/vk/vk_menu.h` | #2871 recorded `main`'s files; this change publishes the frame rate cap for the replay's thread, no text, row or layout |
| `scripts/screenshots/menu.cpp` | both sides add stand-ins, none drawn in the capture |

For each of these files, the lines this change adds and removes are the same before and after the rebase. #2871's
revision names the commit it rendered, 833ef79b. These fingerprints are this change's, not that commit's, so the review
revision is again the SHA-256 of the recorded inputs, `sha256:aa5f143e...`.
`scripts/check_guide_screenshots.py --review-sources`, run on the rebased tree (`git archive`), reports no
`REVIEW REQUIRED` input, as on `main` 55773e36.
