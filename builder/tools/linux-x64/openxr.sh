# shellcheck shell=bash disable=SC2034   # (PACK and VERSION: make.sh reads them)
# linux-x64/openxr (builder/tools/make.sh): libopenxr_loader.so.1, Khronos' OpenXR loader built from the OpenXR-SDK
# tag of the version third_party/openxr's headers are, stripped: beside the game, the headset's loader when the system
# has none (gpu/vk/vk_headset.cpp). Khronos publishes no Linux build. With its licences, so the archive carries them too:
# the SDK's LICENSE (Apache-2.0) and LICENSE.jsoncpp (the JsonCpp it includes).
grep -qwF "OpenXR $OPENXR_VER" third_party/openxr/PROVENANCE.md ||
    { echo "linux-x64/openxr: third_party/openxr/PROVENANCE.md names another OpenXR version: change it with this"; exit 1; }
fetch "https://github.com/KhronosGroup/OpenXR-SDK/archive/refs/tags/release-$OPENXR_VER.tar.gz" "openxr-sdk-$OPENXR_VER.tar.gz"
rm -rf "$DEPS/src-openxr" "$DEPS/openxr"
mkdir -p "$DEPS/src-openxr" && tar -xzf "$DL/openxr-sdk-$OPENXR_VER.tar.gz" -C "$DEPS/src-openxr" --strip-components=1
tree_is "$DEPS/src-openxr" "$OPENXR_SDK_TREE" "openxr-sdk-$OPENXR_VER.tar.gz"
# (the loader alone, with its own JsonCpp, not a system one: src/external/jsoncpp, whose notice third_party/openxr has.
# The prefix a distribution's has: the active runtime looked for in /etc, as there and as the sandbox gives it, not
# /usr/local/etc)
cmake -S "$DEPS/src-openxr" -B "$DEPS/src-openxr/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DDYNAMIC_LOADER=ON -DBUILD_API_LAYERS=OFF -DBUILD_TESTS=OFF -DBUILD_CONFORMANCE_TESTS=OFF \
    -DBUILD_WITH_SYSTEM_JSONCPP=OFF
ninja -C "$DEPS/src-openxr/build" openxr_loader
mkdir -p "$DEPS/openxr"
cp -L "$DEPS/src-openxr/build/src/loader/libopenxr_loader.so.1" "$DEPS/openxr/libopenxr_loader.so.1"
strip "$DEPS/openxr/libopenxr_loader.so.1"
cp "$DEPS/src-openxr/LICENSE" "$DEPS/openxr/LICENSE"
cp "$DEPS/src-openxr/src/external/jsoncpp/LICENSE" "$DEPS/openxr/LICENSE.jsoncpp"
chmod 0644 "$DEPS/openxr/LICENSE" "$DEPS/openxr/LICENSE.jsoncpp"
rm -rf "$DEPS/src-openxr"
PACK=$DEPS/openxr
VERSION=$OPENXR_VER
