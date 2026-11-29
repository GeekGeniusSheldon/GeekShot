# Graphics guide image: what the menu says while NVIDIA Streamline makes DLSS FG's frames

Retain `settings-graphics.png` after the menu's wording for NVIDIA Streamline, stacked on #2183: the Frame generation by
row's choice reads DLSS FG (Streamline) while Streamline makes DLSS FG's frames (the FPS counter DLSS FG, the last
section), the row's line says
so (or, where the Upscaler row alone keeps Streamline out, that NVIDIA DLSS or DLAA brings it in), NVIDIA Reflex's line
says Streamline keeps Reflex on, and the row's restart is named Frame generation (Streamline). Five recorded inputs
change, so `scripts/check_guide_screenshots.py --review-sources` asked for this review. The PNG, its dimensions and
SHA-256, its caption, capture date, version, `captured_source` and capture conditions are unchanged; no new capture was
made.

| Source | Change | In the picture? |
|---|---|---|
| `gpu/vk/menu/framegen.cpp` | The Frame generation by row's choice at DLSS FG (`framegen_dlss_name`), its help, its two restart lines and two new lines (`hn_framegen_by`), its `restart_name`; NVIDIA Reflex's two lines under Streamline (`hn_reflex`) | No |
| `gpu/vk/menu/framegen.h` | Declares `framegen_dlss_name` | No |
| `gpu/vk/menu_model.h` | A Setting's `restart_name` (nullptr by default: the label, as before) | No |
| `gpu/vk/vk_menu.cpp` | `restart_name_of` for the restart line and question; the FPS counter's DLSS FG name (`framegen_maker_name`: DLSS FG, Streamline or not, since the last section) | No |
| `scripts/screenshots/menu.cpp` (fixture) | A stand-in for `dlssg_upscaler_keeps_out` (false), and the restart names through `restart_name_of` | No |

