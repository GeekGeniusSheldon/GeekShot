# OpenXR headers and loader

Khronos' OpenXR API headers, `openxr.h`, `openxr_platform.h` and `openxr_platform_defines.h`, OpenXR 1.1.65
(`XR_CURRENT_API_VERSION`), at the paths they have in <https://github.com/KhronosGroup/OpenXR-SDK> (`include/openxr/`).
Each says `SPDX-License-Identifier: Apache-2.0 OR MIT`, Copyright 2017-2026 The Khronos Group Inc.
`Apache-2.0.txt` is the first licence's text as <https://www.apache.org/licenses/LICENSE-2.0> has it.

The three headers are byte for byte those of the tag `release-1.1.65`, commit `24a1f2b92d212501a2b1b8d30ffd53abf55fcfa8`, LF
line endings included (git blob ids: `openxr.h` da41ddd77db24cb0fafc0b2d9a2461fcc2e582c2, `openxr_platform.h`
9de27ad14a934fe7a751416d2312b84e9b163e7c, `openxr_platform_defines.h` 79c5b2cfc2ff09d8afec806965c84ca27c5f090f).
`gpu/vk/vk_headset.cpp` compiles against them for their types and opens the OpenXR loader at run time (the system's
search, then the game folder's).

## The loader

A build puts Khronos' OpenXR loader of this version beside the game when its builder carries the build tool (tools.lock's
`openxr`, made by `builder/tools/<system>/openxr.sh` from the pins in `builder/tools/pins.sh`; every release's builder
does). The binaries are not in the
repository; their notices are these:

- **Windows:** `openxr_loader.dll` (x86-64, 2,673,664 bytes, SHA-256
  `b0d0eed4e2b6aeb3ce529d82daf3daa5db104857d65c872884b4661142366ce2`), Khronos' own build: `x64/bin/openxr_loader.dll` of
  `openxr_loader_windows-1.1.65.zip` (SHA-256 `859d7de35b7a968112db770b09ed8bddeed3cb16fd8ae070643a857676bea6fd`), an
  asset of <https://github.com/KhronosGroup/OpenXR-SDK-Source/releases/tag/release-1.1.65>. The game loads it from its
  executable's folder.
- **Linux:** `libopenxr_loader.so.1` (x86-64, 576,680 bytes, SHA-256
  `86e73ffc986a01b52dcd620eca2a8265be52370b162ea8e87af7403ba3db8f54`), built from the same tag of OpenXR-SDK (its
  `src/`) on Ubuntu 22.04 by `builder/tools/linux-x64/openxr.sh`, the same bytes each time: Khronos publishes no Linux
  build. The game opens the system's loader first and this one only when the system has none.

Each tool's archive carries the loader's licences beside it, `LICENSE` (Apache-2.0) and `LICENSE.jsoncpp` (below):
the same bytes as `Apache-2.0.txt` and `src/external/jsoncpp/LICENSE` here.

The loader's own sources say `SPDX-License-Identifier: Apache-2.0 OR MIT` (taken under Apache-2.0, the text above). It
includes JsonCpp (OpenXR-SDK's `src/external/jsoncpp/`), public domain or MIT by its own choice of terms:
`src/external/jsoncpp/LICENSE` is its notice, byte for byte that of the tag (git blob id
c41a1d1c77489b0f4a72e6443e530bf34751f1f3). A build copies `Apache-2.0.txt`, that file and this one into the game
folder's `data/licenses/openxr/`.

local: Apache-2.0.txt

tree-sha256: 5e2e6fdadfeeba68d7101880f953b8167025cdbb536f93d226f735222ca6963c
