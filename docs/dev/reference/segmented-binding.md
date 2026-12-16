# Segmented binding: the consumers of SegMem

On MoltenVK one device allocation, and so one host import, is capped
(41,747,087,360 bytes on an M4 Max). SegMem (`gpu/vk/vk_memory.cpp`) imports a
connected guest span that one operation needs and that is larger than the cap as
disjoint, adjacent segments. Each segment is one memory, cut where
`gpu/vk/span_segments.h`'s planner puts the cuts. A view inside one segment binds
as any other. A view across a cut is never one memory: `gpu_buffer_bind` and
`gpu_buffer` return it empty, and the consumer binds it piece by piece instead.
This page is about those consumers. They are four lanes, which code in parallel
against one frozen contract.

## The gate

Every new behaviour of the four lanes is gated to Apple (MoltenVK). On Windows
and Linux, behaviour, descriptor layouts, push ranges and SPIR-V stay byte for
byte what they are. That is the parent's decision for the owner's away time. The
changes that would reach every platform (the consumer plan's section 9, O1 to O7:
a feature gate instead of Apple, a default sampler, uniform reads past the bound
range, null substitutes elsewhere, native texel truncation elsewhere) wait for the
owner. Apple gets the full behaviour, including piece arrays for native texel views
over `maxTexelBufferElements`.

The segmented paths are Apple-only by construction. A domain is made only under
alias isolation (`memory_admission_on()`, macOS), so off it `gpu_span_any()` is
false for the whole run and every consumer stays on its single path. New Apple-only
code uses `#if defined(__APPLE__)`, the only spelling.

## The contract (C0)

C0 is one inert commit: declarations, stubs, fields and constants only. No SPIR-V,
layout or push range changes, and no new work while no domain exists.
`sizeof(Program)` is unchanged too, because `presence_words` sits in what was
padding. The doc comments at each declaration are the contract; the dated report
`reports/2026-11-14-seg-contract.md` (outside the repository) copies the final
signatures.

- `gpu/vk/vk_internal.h`, SegMem's consumer interface:
  - `gpu_span_any()`: is any domain live? This is the first test of every consumer.
    A relaxed count stored in `seg_commit`. Domains are kept for the run, so once
    true it stays true.
  - `gpu_span_bind` and `gpu_span` (the `gpu_buffer` flavour: import buffers, no
    written marks, no mirror).
  - Every piece's `guest` is the translated guest address. Its `address` is its
    buffer's device address: the import's, or the mirror's when the binding is the
    mirror; 0 only where `bufferDeviceAddress` is off.
  - Staleness: `cut_gen` keys piece counts; `cut_gen` plus `gpu_bind_stamp()`
    (`SpanLayout::bind_stamp`) key piece buffers. A segment can be imported again
    with its cuts kept.
  - `span_unused_piece`: returns `{null_storage, 0, 1}` (a 1-byte storage range has
    `OpArrayLength` 0 in every view the emitter measures). SegBind sets it.
  - The SegArena: `SegArenaRef`, `seg_arena_take`, `seg_gather` and `seg_scatter`,
    the current recording's gather buffer. An empty ref means no room, and the
    caller reports it loudly.
- `gpu/vk/vk_texture.h`: `texel_view_pieces` and `texel_piece_views`, the texel
  piece views.
- `gpu/vk/vk_shader.h`: `Program::presence_words`.
- The back end:
  - `emit_spirv.h`: `PRESENCE_PUSH_OFFSET` (88).
  - `profile.h`: `Profile::emulate_null_descriptors`.
  - `backend/bindings.h`: `Bindings::presence` and `presence_read`, with the bit
    numbering rule, which the emitter and the descriptor writer both follow.
- `tests/test_span_segments.py` (with `tests/span_segments_test.cpp`) checks the
  segment planner against brute force: the cuts, their cost and the guest window.

Each lane writes only under its own heading below. Integration order: SegBind before or with
SegXfer (the arena's bodies), TexelDesc before or with NullShader (the presence
push), and all four in one release with the segmented shader and texel codec
commits (one program cache rebuild).

## SegBind (L1)