The capture has Frame generation Off, so the Frame generation by row is hidden, and the fixture has no Reflex
(`reflex_available()` is false), so the NVIDIA Reflex row is hidden too, before and after this change. Without NVIDIA
Streamline (the fixture's `dlssg_active()` is false) the choice still reads DLSS FG or FSR 3.1 FG and every new line
stays unsaid; the FPS counter and the restart line are not pictured. The help box keeps its height: `measure_help`,
which reserves the tallest help and line of every row, gives the same height before and after this change at help
widths from 240 to 1066 pt, in English and in the nine Latin and Cyrillic translations, at that change (measured with the fixture's
stand-ins, real ImGui and the bundled Libertinus fonts, without SDL); the Frame generation by row's own box grows
(136 to 160 pt at 476 pt) and stays below the tallest (332 pt in English). The later sections measure all 14 languages.

`gpu/vk/menu_i18n.h` changes here too (the new texts' translations, which the English capture does not read). On
#2183 at 22d0d200 it was among the twelve `REVIEW REQUIRED` inputs #2183 left, all among the fourteen `main` 22d0d200
reported for changes it made without a review of this image, so its recorded fingerprint was left as it was then; since
the rebase onto #2183's 44180edc3 it is recorded (the last section). The review revision in `manifest.json` is,
as in #2183's reviews, the SHA-256 of the sorted `<path> <sha256>` lines (UTF-8, final newline) for every entry in
`reviewed_source.files`.

The pictured rows, values, help, tab strip and footer stay as the earlier reviews found them.

## NVIDIA Reflex's lines under Streamline, after review

`gpu/vk/menu/framegen.cpp` changes again: under NVIDIA Streamline, NVIDIA Reflex's line names Reflex's frame limit only
while DLSS-G makes frames, and On + Boost says the GPU's clocks are kept up (`hn_reflex`: three new lines, translated in
`gpu/vk/menu_i18n.h`). The NVIDIA Reflex row is still hidden in the capture (`reflex_available()` is false), and without
Streamline its lines are as before. The help box keeps its height: the row's tallest box, its help with its longest line
(On + Boost with the frame limit), stays shorter than the Frame generation by row's (its help with its longest line), in
characters, in English and in every translation (278 to 357 in English, 129 to 175 in Simplified Chinese), and that box
stays below the tallest, as measured above. Its fingerprint and the content-derived revision are recorded again.

## At the rebase onto #2183's 44180edc3

#2183 is now on `main` 3c95873f, whose #2724 recaptured `settings-graphics.png` from b31dccae and recorded all 147 of
its inputs, so #2183's head leaves no `REVIEW REQUIRED`. Two inputs this branch changes then asked for review, and are
recorded with `menu/framegen.cpp` (whose fingerprint is unchanged at the rebase):

| Source | Change | In the picture? |
|---|---|---|
| `gpu/vk/menu_i18n.h` | The translations of this branch's new texts, the Frame generation by row's and NVIDIA Reflex's under Streamline, and of the Frame generation by row's new help in place of the old; no other entry changes | No: the capture is in English, and those rows are hidden |
| `gpu/vk/vk_dlssg.h` | Declares `dlssg_upscaler_keeps_out` (the fixture's stand-in returns false) | No |

The recapture's conditions are those the sections above read (Frame generation Off, no Reflex, no Streamline), so what
they say holds for it. The fingerprints are those of the commit's blobs (LF), and the review revision is again the
SHA-256 of the sorted `<path> <sha256>` lines of `reviewed_source.files`; `captured_source` is left as captured.

## The FPS counter's name under Streamline, after review

The FPS counter's name for DLSS FG is DLSS FG again under NVIDIA Streamline (`gpu/vk/vk_menu.cpp`
`framegen_maker_name`): "Base 60, DLSS FG (Streamline)", drawn under the banner while the menu is open, covered the end
of the help box's title at Large in a 1920x1080 window. `gpu/vk/menu/framegen.cpp` and `gpu/vk/menu/framegen.h` change
in comments only. The counter is not pictured (the fixture draws no FPS counter), and the Frame generation by row's
choice, still DLSS FG (Streamline) under Streamline, is hidden in the capture, so nothing pictured changes. The three
fingerprints and the content-derived revision are recorded again.

## The three points of the cold review

`gpu/vk/menu/framegen.cpp` changes again, its texts translated in `gpu/vk/menu_i18n.h`: under NVIDIA Streamline,
NVIDIA Reflex's line at Off names the frame limit too while DLSS-G makes frames (Streamline keeps Reflex on), and every
line naming it says it holds with the Insert menu closed (the menu turns DLSS-G off while it is open); the Frame
generation by row's help ends "Where Streamline could make them, a restart brings it in.". Both rows are still hidden in
the capture (Frame generation Off, `reflex_available()` false), and without Streamline their lines are as before. The
help box keeps its height: `measure_help` gives the same height before (523dd3620) and after this change at nine help
widths from 240 to 1066 pt in all 14 languages (the fixture's stand-ins, real ImGui, the bundled Libertinus fonts, and
for Japanese, Korean and Chinese the Windows fonts the game merges); the Frame generation by row's box, the taller of the
two, stays at most 77% of the tallest (Japanese at 329 pt). The two fingerprints and the content-derived revision are
recorded again.

## A second cold review

`gpu/vk/menu/framegen.cpp` and `gpu/vk/menu_i18n.h` change two lines again: under NVIDIA Streamline, NVIDIA Reflex's
line at Off while DLSS-G makes no frames now reads "NVIDIA Streamline keeps Reflex on: Off is On here." (Streamline
keeps its Reflex on while it runs, whatever DLSS-G makes), and the Frame generation by row's line for a change that
stops Streamline at the restart says no frames are made until then. Both rows are still hidden in the capture, and
without Streamline their lines are as before. The help box keeps its height: `measure_help` gives the same height before
(523dd3620) and after this change at the same nine widths in all 14 languages; the Frame generation by row's box, the
taller of the two, stays at most 77% of the tallest (Japanese at 329 pt). The two fingerprints and the content-derived
revision are recorded again.
