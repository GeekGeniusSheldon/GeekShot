// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/common_types.h"

namespace Shader {

enum class Stage : u32;

struct Profile {
    u32 supported_spirv{0x00010000};
    bool unified_descriptor_binding{};
    bool support_descriptor_aliasing{};
    bool support_int8{};
    bool support_uniform_and_storage_buffer_8bit{};
    bool support_storage_buffer_8bit{};
    bool support_int16{};
    bool support_uniform_and_storage_buffer_16bit{};
    bool support_storage_buffer_16bit{};
    bool support_int64{};
    bool support_vertex_instance_id{};
    bool support_float_controls{};
    bool support_separate_denorm_behavior{};
    bool support_separate_rounding_mode{};
    bool support_fp16_denorm_preserve{};
    bool support_fp32_denorm_preserve{};
    bool support_fp16_denorm_flush{};
    bool support_fp32_denorm_flush{};
    bool support_fp16_signed_zero_nan_preserve{};
    bool support_fp32_signed_zero_nan_preserve{};
    bool support_fp64_signed_zero_nan_preserve{};
    bool support_explicit_workgroup_layout{};
    bool support_workgroup_layout_8bit_access{};
    bool support_workgroup_layout_16bit_access{};
    bool support_shader_quad_control{};
    bool support_quad_shuffles{};
    bool support_vote{};
    bool support_shuffle_relative{};
    u32 supported_subgroup_stages{0x7F};
    bool support_viewport_index_layer_non_geometry{};
    bool support_viewport_mask{};
    bool support_typeless_image_loads{};
    bool support_demote_to_helper_invocation{};
    bool support_int64_atomics{};
    /// (longshot) float adds to storage buffers as one OpAtomicFAddEXT (VK_EXT_shader_atomic_float's
    /// shaderBufferFloat32AtomicAdd), not a compare-exchange loop; with support_descriptor_aliasing only (an f32 view)
    bool support_float32_atomic_add{};
    /// (longshot) texel buffers may be read and written through codecs (RuntimeInfo::texel_codecs, texel_codec.h): the GPU cannot
    /// view some texel buffer format the renderer binds (its format query). Without it a codec is refused. Alone it changes no SPIR-V
    bool support_texel_codecs{};
    /// (longshot, C0) the device has no nullDescriptor and the renderer binds real dummies in its place (MoltenVK:
    /// reports/2026-11-14-null-descriptors-design.md): the back end guards direct storage accesses against OpArrayLength, and reads a
    /// presence bit (backend/bindings.h Bindings::presence, at emit_spirv.h PRESENCE_PUSH_OFFSET) before size and LOD queries and
    /// texel and storage-image accesses. Set by vk_shader.cpp make_profile on Apple only (the parent's gate; NullShader, L4); the
    /// translator stamp gets a word for it only when it is on. Off, nothing reads it: no new IDs, the same SPIR-V byte for byte
    bool emulate_null_descriptors{};
    /// (longshot, TexOrder) SPIRV-Cross (MoltenVK) prints an OpImageRead's result, and a read helper's call, where the value is first
    /// used, after the same invocation's later writes and atomics on that image (reports/2026-11-14-tex-order.md): the back end stores
    /// each storage image and image buffer read's result to a Private variable at the read and loads it back, and SPIRV-Cross prints
    /// a store where it stands. And Metal orders a thread's own read and later atomic on a texture_buffer only through a fence: the
    /// back end puts an image memory barrier right before each storage image and image buffer write and atomic, or its helper's call
    /// (TO-02). Set by vk_shader.cpp make_profile for MoltenVK and KosmicKrisp (whose Metal also returned a whole image buffer's read
    /// after a later atomic, TO-01 flag off: reports/2026-11-14-kosmickrisp.md); the translator stamp gets a word for it only when it
    /// is on. Off, nothing reads it: no new IDs, the same SPIR-V byte for byte
    bool materialize_image_reads{};
    bool support_shared_int64_atomics{};
    bool support_derivative_control{};
    bool support_geometry_shader_passthrough{};
    bool support_native_ndc{};
    bool support_gl_nv_gpu_shader_5{};
    bool support_gl_amd_gpu_shader_half_float{};
    bool support_gl_texture_shadow_lod{};
    bool support_gl_warp_intrinsics{};
    bool support_gl_variable_aoffi{};
    bool support_gl_sparse_textures{};
    bool support_gl_derivative_control{};
    bool support_scaled_attributes{};
    bool support_multi_viewport{};
    bool support_geometry_streams{};
    bool support_sampled_image_array_nonuniform_indexing{};
    bool support_storage_image_array_nonuniform_indexing{};
    bool support_uniform_texel_buffer_array_nonuniform_indexing{};
    bool support_storage_texel_buffer_array_nonuniform_indexing{};

    bool warp_size_potentially_larger_than_guest{};

    bool lower_left_origin_mode{};
    /// Fragment outputs have to be declared even if they are not written to avoid undefined values.
    /// See Ori and the Blind Forest's main menu for reference.
    bool need_declared_frag_colors{};
    /// Prevents fast math optimizations that may cause inaccuracies
    bool need_fastmath_off{};
    /// Some GPU vendors use a different rounding precision when calculating texture pixel
    /// coordinates with the 16.8 format in the ImageGather instruction than the Maxwell
    /// architecture. Applying an offset does fix this mismatching rounding behaviour.
    bool need_gather_subpixel_offset{};

