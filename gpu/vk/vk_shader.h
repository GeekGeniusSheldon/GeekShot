// NVN2 programs as SPIR-V modules (vk_shader.cpp) and what the pipelines need of them.
#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "shader_recompiler/runtime_info.h"
#include "shader_recompiler/shader_info.h"

#include "vk_internal.h"
#include "vk_state.h"
#include "texel_codec.h"
#include "program_hooks.h"   // (longshot: program_hooks::Curve)

namespace mkwvk {

struct Stage {
    int nvn_stage = 0;   // 0 vertex, 1 fragment, 5 compute (what its banks are read for)
    VkShaderStageFlagBits vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
    VkShaderModule module = VK_NULL_HANDLE;
    Shader::Info info;
    std::vector<uint8_t> c1;   // its c1 constants (the code area's tail)
    // (longshot) its SPIR-V's OpPhi instructions (fallback_size_policy.h), noted where the SPIR-V is written to or read from the
    // program cache (vk_progcache.cpp), which every translated program passes. Not in vk_shader.cpp, whose bytes are part of
    // the translator's stamp: a change there translates every player's programs again
    mutable uint32_t phis = 0;
    mutable uint32_t calls = 0;   // (longshot) its OpFunctionCall instructions, noted with the phis (fallback_size_policy.h)
    // (longshot) where its SPIR-V is in longshot_programs.bin, and how many words (0: compressed or translated in this run, so
    // its module stays): once precompile_run has built its pipelines, its module can be let go on Linux and made again from the
    // file if play ever builds a new pipeline state variant for this program
    int64_t code_at = 0;
    uint64_t code_words = 0;
    // (longshot) its SPIR-V's hash (spirv_pack.h): the store's check when code_at is a place there, and what the program cache's
    // record_repeats compares; kept by program_cache_save for a stage translated this run, before the program is published
    mutable uint64_t code_hash_a = 0, code_hash_b = 0;
    // (longshot) the record it was read from (its payload's position and stored size): its head is checked before code_at is read
    // again (program_cache_complete_graphics). Here and not in Program, whose size is part of the translator's stamp
    int64_t record_at = 0;
    uint64_t record_size = 0;
    // (longshot) whether its SPIR-V has nothing that depends on the subgroup it runs in (fallback_lanes.h), noted with the phis
    mutable bool lane_free = false;
    // (longshot) whether its SPIR-V reads a storage buffer's length (OpArrayLength: spirv_lengths.h), noted with phis
    // above: 1, 0, or -1 while its SPIR-V has not been seen, a compute program read from the cache without its code until its first
    // dispatch reads it (program_cache_read_light). vk_draw.cpp layout_pushes, MoltenVK's set_for_lengths
    mutable int8_t array_length = -1;
    // (longshot) its SPIR-V's size in 32-bit words, noted with phis above: what a slow compile's line gives and the precompile's
    // order sorts by where Metal's compiler service compiles (precompile_handoff.h); 0 while its SPIR-V has not been seen
    mutable uint32_t words = 0;
    // (longshot, MetalScratch) with RX_VK_LMEM_LOG=1, its SPIR-V's Private and Function bytes a thread (private_memory.h), noted
    // with phis above; 0 with the switch unset or while its SPIR-V has not been seen. vk_draw.cpp names first binds by it
    mutable uint32_t private_bytes = 0;
    // (longshot, GiantCompile2) for SPIR-V of more than 100,000 words, its local memory's weight (private_memory.h
    // local_weight: the largest Private or Function array's access chains times its words), noted with phis above: the precompile
    // compiles a heavy one alone (heavy_compile). 0 for smaller modules, off macOS, and while its SPIR-V has not been seen
    mutable uint64_t local_weight = 0;
};

/// A texture handle the stage reads from a storage buffer: its handle program (Shader::Info::handle_programs, Eden's
/// recompiler) run over the stage's constant banks and storage buffers as the draw has them. element is the descriptor
/// array element it computes, for a program that gives one handle per element of a table (Shader::HandleOp::Index)
uint32_t stage_handle(const NvnState& s, const Stage& st, uint32_t program, uint32_t element = 0);
/// The handles of elements 0 .. count-1 of such a table (one shadow map per light, say), into out: stage_handle for each,
/// with the constant words and storage buffer addresses the program reads read once
/// (key: the program's, for the log line that names which programs a table's count cuts)
void stage_handles(const NvnState& s, const Stage& st, uint32_t program, uint32_t count, uint32_t* out, uint64_t key = 0);

/// (longshot) The descriptors a program variant binds as pieces (Shader::RuntimeInfo::segmented, by stage): the draw's demand
/// resolver finds a binding whose guest span lies in more than one device allocation (vk_memory.cpp segment domains). Made by
/// seg_sig: entries sorted by (stage, kind, desc), one per descriptor; hash 0 exactly when there are none (the plain variant)
struct SegSig {
    struct Entry {
        uint16_t stage = 0;   // (index in Program::stages)
        Shader::SegEntry e;
        auto operator<=>(const Entry&) const = default;
    };
    std::vector<Entry> entries;
    uint64_t hash = 0;
};
/// The signature of these entries: sorted, a descriptor named twice kept once with the most pieces asked, hashed
SegSig seg_sig(std::vector<SegSig::Entry> entries);
/// A segmented variant's Program::variant: its plain variant's (the answers' hash, 0 with none) mixed with the signature's, and the
/// top bit set; the plain variant's own for seg_hash 0. Pipelines are kept by key and variant, so the two never share one
uint64_t seg_variant(uint64_t plain_variant, uint64_t seg_hash);

/// A translated program variant: its stages, in descriptor order. The pipeline layout and pipelines made for it live
/// in vk_pipeline.cpp (keyed by key).
struct Program {
    uint64_t key = 0;
    bool compute = false, failed = false;
    std::atomic<bool> ready{false};   // translated (graphics programs are translated on a worker: vk_jobs.h)
    std::vector<Stage> stages;
    std::array<uint32_t, 3> workgroup{1, 1, 1};
    uint32_t shared_memory = 0;
    // made by vk_pipeline.cpp at first use
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::vector<VkDescriptorType> binding_types;   // by binding (what each descriptor write is)
    VkPipeline compute_pipeline = VK_NULL_HANDLE;
    // (the compute pipeline's build: 0 not started, 1 on a worker, 2 done (compute_pipeline made, or failed): vk_draw.cpp dispatch)
    std::atomic<int> compute_state{0};
    // (longshot) the optimizer's build of a compute_pipeline made without it first (Intel's one-at-a-time builds), bound in its
    // place once made: vk_draw.cpp compute_optimize. compute_pipeline stays for the session (a recording may hold it)
    std::atomic<VkPipeline> compute_optimized{VK_NULL_HANDLE};
    // (longshot) compute_pipeline was made without the optimizer before play (precompile_run, precompile_compute_quick): its first
    // dispatch queues compute_optimize. Not before: a first start makes every kept compute program's, most never dispatched
    std::atomic<bool> optimize_owed{false};
    mutable std::atomic<bool> dispatched{false};   // (longshot) noted in longshot_computes.bin (vk_draw.cpp compute_note)
    bool push = false;             // its set is pushed (VK_KHR_push_descriptor)
    VkShaderStageFlags push_stages = 0;
    bool uses_render_area = false;
    bool uses_push = true;   // (a stage reads the push constants: render area or rescaling)
    // (DrawBase) a vertex, tessellation or geometry stage reads the draw index: BuiltIn DrawIndex plus the u32 pushed at
    // DRAW_BASE_PUSH_OFFSET (emit_spirv.h), 0 but in a split indirect draw's later calls
    bool draw_base = false;
    // (C0; NullShader, L4, sets it from the EmitSPIRV Bindings; SegBind's ensure_layout and TexelDesc's push_constants read it) the
    // 32-bit words of presence bits its stages read from the push constants at PRESENCE_PUSH_OFFSET (88, emit_spirv.h):
    // ceil(Bindings::presence / 32) when a stage reads a bit (Bindings::presence_read), else 0. Nonzero only with
    // Profile::emulate_null_descriptors, which is Apple-only by the parent's gate: elsewhere it stays 0, and push ranges, uses_push
    // and SPIR-V are unchanged. SegBind: push range kPushSize + 4 * presence_words, uses_push |= presence_words != 0; TexelDesc:
    // DescWriter's presence words copied to offset 88. The program cache keeps it once NullShader bumps kProgramCacheFormat. (It
    // takes the 2 bytes of padding that were before fallback_topology: sizeof(Program), and the translator stamp's ABI word, unchanged)
    uint16_t presence_words = 0;
    bool mesh = false;              // task / mesh stages (VK_EXT_mesh_shader)
    std::shared_ptr<const program_hooks::Curve> curve;   // (longshot) a mod's CURVE hook it takes (vk_shader.cpp curve_for; in its key)
    // its fragment module has global illumination's term (vk_rt.h gi_patch_fragment): its layout has a set 1
    bool rt_gi = false;
    uint8_t rt_refl = 0;   // (the descriptor set of the traced reflection lookup, 0 none; not written to the program cache)
    // (the descriptor set of a mod's coat, vk_coat.h, 0 none; and how far a variant with it has come in since it was first drawn
    // with, coat_view.h kFades steps. Not written to the program cache; in the padding: sizeof(Program) unchanged)
    uint8_t coat_set = 0, coat_fade = 0;
    bool lit_made() const { return rt_gi || rt_refl || coat_set; }   // (a lit variant, vk_rt_lit.cpp)
    bool mesh_cap = false;   // (longshot, #1449: the mesh capture's patched copy, its set 1 vk_temporal.h's; not cached)
    bool wmma16_software = false;   // (kept network whose WMMA16 fit failed during translation: remembered on save, not serialized)
    std::atomic<uint8_t> lit_none{0};   // (the lit variants it cannot have, a bit for each set of them: not asked for again)
    // (its lit variants once made, by rows wanted (vk_rt_lit.cpp; 0: the last one with a mod's coat): a draw finds one without the variants' lock and table)
    std::atomic<Program*> rt_lit[4]{};
    // (longshot) the GPU has no mesh shaders: the task and mesh stages are compute pipelines, and a generated vertex
    // stage reads the records they write. Its stages are (task,) mesh, vertex, fragment.
    bool fallback = false;
    bool fallback_task = false;   // (a task stage before the mesh stage: its payloads are per mesh workgroup)
    VkPrimitiveTopology fallback_topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    uint32_t fallback_vertices_per_workgroup = 1;   // (max primitives x corners: the records of one mesh workgroup)
    uint32_t fallback_record_words = 1;             // (validity, then the vertex and primitive lines)
    uint32_t fallback_payload_words = 0;
    uint32_t fallback_task_threads = 1;             // (mesh workgroups one task workgroup may start)
    std::vector<VkPipeline> fallback_compute;       // (per stage: the mesh program's dispatches)
    // What the translator was told about the bound textures (when it asked: most texture instructions carry their
    // type themselves), by stage and texture descriptor: the variant stands while the textures still answer the same
    // (longshot) and, with texel codecs on (texel_codecs_on), each texel buffer descriptor's codec: desc | kTexelAnswer
    // indexes Info::texture_buffer_descriptors (image false) or Info::image_buffer_descriptors (image true), and type is its
    // Shader::TexelCodec (texel_plan's). The kinds share the record's layout, the program cache's and the pipeline state
    // list's, so both carry them as they are
    struct Answer {
        uint16_t stage, desc;
        uint8_t type;   // Shader::TextureType | 0x80 when the format is integer
        bool image = false;   // (longshot) a storage image descriptor's: only whether its format is integer
    };
    static constexpr uint16_t kTexelAnswer = 0x8000;   // (in desc: a texel buffer descriptor's codec)
    std::vector<Answer> answers;
    uint64_t variant = 0;   // (a hash of the answers: key alone names all the variants of these stages)
    mutable std::atomic<int64_t> wm_sig{-1};   // (longshot: what its write masks are made from, vk_draw.cpp program_wm_sig; -1: not asked yet)
    // (longshot) how many buffer, image and texel view descriptors its stages have, packed (draw_key.h desc_counts_pack); ~0: not counted yet
    mutable std::atomic<uint64_t> desc_counts{~0ull};
    mutable std::atomic<int8_t> ubo_delta_safe{-1};   // (-1: not computed, 0: false, 1: true; cached program_ubo_delta_safe)
    // (longshot) the translation's texture questions as answered, in the order asked: what makes this variant again with nothing
    // bound (the pipeline state list, vk_draw.cpp)
    std::vector<uint8_t> questions;
    uint64_t codes[4]{};   // (longshot) its stages' code keys: vertex (mesh), fragment, task, the header-only stage (the state list)
    // (longshot) a compute program read from the cache without its code (vk_progcache.cpp program_cache_read_light): where its
    // SPIR-V is in longshot_programs.bin, and how many words; 0 words: it has its module (program_cache_complete makes it)
    int64_t code_at = 0;
    uint64_t code_words = 0;
    // (longshot) its descriptors bound as pieces (seg_sig; program_segmented makes such a variant): empty in the plain variant,
    // which program_for and program_pick alone give. A segmented variant is never kept on disk (vk_progcache.cpp), in the pipe
    // notes or the compute notes; its variant is seg_variant's
    SegSig seg;
};

enum class ProgramKind { Graphics, Compute, Mesh };

/// The program variant for the bound state (translated at first use; null when it does not translate).
/// color_types: the attachments' Shader::AttributeType (Float / SignedInt / UnsignedInt), for the fragment outputs.
/// Graphics programs may come back not ready yet (translation queued): the draw leaves itself out or program_wait()s.
const Program* program_for(const NvnState& s, ProgramKind kind, const uint8_t color_types[8], bool actor_turf = false);
uint64_t compute_code_key(const NvnState& s);   // (longshot) the bound compute program's code key, 0: none
std::string program_textures(const NvnState& s, const Program& p);   // (longshot, for logs)
std::string program_code_keys(const NvnState& s);   // (longshot) " stage:key" for each of the bound program's codes
const Program* program_pick(const NvnState& s, ProgramKind kind, const uint8_t color_types[8], bool actor_turf = false);
void program_wait(const Program* p);
/// (longshot) The variant of plain (a ready program program_for gave for this state) whose descriptors seg names are bound as
/// pieces: found, or translated now on this thread, with plain's texture questions and answers, so that its stages' descriptors
/// are plain's (checked: a translation whose descriptors differ is failed and logged). The draw waits for it and never leaves it
/// out. &plain when seg is empty; null when it does not translate (a failed one stays failed: it is not translated again)
const Program* program_segmented(const NvnState& s, const Program& plain, const SegSig& seg, const uint8_t color_types[8]);
uint64_t program_cache_stamp();   // (what the kept programs and pipelines are good for)
bool pipelines_stamp_ok(uint64_t stamp);   // (a pipeline-side file of this translator, any program cache format up to this one)
/// (longshot) RX_VK_MESH_FB_LAYOUT, read once (mesh_mode.h mesh_rule::fb_layout): the compute fallback's record layout
uint32_t mesh_fallback_layout();
/// (computes: and every kept compute program. stop: asked before each record is read; once it says so, the records not read yet
/// go back in the list, read when first drawn)
size_t program_cache_load_some(const std::unordered_set<uint64_t>& wanted, const std::function<void(Program&)>& fn,
                               bool computes = true, bool fallbacks = false, const std::function<bool()>& stop = {});
/// The precompile of every shader of the game (longshot_shaders.bin, from builder/crates/build-assets/src/census.rs): how many programs it names, 0: none
size_t seed_open();
std::string seed_path();   // (longshot_shaders.bin, beside the game)
void seed_close();
/// Program i of the seed, translated and kept for the default state (null: kept already, or it does not translate); its modules are yours
std::unique_ptr<Program> seed_program(size_t i, int inputs = 0);
bool seed_is_compute(size_t i);
/// All includes every stock key. Alternate keys always have to be listed.
size_t seed_compute_warm_count(size_t i, bool (*stock)(uint64_t), bool (*selected)(uint64_t));
/// (longshot) Seed program i, a compute program, kept in longshot_programs.bin with every texture variant its questions can make (up
/// to cap variants); made is given each variant not kept before
struct SeedVariants {
    size_t variants = 0, questions = 0;
    bool kept = false, failed = false, capped = false;
};
/// With want_actor, only a selected actor variant of a turf pool producer, under its own program key.
/// On a refresh with a complete cache, require the driver's pipeline before keeping a new variant.
SeedVariants seed_compute(size_t i, size_t cap, const std::function<void(Program&)>& made,
                          const std::function<bool(uint64_t)>& want_actor = {},
                          const std::function<bool(Program&)>& before_save = {});
/// (longshot, the prediction: vk_predict.cpp) a kept graphics program variant as longshot_programs.bin has it: each stage's SPIR-V
struct KeptProgram {
    uint64_t key = 0, variant = 0;
    int64_t at = 0;   // (where its record is in the file: of two records of one variant, the later is the one kept)
    bool mesh = false;
    std::vector<std::pair<VkShaderStageFlagBits, std::vector<uint32_t>>> stages;
};
void program_cache_each(const std::function<void(const KeptProgram&)>& fn);   // (fn: on several threads at once, in no order)
/// (set, never cleared, by a record read on this thread whose module the driver did not make, short of memory: the preparation's
/// warm clears it before each borrow, and leaves no marker after one that set it. Not by a program that faulted the driver)
extern thread_local bool program_cache_module_missed;
void program_cache_borrow(uint64_t key, const std::function<void(Program&)>& fn);   // (made for fn, then let go; still kept)
void program_cache_borrow_all(uint64_t key, const std::function<void(std::vector<std::unique_ptr<Program>>&)>& fn);   // (every variant at once)
/// (longshot) A compute program read from the cache at its key's first pick has no code yet (vk_progcache.cpp
/// program_cache_load): its SPIR-V is read and its module made here, before the first use of the module (vk_draw.cpp dispatch).
/// True: it is whole (or was). False: its code did not read or made no module; it is marked failed
bool program_cache_complete(Program& p);
/// (longshot) The same without waiting for Intel's compiler gate on Windows (IntelDriverGate): while another thread holds it,
/// *busy is set, false comes back and the program is left as it was, its code still to read (a worker completes it)
bool program_cache_complete_ask(Program& p, bool* busy);
/// (longshot) The graphics stages of a program whose modules were let go after the precompile (program_cache_drop_modules):
/// remade from longshot_programs.bin before play builds a new pipeline variant for it
bool program_cache_complete_graphics(const Program& p);
/// (longshot) Lets go of the VkShaderModules of ready programs whose pipelines are built and whose stages can be remade from
/// longshot_programs.bin (or are compute stages that need no another pipeline); returns how many modules were destroyed
size_t program_cache_drop_modules();
/// (longshot) A graphics program the load at create just read (vk_programs.cpp load_work), every noted pipeline of its variant built
/// from the caches: its vertex and fragment modules let go now, as program_cache_drop_modules lets a precompiled one's go, where
/// every stage can be remade from longshot_programs.bin (program_cache_complete_graphics, on the worker that builds a new state
/// variant in play). Not a fallback program's, not one already let go under another program. Returns the modules destroyed
size_t program_cache_drop_loaded(Program& p);
/// (longshot) Whether the load at create lets its programs' modules go (RX_VK_DROP_LOADED_MODULES: 1 on, 0 off; on by default)
bool drop_loaded_modules_on();
/// (longshot) Modules made again for programs whose modules were let go (program_cache_complete_graphics), for the log
int64_t program_cache_remade();
/// (longshot) precompile_run built p's noted graphics pipelines before the title: program_cache_drop_modules may let its graphics
/// modules go (an un-noted program or variant keeps them for its first draw in play)
void program_cache_note_built(const Program& p);
/// (longshot) p's graphics modules were let go (program_cache_drop_modules) and not made again yet: no pipeline is built from it
/// until program_cache_complete_graphics has made them
bool program_modules_dropped(const Program& p);
/// (longshot) The programs of keys read in whole before play for a preparation step's own work, and used by nothing since (the
/// state lists', once their pipelines are noted: vk_draw.cpp state_list_prepare): let go, modules and layouts, their records
/// back in the program cache's list, so the game's create calls load them as at any later start. A mesh fallback or compute
/// program, and one whose record the list cannot name again, stays in memory (kept). code_bytes: the SPIR-V of the modules let
/// go, where their records say it
struct ProgramsGivenBack {
    size_t programs = 0, modules = 0, kept = 0;
    uint64_t code_bytes = 0;
};
ProgramsGivenBack program_cache_give_back(const std::unordered_set<uint64_t>& keys);
/// (longshot) Every kept graphics and mesh program's key, in the file's order, no record read; *loaded: the variants in memory already
std::vector<uint64_t> program_cache_keys(std::vector<Program*>* loaded);
const Program* program_find(uint64_t key, uint64_t variant);
/// (longshot) The pipeline state list's variants, the same on every GPU: the answers with their stages numbered without the mesh
/// fallback's generated vertex stage, and their hash (a graphics or native mesh program's: its own); a loaded variant by that hash
std::vector<Program::Answer> answers_portable(const Program& p);
std::vector<Program::Answer> answers_here(const Program& p, std::vector<Program::Answer> portable);   // (the inverse)
uint64_t answers_hash_of(const std::vector<Program::Answer>& answers);   // (a variant's: Program::variant)
uint64_t portable_variant(const Program& p);
const Program* program_find_portable(uint64_t key, uint64_t variant);
/// (longshot) The pipeline state list (vk_draw.cpp): a program by its stages' code keys (graphics: vertex, fragment; mesh: mesh,
/// fragment, task) and the vertex inputs and colour output types it was drawn with, from the seed (seed_open first): translated
/// and kept unless kept already (null then, or when it does not translate). *key_out: its key, 0 when a stage is not in the seed
std::unique_ptr<Program> seed_program_of(const uint64_t code[3], bool mesh, const uint32_t attributes[16], const uint8_t color_types[8],
                                         uint64_t* key_out);
/// (longshot) The same for a program variant made by other textures' answers: translated with the answers given in the order asked
/// (Program::questions) and taking those answers (Program::answers, numbered as answers_portable has them); kept in memory for the precompile, and in the program cache.
/// Null when a stage is not in the seed or it does not translate
const Program* seed_variant_of(const uint64_t code[3], bool mesh, const uint32_t attributes[16], const uint8_t color_types[8],
                               const std::vector<uint8_t>& questions, const std::vector<Program::Answer>& answers);
/// (longshot) The variant nothing bound makes (each texture as its instruction declares it), kept the same way: what a state list
/// record with variant 0 and no answers or questions stands for (one converted from records that hold no texture answers)
const Program* seed_plain_of(const uint64_t code[3], bool mesh, const uint32_t attributes[16], const uint8_t color_types[8]);
/// A second program for a portable state when the draw reads an actor grass pool or matches a curve patch.
const Program* seed_draw_variant(const Program& stock, const uint64_t code[3], bool mesh, const uint32_t attributes[16],
                                 const uint8_t color_types[8], const program_hooks::Table* hooks);
uint64_t turf_program_key(uint64_t stock_key, bool actor_turf);
/// (longshot) That variant if it is loaded and ready: every slot answering the type its instruction declares. Its own variant is
/// the hash of those answers, not 0, so program_find_portable(key, 0) does not find it (state_list_prepare looks here first)
const Program* program_find_plain(uint64_t key);
/// The NVN stages of the bound program, for logs (stage field of each control section)
void log_program_stages(const NvnState& s, const char* why);
Shader::AttributeType attribute_type_of(uint32_t vattr);
Shader::TextureType handle_texture_type(uint32_t handle);
/// not_translated: the failed less the networks left out on purpose (network_left_out, device_policy.h networks_left_out)
void shader_stats(int64_t* translated, int64_t* failed, int64_t* not_translated = nullptr);
/// (longshot) After the preparation's "N failed": a line for each "not translated" line's programs, all of them (those lines stop at 30)
void shader_fail_lines();
double shader_translate_ms();
/// (longshot) The time draws waited for a translation (program_pick's, in place; shader_translate_ms: every translation's,
/// the jobs' behind the game included)
double shader_translate_wait_ms();
void program_released(const nvn_prog* p);
/// (longshot) HOS_NVN_PROG_KEEP: at a program's release, on the game's thread, its stages' bytes if a recording may have bound
/// it (MkwVkHost::nvn_program_bound), read by MkwVkHost::nvn_gpu_snapshot, for the draws after the release (codes_of, cs_layout);
/// kept: a new entry (unread: its stages that did not read, which have no code); program_kept_drop, at a present, lets them go,
/// and their code by serial, once no live recording and no queue's state binds them (bound: a queue's state has it bound)
struct ProgramKept {
    bool kept = false;
    uint32_t unread = 0;
    size_t bytes = 0, now = 0;   // (now: the programs kept)
};
ProgramKept program_keep(const nvn_prog* p);
struct KeptDropped {
    size_t programs = 0, bytes = 0, now = 0;
};
KeptDropped program_kept_drop(bool (*bound)(uint64_t serial));
/// a kept program's control section (kControlSize bytes into ctl) of its stage of that type (5: compute): 1; 0 kept without
/// one; -1 not kept (the program's memory, then)
int kept_control(uint64_t serial, uint16_t stage, uint8_t* ctl);
/// (longshot) A guest program as the game makes it (nvnProgramSetShaders), before any draw (vk_programs.cpp): its stages' code keys
/// as Program::codes has them (vertex or mesh, fragment, task, the header-only stage; a compute program's stage in codes[0]),
/// read from the game's memory now and hashed, nothing lowered. ok: it has a stage a draw or dispatch can use
struct CreatedProgram {
    uint64_t codes[4]{};
    bool ok = false, compute = false, mesh = false;
    int stages = 0;
};
CreatedProgram program_created_read(const nvn_prog& prog);   // (the game's thread; kept by the program's serial)
/// The key program_pick will make for that program drawn with these vertex input formats and colour output types (a compute
/// program's: its stage's key); 0: no such serial was read
uint64_t program_created_key(uint64_t serial, const uint32_t vattr[16], const uint8_t color_types[8]);
void program_created_forget(uint64_t serial);
int64_t shader_translated();   // (programs translated so far, by any thread)
/// (longshot) Cached network-gate flags for `key` from `longshot_left_out_*.bin` (read under one lock in vk_shader.cpp)
struct ProgramUpscaleFlags {
    bool left_out = false;
    bool software = false;
};
ProgramUpscaleFlags program_upscale_flags(uint64_t key);
/// (longshot) Whether `key` is in this device's cached left-out network list (`longshot_left_out_*.bin`, vk_shader.cpp)
bool program_left_out_known(uint64_t key);
/// (longshot) Whether key's kept network runs the software multiplies for a failed WMMA16 fit, in this run or an earlier one (the same file)
bool program_software_known(uint64_t key);

/// (longshot) Texel codecs (texel_codec.h, reports/2026-11-14-texel-formats-design.md section 4) on this GPU: Profile::support_texel_codecs.
/// On macOS when the GPU's format query gives one of the formats a carrier codec reads no texel buffer view (MoltenVK 1.4.2:
/// R32G32B32_SFLOAT, R8G8B8_*, the 16-bit packed ones); off on every other system, whose SPIR-V and caches stay as they were.
/// RX_VK_TEXEL_CODECS=1 or 0 (a test, in the cache's stamp): on or off whatever the GPU
bool texel_codecs_on();
/// A format's bufferFeatures on this GPU, queried once a format (as vk_draw.cpp supported_vertex_format queries its vertex formats)
VkFormatFeatureFlags texel_buffer_features(VkFormat f);
/// The view and codec of a texel buffer descriptor whose bound texture has VkFormat native: texel_codec::plan with this GPU's
/// features and gate. storage: a storage texel buffer, its accesses declaring `declared` (Typeless: untyped). A variant's texel
/// answer is this plan's codec, so a descriptor bound by a variant still_valid keeps has its shader's codec. A descriptor array
/// (count > 1) has no codec: its views are native ones or zero views (texel_plan_native)
texel_codec::Plan texel_plan(VkFormat native, Shader::ImageFormat declared, bool storage);
/// The same for a descriptor whose shader has no codec (an array): the format's own view when it can be made, else a zero view
texel_codec::Plan texel_plan_native(VkFormat native, Shader::ImageFormat declared, bool storage);

} // namespace mkwvk
