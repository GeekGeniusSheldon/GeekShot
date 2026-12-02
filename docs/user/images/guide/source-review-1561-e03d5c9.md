# Graphics guide image: source review at e03d5c9

Retain `settings-graphics.png` and its capture provenance. Recorded inputs changed since the last full review:

- `gpu/vk/mesh_mode.h` adds `RX_VK_MESH_FB_LAYOUT`'s `packed4` value and rewrites the rule's comment
  (#1477 BC-1a, this pull request).
- `gpu/vk/vk_internal.h` gives `create_buffer` a `min_align` argument and says why the fallback records
  want 16 bytes (#1477 CS-1, this pull request).
- `gpu/vk/vk_dlss.h` declares DLSS 5's close before the process exits (#2807, main).
- `gpu/vk/vk_temporal.h` declares the camera cut's temporal reset (#2930, main).

The first two are a renderer enum value and a buffer-allocation signature with their comments; the menu
neither reads them nor draws from them, and the Graphics page's rows, labels, values, help, scroll bar and
footer are unchanged. The two main-side files are declarations and comments of the same kind. The PNG and
its capture provenance are unchanged, and no new capture, rendering or pixel comparison is claimed.

At the rebase onto 56823e27a, main's #2909 changed `gpu/vk/vk_texture.h` (the ASTC-to-BC3 texel buffer), a renderer declaration the menu does not read; its fingerprint and the revision hash are recorded for it as well. Still no recapture: the PNG and its capture provenance are unchanged.
