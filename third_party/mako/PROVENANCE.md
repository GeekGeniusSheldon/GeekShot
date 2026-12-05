# MAKO Scaler

Unchanged copies from [eugeniosegala/MAKO](https://github.com/eugeniosegala/MAKO), commit
[`a77e5781eb01c7d24a8a52f7e64184853d5692b6`](https://github.com/eugeniosegala/MAKO/tree/a77e5781eb01c7d24a8a52f7e64184853d5692b6).

Copyright (C) 2025-2026 Eugenio Segala and contributors. GPL-3.0-or-later (`LICENSE.md`, the shader's SPDX line).

| File here | Upstream file | SHA-256 |
|---|---|---|
| `spatial_scaling.comp` | `engine/mako-render/src/shaders/spatial_scaling.comp` | `2e4068f63bdc4ce90799015a45d090b68f6b101b9d8a624b978f994f11361720` |
| `LICENSE.md` | `LICENSE.md` | `91153548d088305c2cccac87fa091c379b5e96d6ab86561afb1c0bc69a5cffea` |

Only the open spatial scaler is taken: nothing of MAKO FG (its program and model are under non-commercial terms),
nothing of LSFG or LS1.

`PROVENANCE.md` and `.gitattributes` are Longshot's own files. The copy here is not built. The renderer builds
`gpu/vk/shaders/mako_scale.comp`, adapted from it; that file's head lists the differences, and `tests/test_mako.py`
holds the shared maths to this copy.

tree-sha256: 6c4145c1803b060dd03fbaa4bec88dae16246a5ead558056df3efed63422935e
