# Graphics guide image: #2183 rebased onto main e203e04b

Retain `settings-graphics.png` after rebasing #2183 (the Debug tab's Game queue priority row) onto `main` e203e04b. The
PNG, its dimensions and SHA-256, its caption, capture date, version, `captured_source` and capture conditions are
unchanged; no new capture was made.

`main` brought #2730 (the Maxwell BC4 pass device loss workaround): `gpu/vk/device_policy.h` gains the
`maxwell_bc4_pass_split` field, set only on NVIDIA's Linux driver for a Quadro M2000M (0x13b0), and its line in the
policy's log block. It adds no menu row and changes no row's label, value or help, so nothing pictured changes. #2183's
own changes to this file (the Game queue priority row's policy) are reviewed in the earlier records (see
[source-review-2183-22d0d200.md](source-review-2183-22d0d200.md) and those it lists); the rebase adds no change of its
own to it (its added and removed lines over `main` are the same before and after it).

The input recorded:

| Source | Why |
|---|---|
| `gpu/vk/device_policy.h` | both sides: #2183's Game queue priority row; `main`: #2730's `maxwell_bc4_pass_split` |

The files only one side changed keep that side's recorded fingerprint. The review revision in `manifest.json`
(`sha256:e34b35e8...`) is, as in #2183's reviews, the SHA-256 of the sorted `<path> <sha256>` lines (UTF-8, final
newline), for all 147 entries in `reviewed_source.files`.

`scripts/check_guide_screenshots.py --review-sources` reports no `REVIEW REQUIRED` input for this image after the
rebase; `main` e203e04b reports one, `gpu/vk/device_policy.h`, the input recorded here.