All of it is in `gpu/vk/vk_draw.cpp`. Off Apple nothing runs: `gpu_span_any()` is
false, every program's `seg` is empty and `presence_words` is 0, so writes,
layouts, push ranges and recorded commands are byte for byte as before. There
`gpu_span_any()` and `memory_admission_on()` are constants (`gpu/vk/mac_paths.h`),
so the Windows and Linux builds leave these paths out.

**Variant selection.** After the admission seam, `draw()` and `dispatch()` build
`seg_sig_of`: each storage buffer whose bytes, as `build_descriptors` binds them,
lie across a cut (with the pieces `gpu_span_pieces` gives; a table's: the most any
entry needs; a wide binding's too), and each count-1 texel buffer TexelDesc's
`texel_view_pieces` cuts. On Apple the texel part runs on every operation (a view
past `maxTexelBufferElements` is cut with no domain); the storage part only while a
domain exists. A non-empty signature draws with `program_segmented`'s variant: its
layout made, its pipeline made and always waited for (never the skip rule), a
compute variant compiled synchronously. A variant that does not translate or
compile, or a descriptor in more than 255 pieces, leaves the operation out, logged
and counted (`segmented variant not translated`), never drawn with the plain one.
The plain program's pipeline is still asked for before the seam (plan R1a).

**Layout and counts.** `seg_layout_count`: a segmented single storage or texel
buffer has P descriptors, a table count × P (entry k's piece j at k·P + j). The
set layout, `build_descriptors`' counts and the kept `desc_counts` use it. The push
range is `kPushSize + 4 * presence_words`, and a program with presence words
always pushes.

**Storage piece arrays.** In the storage loop of `build_descriptors`, a segmented
entry whose range straddles takes `gpu_span_bind`, never the shrink loop. When its
pieces do not all bind, the longest run of whole pieces from piece 0 that does
binds (the prefix rule). Piece 0 sits at the storage-aligned base, later pieces at
offset 0; slots past the real pieces, and every slot of an unbound entry, take
`span_unused_piece` (`{null_storage, 0, 1}`). The written head, `memory_protect_gpu`,
`memory_note_gpu_write` and `memory_stamp_gpu` are done per piece; a wide binding
across a cut becomes pieces from the same first one. An entry in more pieces than
the variant holds, or one needing an unused slot while the hook is null, writes
nothing and leaves the operation out (`seg_lost`).

**Zero-length storage and nulls (Apple, no `nullDescriptor`).** `null_storage` is a
64 KiB STORAGE-only buffer of zeros made with `zero_buffer` in
`draw_begin_recording`, which also sets `span_unused_piece`. An unbound storage
descriptor and a failed miss log bind it with a 1-byte range; `zero_buffer` loses
STORAGE usage on Apple. An unbound or unfilled uniform buffer binds 64 KiB of
`zero_buffer` (`null_ubo`). Elsewhere: `{zero_buffer, 0, 16}` and
`VK_NULL_HANDLE` as before.

**Gathers.** Whatever a reader needs in one buffer is copied piece by piece into
the recording's arena and bound there:
- a uniform buffer across a cut (`uniform_range`, at
  `minUniformBufferOffsetAlignment`), queued in the thread's `SegBuild` by the
  build;
- in `draw()`, at the pre-pass point (after the mesh-args rewrite, before the mesh
  fallback): a vertex stream (its size; one bound whole: to its pool's end,
  clipped to the domain), direct indices (count × unit), an indexed indirect draw's
  whole index extent (`index_extent`, also its admission demand: plan O9), indirect
  records (max × stride) and a native mesh draw's records;
- in `dispatch()`, after the build: a 12-byte indirect grid.

They are recorded outside any pass between two full barriers (one pass break per
draw that gathers; counter `st_seg_gather_breaks`). A count word is 4 bytes on a
4-byte boundary and read in place; one across a cut leaves the draw out. The
mesh-args rewrite copies each 4-byte word from the piece holding it
(`seg_copy_regions`). Gathered refs are the draw's own: never in `kept_vb`,
`vertex_set` or `last_ib`.

**Descriptor reuse.** A set holding a gathered snapshot is never reused; one over
pieces only while `gpu_bind_stamp()` is what it was made at. A draw that reuses
its descriptors drops whatever an earlier build that went no further queued or
refused.

**The arena.** Per recording slot (`RecordingRes::arenas`, the thread's `cur`, no
lock): device-local, every usage of the contract plus device address, the first
buffer 4 MiB at the first take, then twice the last or the size asked, each growth
logged and counted. Reset at the slot's reuse; the grown buffers go back after 120
recordings of the slot that stayed in the first, as the streams do. A take that
cannot be met (`st_seg_arena_full`) leaves its operation out, loudly. A WHOLE
vertex stream or an index extent can be large (up to the domain), so this is a
real limit of memory, never a cap (plan R1b).

**Notes.** `pipeline_note` and the compute notes skip a variant with
`seg.hash != 0`: segmented variants are never in the notes or the pipeline state
list, and never predicted.

**Known costs and limits.** The signature takes the span-layout lock per storage
descriptor while a domain exists, and resolves each texel descriptor on Apple
(plan R1e; caching by program, `bind_gen` and `cut_gen` is a measured follow-up). A
stream bound whole demands its gather's bytes only while a domain exists, so the
draw that makes the domain is left out once. A segmented variant's
`Stage::array_length` is never noted; its storage arrays get sets through
`set_for_tables` (count > 1).

Checks: `tests/test_seg_notes.py` (a segmented variant is never noted) and
`tests/test_seg_shader.py` (with `tests/seg_shader_ir.cpp`: descriptors in pieces
through the real back end, run on the CPU and checked by spirv-val). GPU evidence: the SegBindProbe packet (arms SB1 to SB5; SB0
is NullRangeProbe's), outside the repository.

## SegXfer (L2)

Scope: replay writes, copies and fills (`gpu_write`, `NOP_COPY_B2B`,
`NOP_CLEAR_BUF`); B2T and T2B (`vk_xfer.cpp`); the GPU unswizzle's source
(`upload_unswizzle_gpu`, through `gpu_span`); and the side readers:
- the temporal actor;
- the diagnostic copies;
- the mesh-indirect convert;
- the mesh fallback's indirect input.

Gathers and scatters go through the SegArena. Sites: `SITES_XFER`.

Every path below starts in the failure branch of the consumer's own
`gpu_buffer_bind` (or `gpu_buffer`) and tests `gpu_span_any()` first, so with no
domain each consumer records exactly what it did before. The arithmetic (a range's
parts per piece, a copy's regions between two piece lists, a texel block's
offset) is in `gpu/vk/span_xfer.h`, pure and tested exhaustively.

| Consumer | Across a cut |
|---|---|
| `gpu_write` (the stream's writes, `NOP_UPDATE_UB`'s flush, event signals) | Each 64 KiB chunk as one `vkCmdUpdateBuffer` per piece. A piece that is not 4-aligned, or a piece in no import, sends the chunk to the CPU, as an unaligned or unbound chunk always went. |
| `NOP_COPY_B2B` | The side across a cut is bound per piece, the other as its one piece. The copy is split wherever either side's piece ends, with one `vkCmdCopyBuffer` per (source buffer, destination buffer) pair, and the destination is stamped as before. A copy whose sides each lie in one memory is unchanged, overlap included. |
| `NOP_CLEAR_BUF` | One `vkCmdFillBuffer` per piece. The in-stream CPU write of small clears is unchanged, and so is the CPU path for unaligned clears. |
| B2T, T2B (`copy_b2t`) | `buffer_side` binds the pieces. The span is gathered into the arena first: a B2T's source bytes, or a T2B's current bytes, so that row padding keeps them. The image is copied from or to the arena, with `bufferOffset` re-based to a multiple of the texel block (12-byte texels included). A T2B then scatters every byte back and is stamped and noted over the span. |
| GPU unswizzle (`upload_unswizzle_gpu`) | The source pieces (`gpu_span`, so no written marks) are gathered into the arena at the storage offset alignment, in the upload command buffer ahead of the dispatches. The descriptors then read the arena. |
| Temporal actor (`actor_motion`) | Bones and origin: one copy per piece into the pose buffer. Vertices and indices: an arena gather, read through the arena's device address. All recorded before the actor pass opens. |
| Frame dump, `StatsQuery` (`copy_watch`, `gpu_dump`, `copy_args`) | One copy, or one dump, per piece. |
| Mesh-indirect convert | Each record's count word is copied from the piece that holds it, with one `vkCmdCopyBuffer` per piece. |
| Mesh fallback's indirect input (8 bytes) | An arena gather, recorded once the pass has ended and before the barrier ahead of the dispatches. The shader is given the arena's address. |

**Refusals are loud.** When the arena has no room, the copy, draw or upload is
not recorded. Instead it is logged at error level and counted (the first 16, then
every 1000th). Nothing is bound in its place. The one exception is the GPU
unswizzle: that texture then goes the CPU's way, as every texture the GPU
unswizzle does not take always has. Until SegBind lands, the arena is C0's stub,
so every one of these refuses.

## TexelDesc (L3)

Scope: the renderer's half of the texel codecs (views of the carrier format,
whole-texel ranges, zero views); the texel piece views (`texel_view_pieces`,
`texel_piece_views`, through `gpu_span`); the null dummies by view type and format
class, and the null samplers (`null_dummies.h`, `make_dummies`); and the presence
words, written per the numbering rule and pushed at offset 88. Sites:
`SITES_TEXEL`.

What it does (all of it Apple-gated where it is new, by the parent's rule):
- **Views.** `texel_buffer_view(t, v, storage, plan)` binds `plan.view` over the
  texture's bytes: the format's own, an alias (D16, D32F, S8), a typed access's
  declared format, or a carrier (R8, R16, R32 UINT, k elements a texel). The range
  is whole texels, at most `maxTexelBufferElements` of the view's elements.
  `plan.zero` gives a cached 16-byte view over zeros. The key stays
  `(format, offset, range)` with the backing. With codecs off, nothing changes.
- **Pieces.** `texel_view_pieces` counts as `texel_piece_views` cuts: at a domain's
  cuts (`span_segments::texel_pieces`, in view elements) and at runs of at most
  `maxTexelBufferElements` on Apple, even with no domain (an over-long view). The
  count can pass 255; SegBind then refuses the variant loudly.
  - Each piece view sits on its segment's buffer, in the same cache.
  - A seam (a native 3- or 12-byte texel a cut splits, codecs off only) is refused
    loudly, as is a written seam. The whole element is then absent.
- **Stand-ins.** These exist only where `null_dummies_on()`: Apple without
  nullDescriptor. An absent texel element gets the zero view of the format its
  variant's shader declares (from its texel answer), every slot of it. Sampled
  and storage images get 1x1 zero images by view type and class or format. A
  stand-in element samples through the null samplers (nearest, clamp to edge,
  LOD 0; NEVER for a depth one). A real view whose sampler failed takes the
  default sampler. Elsewhere a failed descriptor stays `VK_NULL_HANDLE`, byte for
  byte as before.
- **Presence.** `DescWriter::presence` holds one bit per element of the four
  kinds, in build order: set for a real resource, clear for a stand-in, including
  a zero plan on a bound slot. A graphics build's words are kept per thread, so a
  dispatch in between leaves them alone. `push_presence` pushes
  `Program::presence_words` of them at offset 88, after the 88-byte push.

Checks: `tests/test_texel_views_plan.py` (the lambda's plans, zero formats, pieces, the
emitted modules), `test_null_dummies.py` (the tables and `null_dummies_make`),
`test_null_descriptors.py` (stand-ins, bits, B2 identity, `presence-map.json`) and
`test_null_layout_push.py` (the push). Probe: `reports/TexelDescProbe-files/`.

## NullShader (L4)

Scope: the back end's half of the null-descriptor design:
- direct storage accesses guarded against `OpArrayLength`;
- presence-bit reads before size and LOD queries and before texel and
  storage-image accesses;
- the segmented helpers' last piece made conditional;
- `Profile::emulate_null_descriptors`, set in `make_profile` on Apple only, with
  its translator stamp word;
- `Program::presence_words` set from the emitted `Bindings`;
- `presence_words` kept by the program cache.

With the profile bit off, every module stays byte for byte as it is
(`tests/test_seg_shader.py --base-tree`).

How it is done (`backend/spirv`):
- A direct load is guarded inline: `index < length`, where `length` is the
  descriptor's U32 view's `OpArrayLength` shifted to the view's elements; the
  element read is index 0 when out, and its value selected away. A store, a
  compare-exchange loop or an atomic goes through a DontInline `null_ssbo*`
  helper (the segmented helpers' mechanism, one piece), which does nothing and
  returns 0 when out. The miss log's counter and pairs are guarded the same way.
- Segmented helpers measure every piece by the U32 view, the last one too: past
  it, nothing. A 1-byte dummy is 0 in every view, an 8-bit one too.
- Presence bits: `DefinePresence` numbers every element whatever the profile
  (`Bindings::presence`) and, with the bit on, sizes the stage's member from the
  instructions that read one. The member sits in `ResolutionInfo`, or in
  `RenderAreaInfo` for a stage that has that block (one push block a stage). Its
  length, and the rescaling arrays' with the bit on, are S32 constants: types of
  their own, so no Function or Workgroup array of as many words gets their
  `ArrayStride` (VUID-StandaloneSpirv-None-10684).
- Readers: size and LOD queries, texture buffer fetches, image buffer and
  storage image reads (clear: 0, the coordinate clamped), writes and atomics
  (clear: nothing, through `null_img*` / `null_imgbuf*` helpers or the codec
  write's extra parameter). Image buffer accesses are bounded by their size too.
- `Program::presence_words` = `ceil(presence / 32)` when a stage reads a bit;
  more than the push constants hold fails the program loudly.
- The storage guard adds `OpArrayLength` to every program with a direct storage
  access: on MoltenVK those programs get a descriptor set through MvkPush's
  `set_for_lengths`, because pushed lengths read 0 there.
- Known gap, before NullShader and on every platform: `DefineImages` and
  `DefineImageBuffers` declare one image whatever the descriptor's `count`
  (texture buffers refuse a count above 1, textures declare arrays), while
  `Image()` indexes the variable for a count above 1: such a module fails
  spirv-val ("OpAccessChain reached non-composite type"). The `null_img*` /
  `null_imgbuf*` helpers take the element the same way, so they share the gap;
  declaring those arrays changes every platform's SPIR-V and is the owner's call.

## TexOrder

SPIRV-Cross (MoltenVK 1.4.2's pin, `6c09849f`) prints an `OpImageRead`'s result, and a
pure read helper's call such as `seg_imgbuf*_read`, where the value is first used. It
does not order that read against the same invocation's later writes and atomics on the
same image. So in MSL the read can run after them and return the later value.
TexOrder's TO-01 probe proved this on the GPU for LS's plain output, with and without
the NullShader bit (`reports/2026-11-14-tex-order.md`).

- `Profile::materialize_image_reads`: `make_profile` sets it on Apple for MoltenVK and
  KosmicKrisp, and it gets the translator stamp word "rord". KosmicKrisp has no
  SPIRV-Cross, but TO-01 with the flag off on it read a whole image buffer after the
  same invocation's later atomic (128 of 128 lanes), as TO-02 saw Metal do; with the flag
  every case read before (`reports/2026-11-14-kosmickrisp.md`).
- With the flag, `emit_spirv_image.cpp`'s `InPlace` stores every storage image and
  image buffer read's result to a Private variable at the read and loads it back. That
  covers the plain read, the segmented read helper's call and a carrier codec's element
  reads. SPIRV-Cross prints a store where it stands.
- The variable is Private because a Function variable must lead its function's first
  block, and the read is mid-body. On SPIR-V 1.4 and later it is in the entry point's
  interface.
- With the flag, `OrderImageWrite` also puts an image memory barrier (`ImageMemory |
  AcquireRelease`, Device scope) right before each storage image and image buffer write
  and atomic, or before the call of the helper doing it. TO-02 showed that a
  `texture_buffer` read stored before a native atomic on the same texel can still return
  the atomic's result: Metal orders a thread's own texture accesses only through a fence,
  and SPIRV-Cross prints `fence()` only before reads. SPIRV-Cross prints this barrier as
  `atomic_thread_fence(mem_flags::mem_texture, memory_order_seq_cst,
  thread_scope_device)`. TO-03 measures whether Workgroup scope is enough.
- With the flag off, every module stays byte for byte as it is
  (`tests/test_seg_shader.py --base-tree`).
- The fixture's `order-*` modules check that every read and read helper call is stored at
  once, and that every image write, image atomic and write helper call has the barrier
  before it in its block. They also check that their CPU runs equal the modules without
  the flag.
- `tests/spirv_run.h` runs Private variables, fresh for each invocation, and treats
  `OpMemoryBarrier` as a no-op.