    /// OpFClamp is broken and OpFMax + OpFMin should be used instead
    bool has_broken_spirv_clamp{};
    /// The Position builtin needs to be wrapped in a struct when used as an input
    bool has_broken_spirv_position_input{};
    /// Offset image operands with an unsigned type do not work
    bool has_broken_unsigned_image_offsets{};
    /// Signed instructions with unsigned data types are misinterpreted
    bool has_broken_signed_operations{};
    /// Float controls break when fp16 is enabled
    bool has_broken_fp16_float_controls{};
    /// Declaring fp32 denorm flush to zero miscompiles on some drivers
    bool has_broken_fp32_denorm_flush{};
    /// Dynamic vec4 indexing is broken on some OpenGL drivers
    bool has_gl_component_indexing_bug{};
    /// The precise type qualifier is broken in the fragment stage of some drivers
    bool has_gl_precise_bug{};
    /// Some drivers do not properly support floatBitsToUint when used on cbufs
    bool has_gl_cbuf_ftou_bug{};
    /// Some drivers poorly optimize boolean variable references
    bool has_gl_bool_ref_bug{};
    /// Ignores SPIR-V ordered vs unordered using GLSL semantics
    bool ignore_nan_fp_comparisons{};
    /// Some drivers have broken support for OpVectorExtractDynamic on subgroup mask inputs
    bool has_broken_spirv_subgroup_mask_vector_extract_dynamic{};
    bool has_broken_spirv_subgroup_shuffle{};
    bool has_broken_spirv_fragment_shuffle{};   // (Lichii #273: AMD's proprietary driver, fragment stages only)
    bool need_mesh_num_workgroups{};   // (RADV before Mesa 26.2.5: reserve mesh grid-size registers)
    /// (longshot) MoltenVK: Metal's compiler refuses source nesting more than 256 brackets, and SPIRV-Cross prints a value used
    /// once inside its user's expression, so a long chain of them failed a pipeline: EmitSPIRV bounds the nesting of the finished
    /// module (backend/spirv/msl_depth.h BoundForwardedDepth). Set by vk_shader.cpp make_profile on MoltenVK only; the translator
    /// stamp gets a word for it only when it is on. Off, nothing reads it: the same SPIR-V byte for byte
    bool bound_forwarded_depth{};
    /// (longshot) with bound_forwarded_depth: no value taken for a temporary (msl_depth.h), for a MoltenVK other than the one modeled
    bool bound_forwarded_conservative{};   // (and the scope bound MSL_SCOPE_LEVELS_CONSERVATIVE)
    /// (longshot, CompileGaps) MoltenVK: Metal's compiler refuses more than 256 braces open at once, and SPIRV-Cross prints every
    /// selection and loop construct as a scope of its own, so a function whose control flow nests 256 constructs deep failed a
    /// pipeline: EmitSPIRV moves constructs past half that into functions of their own, last (backend/spirv/msl_scope.h
    /// BoundScopeNesting). Set by vk_shader.cpp make_profile on MoltenVK only; the translator stamp gets a word for it only when
    /// it is on. Off, nothing reads it: the same SPIR-V byte for byte
    bool bound_scope_nesting{};
    /// (longshot, GmLoop) the global memory fallbacks search each storage buffer table in a loop over its entries (the table indexed by
    /// the loop's counter: shaderStorageBufferArrayDynamicIndexing), in every fallback function: the loads, stores and atomics that
    /// backend/spirv/mma_layout.h global_table_loop loops (Intel's), and the 8/16-bit stores' and float adds' that it leaves written
    /// out. A driver that inlines every function (SPIRV-Cross's MSL, Mesa's NIR) writes each fallback out at every global access, so
    /// a table of N entries costs N times its test there at each one (reports/2026-11-14-gm-loop.md). Set by vk_shader.cpp
    /// make_profile for MoltenVK and KosmicKrisp only; the translator stamp gets a word for it only when it is on. Off, nothing reads
    /// it: the same SPIR-V byte for byte
    bool search_tables_in_loops{};
    /// (longshot, LocalMemBuffer) local memory indexed at a computed word is zeroed by a loop at the start of main, not by an
    /// OpConstantNull initializer: SPIRV-Cross (MoltenVK) writes such an initializer out element by element, 362 KB of Metal source
    /// at 64 KiB a thread (reports/2026-11-14-local-mem-buffer.md). Local memory indexed only at constant words keeps its
    /// initializer (Metal can keep that array in registers). Set by vk_shader.cpp make_profile on MoltenVK only; the translator
    /// stamp gets a word for it only when it is on. Off, nothing reads it: the same SPIR-V byte for byte
    bool zero_local_memory_by_loop{};
    u32 max_subgroup_size{};

    u32 gl_max_compute_smem_size{};

    /// Maxwell and earlier nVidia architectures have broken robust support
    bool has_broken_robust{};

    u64 min_ssbo_alignment{};
    u32 max_user_clip_distances{};

    bool SupportsSubgroupStage(Stage stage) const {
        return (supported_subgroup_stages & (1u << static_cast<u32>(stage))) != 0;
    }
};

} // namespace Shader
