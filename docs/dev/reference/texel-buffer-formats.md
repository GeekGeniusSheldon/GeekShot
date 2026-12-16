# Texel buffer formats the GPU cannot view (the renderer's half of the texel codecs)

MoltenVK 1.4.2 on Apple GPUs has no texel buffer view for these formats:
R32G32B32_SFLOAT, R8G8B8_*, the 16-bit packed formats, depth/stencil, BC and
ASTC (reports/2026-11-14-texel-formats-design.md). The back end reads and writes
the first three through a carrier: an R8, R16 or R32 UINT view of the same bytes,
with an exact decode and encode in the shader (`shader_recompiler/texel_codec.h`).
The renderer binds the view the variant's shader expects. Both sides take it from
one rule, `texel_codec::plan` (`gpu/vk/texel_codec.h`), through `texel_plan`
(count-1 descriptors) and `texel_plan_native` (arrays, which never take a codec)
in `vk_shader.cpp`.

`vk_draw.cpp`'s `texel_views` computes the plan per element:
- `native` is the bound texture's VkFormat;
- `declared` is the instruction's format for a storage texel buffer, Typeless for
  a uniform one.

It hands the plan to `texel_buffer_view` (`vk_texture.cpp`). That gives one of:
- the format's own view;
- D16, D32F and S8 as R16_UNORM, R32_SFLOAT and R8_UINT;
- a typed access's declared format;
- a carrier, k elements a texel;
- for nothing viewable (X8_D24, D24S8, D32FS8, BC, ASTC), a 16-byte zero view.

The range is whole texels, at most `maxTexelBufferElements` of the view's
elements. With texel codecs off (any system but macOS unless
`RX_VK_TEXEL_CODECS=1`) the plan is the format's own view, and the range and key
are as before.

An absent element binds the zero view of the format the variant's shader
declares, from its texel answer (`null_dummies.h` `texel_zero_format`). That
covers an unbound one, one with no view, a zero plan or a failed piece:
- a carrier codec: its carrier;
- NativeUint: R32_UINT; NativeSint: R32_SINT (R32_UINT at an untyped image buffer);
- Native at a texture buffer: R32_SFLOAT;
- an untyped image buffer: R32_UINT or R32_SFLOAT by `is_integer`;
- a typed one: its declared format.

Its presence bit is clear, so a shader that reads presence bits (NullShader) gets
0 from it. Stand-ins exist only on Apple without nullDescriptor.

A view longer than `maxTexelBufferElements`, or across a segmented domain's cut,
binds whole only as pieces in a segmented variant (`texel_view_pieces`,
`texel_piece_views`). Carrier pieces are 1, 2 or 4-byte elements, so 16 KiB
cuts never split one. A texel that straddles two pieces is decoded by the shader.

Checks: `tests/test_texel_views_plan.py` (including a cross-check of every
codec's view against TexelCodec's emitted modules), `test_texel_buffer_ownership.py`
and `test_null_dummies.py`.
