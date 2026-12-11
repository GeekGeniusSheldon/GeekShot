# gpu/: the standalone build's renderer

`render/` and `compat/` (and `third_party/suyu/`, removed since: see below) are TOTKPort's renderer (`a64-kit/gpu/`,
commit `e88744a`, 2026-10-31): the native NVN layer's replay on WebGPU (wgpu-native on the PC), its texture, buffer, pipeline and
present code, and suyu's shader recompiler with TOTKPort's WGSL backend. `host/nvn_native.c` and `host/display.c`
are the API side and the window, from the same commit (see `host/PROVENANCE.md`).

Licensing as in TOTKPort's `NOTICE.md`: suyu's parts are GPL-2.0-or-later / GPL-3.0-or-later per file (SPDX
headers). The two licence texts are in `LICENSES/` (they came from `third_party/suyu/`) and cover the files of that kind
the tree keeps: Eden's recompiler in `vk/eden/` and the yuzu and suyu `common/` headers in `vk/compat/`.
Of the rest, `render/nvn_api.h` (h1k421, as adapted by jhaizhou), the NVN layer's design (jhaizhou's
d2r-mobile / MacNativeGames) and the FSR 1 port in `render/rx_present_fx.cpp` are MIT; `render/renderdoc_app.h` is
RenderDoc's MIT header. wgpu-native (MIT or Apache-2.0) is not vendored: the old Python builder took TOTKPort's build of it
(`WGPU_NATIVE` for another).

mkw-recomp's changes, for the Switch 2:
- **Ampere shaders.** `third_party/suyu/shader_recompiler/frontend/ampere/` was Eglantine's Ampere-to-Maxwell
  lowering (header-only; Eden Emulator Project, GPL-3.0-or-later, from the `work/eg` clone); the renderer's copy, which
  stays, is `vk/eden/shader_recompiler/frontend/ampere/`. `environment.h` gains
  `TranslateProgramAddress` and the control flow passes indirect branch targets through it, as in Eglantine.
- **NVN2 shader packages** (`render/rx_shader.cpp` `read_nvn_code`): the control section's layout (magic
  `0x98761234`, code length `+0x38`, c1 constants `+0x40..+0x44`, stage `+0x56`, workgroup `+0x58`), the 128-byte
  graphics program header, and the lowering before the Maxwell frontend.
- **The Switch 2's GOB swizzle** (the Tegra X1's with offset bits 5 and 6 swapped, from Eglantine's native tiling):
  `third_party/suyu/video_core/textures/decoders.h` (the CPU swizzle masks), the two WGSL unswizzles in
  `render/rx_texture_gpu.cpp`, and `bl_offset` in `render/rx_nvn.cpp`.
- **The 64-bit guest window**: per-page tables in `render/rx_buffer.cpp` are committed untouched (`PageTable`).
- **The window crop** (`rx_present_crop`): MKW renders at a dynamic size into a 3840x2160 window texture and crops
  it; the crop is copied out and presented.

The renderer the game uses is no longer this one but the Vulkan back end in `vk/`
([architecture](../docs/dev/reference/architecture.md#the-renderer)). This one was
the Windows fallback in builds made with wgpu-native until 2026-11-14, when it stopped being built and its sources
(`render/*.cpp`, `rx_internal.h`, `rx_web_mt.h`, `rx_bcn.h`, `rx_wgpu_names.h`, `renderdoc_app.h`) were removed: the
paths above name them as they were. `render/` keeps the headers the host and the Vulkan back end use (`rx.h`,
`rx_nvn.h`, `nvn_api.h`). mkw-recomp's earlier Vulkan stand-in (`mkw_gpu.cpp`, `build-gpu.bat`) did not come over.
`third_party/suyu/` was removed on 2026-12-10: none of its sources had been compiled since its texture decoders gave way
to `vk/texdecode/` (the rest, the WGSL recompiler among it, went earlier), and the renderer and the host no longer read
any of its headers. Two checks still did (`tests/test_amd_subgroup_profiles.py` and `tests/test_shader_profile_caps.py`
took `common/common_types.h` from it): with its removal they take it from `vk/compat/`, as the renderer does. Its two
licence texts moved to `LICENSES/`.

The Vulkan back end in `vk/` is mkw-recomp's. Its design follows totk-pc-recomp's NVN-on-Vulkan runtime (MIT; pools
imported as host memory, the VRAM mirror, page write generations, background pipeline builds, textures keyed by storage
address, the transfers in `vk/vk_xfer.cpp`) and Eden's `renderer_vulkan`; the files that follow one say so. `vk/eden/`
is Eden's shader recompiler as Eglantine carries it (with its SPIR-V back end and NVN2 task and mesh support;
GPL-3.0-or-later), with Longshot's changes; `vk/sirit/` is sirit v1.0.5 with Eden's mesh shader ops patch (`LICENSE`).

Hookshot's AMD FSR 4 (`vk/vk_fsr4.cpp`) was first written for Lichii's branch for the game (madebyjordan/Lichii-Hyrule,
`renderer_vulkan/vk_fsr4_upscaler.cpp`; GPL-3.0-or-later), with its Linux path (a Vulkan FSR 4 library through dlopen) by
N3oTraX. It draws with the frame chain of hckrman101's NVIDIA DLSS (#841), moved into `vk/vk_temporal.cpp` so both
upscalers share it. `vk/shaders/sgsr2_*.comp` are Qualcomm's Snapdragon GSR 2 passes
(SnapdragonStudios/snapdragon-gsr `d926f074bcb9`, `sgsr/v2/include/glsl_3_pass_cs`, BSD-3-Clause,
`vk/shaders/sgsr2.LICENSE`), changed as each file's head says. `vk/shaders/mako_scale.comp` is MAKO's spatial scaler
(eugeniosegala/MAKO `a77e5781eb01`, GPL-3.0-or-later; the original in `third_party/mako`), changed as its head says.
`third_party/fidelityfx/` is AMD's FSR API headers from FidelityFX SDK v2.4.0 (MIT, `LICENSE.md`);
AMD's signed DLLs are loaded from the user's PC at run time and are not vendored.

The HDR tone mapper's PsychoV35 is the hdr system mod's now (`game/mods/hdr/src/psychov35.rs`, ShortFuse's RenoDX scene
tone map, MIT, `game/mods/hdr/LICENSE-renodx.md`). `ir_opt/curve_pass.h`, which finds a tone map fit's shape in the IR
and emits a mod's curve there (the mods' CURVE program hooks), is Hookshot's: it was `scene_tonemap_pass.h`, the fit
and the curve now the mod's.
