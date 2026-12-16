// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) kMacPaths: whether this build carries the renderer's macOS-only paths. Two kinds:
// - gated by the platform: on Apple they are on whatever the driver. Alias isolation and its admission (memory_init sets it in its
//   __APPLE__ block once the import checks pass: vk_internal.h memory_admission_on), with the segmented domains only it makes
//   (gpu_span_any), and ProvokingFirst (provoking_first: the device's provokingVertexLast feature alone, asked only on Apple);
// - gated by the driver: the draw-side work device_policy.h turns on by Metal drivers' IDs alone (MoltenVK, KosmicKrisp), with no
//   switch to turn it on elsewhere: MeshBatch, DrawIdDirect, FanIndirect, the driver censuses and TexelDesc's presence words.
// True on Apple. False on Windows and Linux, where none of it can run: its gates are then compile-time false and the compiler leaves
// those paths out of the hot functions (draw, dispatch, build_descriptors), which run exactly as they do with the gates false at run
// time.
// A check that runs one of these paths off Apple builds with LS_MAC_PATHS=1. It only turns them on: an Apple build always has them
#pragma once

#ifndef LS_MAC_PATHS
#if defined(__APPLE__)
#define LS_MAC_PATHS 1
#else
#define LS_MAC_PATHS 0
#endif
#endif
#if defined(__APPLE__) && !LS_MAC_PATHS
#error "LS_MAC_PATHS=0 on Apple: MoltenVK's paths are not optional there"
#endif

namespace mkwvk {
inline constexpr bool kMacPaths = LS_MAC_PATHS != 0;
} // namespace mkwvk
