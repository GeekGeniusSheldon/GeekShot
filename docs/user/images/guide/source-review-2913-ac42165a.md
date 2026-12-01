# Graphics guide image: source review at ac42165a

Retain `settings-graphics.png` and its capture provenance. Since the review at #2183's a436f642,
three recorded inputs changed on main:

- `gpu/vk/device_policy.h` changes a comment about NVIDIA diagnostic checkpoints.
- `gpu/vk/vk_internal.h` changes the upload flush declaration to take a command buffer by reference.
- `gpu/vk/vk_texture.h` adds texture retirement and eviction bookkeeping fields.

These changes concern renderer internals, not the pictured Graphics rows, their values or help, or the guide's
description of them. The three current source fingerprints are recorded in the manifest. No new capture, rendering
or pixel comparison is claimed.
