# MoltenVK for the macOS build

The macOS build packages one MoltenVK dylib, named by `LONGSHOT_MOLTENVK` (the macOS runtime inputs:
`builder/crates/build-compile/src/options.rs`). Two inputs are known to work:

- **MoltenVK `main` at 5189f8de with the `argbuf-slots` patch** (MoltenVK 1.4.3): the macOS work's recommended input,
  pending the maintainers' approval of it as the approved input. Built as below.
- **The MoltenVK 1.4.2 release**, which stays an option.

## Why `main`, and why the patch

`main` (5189f8de or later) has `drawIndirectCount` (MoltenVK PR #2775), so count draws are drawn by MoltenVK itself
rather than rewritten by LS (the count draws in `gpu/vk/vk_draw.cpp`), and the draw-index fix bc0d5bf733, which 1.4.2 lacks.

On its own, `main` lost graphics pipelines at a Mac start (`Vertex shader requires buffer size buffer, but there is no free
slot to pass it`: 39 pipelines at start #28). `MVKPipelineLayout::Create` reserves `kMVKMaxDescriptorSetCount` Metal buffer
indices for argument buffers in every stage, whatever the layout's set count, and that constant became 16 when SPIRV-Cross
raised `kMaxArgumentBuffers` from 8 (SPIRV-Cross 763015417e). A vertex stage that reads a storage buffer's length then has
no index left for MoltenVK's buffer-size buffer, and a vertex binding of 14 silently takes the push constants' index.
`docs/dev/reference/patches/moltenvk-argbuf-slots.patch` makes it reserve indices only up to the layout's last argument-buffer set
(`MoltenVK/MoltenVK/GPUObjects/MVKPipeline.mm`, and a line in `Docs/Whats_New.md`). With it, start #31 (arm64) had no such
error, no failed graphics pipeline and no skipped draw. The fix belongs in MoltenVK; once a MoltenVK release has it, that
release replaces this recipe.

## Building the patched dylib

Needs only Apple's Command Line Tools (`clang`, `ld`, `lipo`, `codesign`; no Xcode, no CMake) and, for the sources,
`curl`. It reproduces the Release settings of MoltenVK's Xcode projects at 5189f8de (`-O2`, `NDEBUG`, hidden visibility,
C++17 with libc++, no ARC, no modules, deployment target macOS 12.0, the dylib dead-stripped with the frameworks of its
link phase), adds `-ffile-prefix-map` so the bytes do not depend on the folder, and builds arm64 and x86_64 slices joined
by `lipo`. Each download is checked against its SHA-256; the dependency revisions are the ones MoltenVK's own
`ExternalRevisions/*_repo_revision` files list at 5189f8de.

Run in bash with `LS` set to this checkout; `W` is an empty work folder (default `./moltenvk-build`):

```bash
set -euo pipefail
LS="${LS:?set LS to the Longshot checkout}"; W="${W:-$PWD/moltenvk-build}"; JOBS="${JOBS:-4}"
MVK=5189f8de86ec365860f63bf1da736815cfaea5cd
PATCH="$LS/docs/dev/reference/patches/moltenvk-argbuf-slots.patch"
PATCH_SHA=74f517e3ed9f2b0e473e811c48802fa54c2c627cc9a144471f143cd633bd99fc
sha() { shasum -a 256 "$1" | cut -d' ' -f1; }
mkdir -p "$W/archives"; rm -rf "$W/src" "$W/obj" "$W/gen" "$W/out"; S="$W/src"

# 1. Sources: name | GitHub repository | revision | archive SHA-256 | folder in the tree
while IFS='|' read -r name repo rev want dest; do
	f="$W/archives/$name-$rev.tar.gz"
	[ -f "$f" ] || curl -fsSL -o "$f" "https://codeload.github.com/$repo/tar.gz/$rev"
	[ "$(sha "$f")" = "$want" ] || { echo "$f: SHA-256 $(sha "$f"), expected $want" >&2; exit 1; }
	mkdir -p "$S/$dest"; tar -xzf "$f" -C "$S/$dest" --strip-components=1
done <<EOF
MoltenVK|KhronosGroup/MoltenVK|$MVK|430ebdd3df90aa398b78576b85a76a18d59da21c6b2d367be62d41f88c98da38|.
cereal|USCiLab/cereal|a56bad8bbb770ee266e930c95d37fff2a5be7fea|12e10fb541270632f6683286ce8c7e8c321fe4addb53fa91ed498b95c1758f93|External/cereal
Vulkan-Headers|KhronosGroup/Vulkan-Headers|e3b1eec08173d6b825cd3ac88c885a63b621504a|f492279345cbc10708b64fcd432b3ff6c8246a5837c4db2b649abba00cf82208|External/Vulkan-Headers
SPIRV-Cross|KhronosGroup/SPIRV-Cross|aa217aeb6c9f0ace7a0ab233b28807edf45eb165|b99db6ee6182dbeb102257e755bf6d4978c23dcfd3329033304779279bc27212|External/SPIRV-Cross
SPIRV-Tools|KhronosGroup/SPIRV-Tools|0d6fd73ca73830ccab5fa1f00ed5ed40124e2c55|20219c0962dffb0d7644bb3116a5923cfcf0526a569baa0b2a17343dd2fa6e5d|External/SPIRV-Tools
SPIRV-Headers|KhronosGroup/SPIRV-Headers|29981f65241605e08b0ede4cfeb999fe3b723c6a|232899f1ad4104fb5bc377b94596c7621575eee62ad9a9e8f929b63a7dd8a7ad|External/SPIRV-Tools/external/spirv-headers
EOF
# MoltenVK's pre-generated SPIRV-Tools tables (what its fetchDependencies unpacks when it does not build SPIRV-Tools)
[ "$(sha "$S/Templates/spirv-tools/build.zip")" = a9f30d4b72778b35a7fb1dfa6715de1437a5e4ca511ec8958a5bc65ff28261e1 ]
unzip -o -q -d "$S/External/SPIRV-Tools" "$S/Templates/spirv-tools/build.zip"; rm -rf "$S/External/SPIRV-Tools/__MACOSX"

# 2. The patch, with no fuzz
[ "$(sha "$PATCH")" = "$PATCH_SHA" ]
(cd "$S" && /usr/bin/patch -p1 -F 0 --forward --batch --silent < "$PATCH")
[ -z "$(cd "$S" && find . \( -name '*.rej' -o -name '*.orig' \) -print)" ]

# 3. The revision string: a patched build's own pipelineCacheUUID (its first 4 bytes come from it), so its pipeline
#    caches never mix with an unpatched build's
REV="$(printf '%s %s' "$MVK" "$PATCH_SHA" | shasum -a 256 | cut -c1-40)"
mkdir -p "$W/gen"
printf '// Auto-generated by MoltenVK\nstatic const char* mvkRevString = "%s";\n' "$REV" > "$W/gen/mvkGitRevDerived.h"

# 4. Compile the four static targets' sources (their Xcode Sources phases) for each architecture
SDK="$(xcrun --sdk macosx --show-sdk-path)"; M="$S/MoltenVK/MoltenVK"
COMMON="-O2 -DNDEBUG=1 -DNS_BLOCK_ASSERTIONS=1 -DOBJC_OLD_DISPATCH_PROTOTYPES=0 -fvisibility=hidden -fno-common \
-fno-objc-arc -fno-modules -ffile-prefix-map=$S=MoltenVK -Wno-deprecated-declarations -Wno-unguarded-availability-new"
FLAGS_tools="-I$S/External/SPIRV-Tools -I$S/External/SPIRV-Tools/include \
-I$S/External/SPIRV-Tools/external/spirv-headers/include -I$S/External/SPIRV-Tools/build"
FLAGS_cross="-DSPIRV_CROSS_NAMESPACE_OVERRIDE=MVK_spirv_cross"
FLAGS_converter="-DSPIRV_CROSS_NAMESPACE_OVERRIDE=MVK_spirv_cross -I$S/MoltenVKShaderConverter \
-I$S/MoltenVKShaderConverter/MoltenVKShaderConverter -I$S/MoltenVKShaderConverter/SPIRV-Cross \
-I$S/MoltenVKShaderConverter/SPIRV-Tools/include -I$S/Common"
FLAGS_mvk="-DSPIRV_CROSS_NAMESPACE_OVERRIDE=MVK_spirv_cross -DMVK_FRAMEWORK_VERSION=1.4.3 -Wno-vla-cxx-extension \
-I$S/MoltenVK/include -I$S/MoltenVKShaderConverter -I$S/MoltenVKShaderConverter/SPIRV-Cross -I$S/External/cereal/include \
-I$W/gen -I$M/API -I$M/Commands -I$M/GPUObjects -I$M/Layers -I$M/OS -I$M/Utility -I$M/Vulkan -I$S/Common"
sources() {
	case "$1" in
	tools) (cd "$S" && find External/SPIRV-Tools/source -name '*.cpp' -not -path '*/source/fuzz/*' -not -path '*/source/wasm/*' \
		-not -name mimalloc.cpp -not -name pch_source.cpp -not -name pch_source_opt.cpp -not -name pch_source_reduce.cpp \
		-not -path '*/source/util/timer.cpp') | LC_ALL=C sort ;;
	cross) for f in spirv_cfg spirv_cross spirv_cross_parsed_ir spirv_glsl spirv_msl spirv_parser spirv_reflect; do
		echo "External/SPIRV-Cross/$f.cpp"; done ;;
	converter) (cd "$S" && find MoltenVKShaderConverter/MoltenVKShaderConverter \( -name '*.cpp' -o -name '*.mm' \)) | LC_ALL=C sort ;;
	mvk) (cd "$S" && find MoltenVK/MoltenVK \( -name '*.c' -o -name '*.cpp' -o -name '*.m' -o -name '*.mm' \) && \
		echo Common/MVKOSExtensions.mm) | LC_ALL=C sort ;;
	esac
}
compile_one() {   # arch group source
	local lang
	case "$3" in
	*.mm) lang="-x objective-c++ -std=c++17 -stdlib=libc++ -fvisibility-inlines-hidden" ;;
	*.m) lang="-x objective-c" ;;
	*.cpp) lang="-x c++ -std=c++17 -stdlib=libc++ -fvisibility-inlines-hidden" ;;
	*.c) lang="-x c" ;;
	esac
	local flags="FLAGS_$2"
	# shellcheck disable=SC2086
	xcrun clang -c $lang -arch "$1" -isysroot "$SDK" -mmacosx-version-min=12.0 $COMMON ${!flags} "$S/$3" \
		-o "$W/obj/$1/$2/${3//\//__}.o" 2>> "$W/obj/$1/warnings.log"
}
export S W SDK COMMON FLAGS_tools FLAGS_cross FLAGS_converter FLAGS_mvk; export -f compile_one
for arch in arm64 x86_64; do
	mkdir -p "$W/obj/$arch"; : > "$W/obj/$arch.objects"
	for group in tools cross converter mvk; do
		mkdir -p "$W/obj/$arch/$group"
		sources "$group" | xargs -P "$JOBS" -I{} bash -c 'compile_one "$@"' _ "$arch" "$group" {}
		sources "$group" | sed "s|/|__|g; s|^|$W/obj/$arch/$group/|; s|\$|.o|" >> "$W/obj/$arch.objects"
	done
	# 5. Link one slice: every object, dead-stripped, install name @rpath/libMoltenVK.dylib, ad-hoc signed
	xcrun clang++ -dynamiclib -arch "$arch" -isysroot "$SDK" -mmacosx-version-min=12.0 -stdlib=libc++ \
		-install_name @rpath/libMoltenVK.dylib -compatibility_version 1 -current_version 1 -fobjc-link-runtime \
		-Wl,-w -Wl,-dead_strip -filelist "$W/obj/$arch.objects" \
		-framework IOSurface -lc++ -framework CoreGraphics -framework AppKit -framework IOKit -framework Metal \
		-framework Foundation -framework QuartzCore -framework CoreFoundation -o "$W/obj/$arch/libMoltenVK.dylib"
	codesign --force --sign - --timestamp=none "$W/obj/$arch/libMoltenVK.dylib"
done

# 6. The universal dylib: set LONGSHOT_MOLTENVK to this file
mkdir -p "$W/out"
lipo -create "$W/obj/arm64/libMoltenVK.dylib" "$W/obj/x86_64/libMoltenVK.dylib" -output "$W/out/libMoltenVK.dylib"
sha "$W/out/libMoltenVK.dylib"
```

Then build LS with `LONGSHOT_MOLTENVK="$W/out/libMoltenVK.dylib"`. The builder copies the dylib beside the game as
it is (universal; it does not thin it). Without `LONGSHOT_VULKAN_LOADER` the game loads MoltenVK directly. With it,
the builder also copies `libvulkan.1.dylib` and writes a manifest for each packaged driver (`vulkan_moltenvk_icd.json`,
and `vulkan_kosmickrisp_icd.json` when `LONGSHOT_KOSMICKRISP` is set, arm64 only). The game points `VK_DRIVER_FILES` at
the manifest it chooses (`RX_VK_DRIVER`), so the loader never needs a system driver. With Apple clang 21.0.0 (clang-2100.3.34.2) and the macOS 27.0 SDK of the Command Line Tools the
universal file's SHA-256 is `b4a59f07e12a1f7e25963f27d6126fadf26b8e3f6ae57137eb005862307edb83` (arm64 slice
`c170a745ca07e2893510735ae66a76b897b25103d4034c9d4c066613fc13e303`, x86_64 slice
`96313ca84379517f494f76d280655d70db4911dc45f6edf90fdb54ae2668232e`); another compiler or SDK gives other bytes. The
renderer's `vk:` device line names MoltenVK 1.4.3. A run needs a pipeline cache folder of its own, apart from one used
with another MoltenVK build.

Without the patch (step 2 and the patch's part of step 3 left out, `REV` = the commit) the same steps build plain `main`;
it loses the pipelines described above.
