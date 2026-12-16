// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/common_types.h"

namespace Shader::Backend {

struct Bindings {
    u32 unified{};
    u32 uniform_buffer{};
    u32 storage_buffer{};
    u32 texture{};
    u32 image{};
    u32 texture_scaling_index{};
    u32 image_scaling_index{};
    /// (longshot, C0) The presence bits' running counter (reports/2026-11-14-null-descriptors-design.md 3.8; the words sit at
    /// spirv/emit_spirv.h PRESENCE_PUSH_OFFSET). The numbering rule, which the emitter (NullShader) and the renderer's
    /// descriptor writer (TexelDesc, vk_draw.cpp build_descriptors) both follow:
    ///  - one bit per descriptor *element*: element k of a descriptor of `count` elements is bit base + k (a shader's dynamic
    ///    index reads the bit of the element it clamps to, min(index, count - 1)), for exactly these kinds: uniform texel buffers
    ///    (Info::texture_buffer_descriptors), storage texel buffers (Info::image_buffer_descriptors), sampled images
    ///    (Info::texture_descriptors) and storage images (Info::image_descriptors). Uniform and storage buffers take none;
    ///  - never per piece: a texel descriptor bound as pieces (a segmented variant's TexBuf / ImgBuf entry) is still its count's
    ///    bits, and a texel codec answer (Program::kTexelAnswer) changes nothing;
    ///  - numbered in emission order with one counter for the whole program: its stages in Program::stages order, and in each stage
    ///    the Define* order, texture buffers, image buffers, textures, images, each kind in its Info list's order. That is
    ///    build_descriptors' order too (texel_views of texture_buffer_descriptors, then image_buffer_descriptors, then the sampled
    ///    loop, then the storage-image loop, stage by stage);
    ///  - word w holds bits 32w .. 32w + 31, bit b of the program in word b / 32 at bit b % 32; a set bit: a real resource is bound
    ///    there, clear: a null dummy.
    /// Counted for every such element whatever the profile (counting emits nothing). presence: the elements so far, so after
    /// the last stage the program's bit count
    u32 presence{};
    /// (longshot, C0) Some stage read a presence bit (only with Profile::emulate_null_descriptors): Program::presence_words is then
    /// ceil(presence / 32), else 0 (no push range growth, no member)
    bool presence_read{};
};

} // namespace Shader::Backend
