// NVN2 programs to SPIR-V with Eden's shader recompiler (gpu/vk/eden). A stage's package is its control section
// (guest memory, 0xd8 bytes: magic 0x98761234, code length +0x38, c1 constants +0x40..+0x44, stage +0x56, workgroup
// size +0x58) and its code area (GPU memory: a graphics stage's 128-byte header, then the Ampere instructions, then
// the c1 constants). The instructions are lowered to Maxwell (frontend/ampere) and translated like any Maxwell
// program, its questions answered from the NVN state: c0 / c2 from the driver banks, c1 from the code area, user
// uniform buffers (c3-c18: slots 0-15) from guest memory, texture types from the registered textures. As the WebGPU
// renderer's gpu/render/rx_shader.cpp does for suyu's recompiler, whose comments say more.
//
// A program's stages are emitted with one Backend::Bindings, so their descriptors share one set in Eden's order
// (per stage: uniform buffers, storage buffers, texture buffers, image buffers, textures, images), which
// vk_pipeline.cpp lays out from the stages' Info the same way.
#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#endif
#if defined(__APPLE__)
extern char** environ;   // (translator_stamp's _environ: Darwin's <unistd.h> declares none, as in vk_menu.cpp)
#endif
#include <io.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <stdexcept>
#include <cstdio>
#include <functional>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <unordered_set>
#include <unordered_map>
#include <vector>

#include "vk_new.h"   // (NewNothrow)
#include "game_upscale_policy.h"   // (key_kept, network_left_out)
#include "settings/sim_turf.h"
#include "shader_recompiler/backend/spirv/mma_layout.h"
#include "shader_recompiler/ir_opt/passes.h"
#include "shader_recompiler/ir_opt/fragment_output_guard.h"
#include "shader_recompiler/ir_opt/sim_turf_pool_pass.h"
#include "shader_recompiler/ir_opt/curve_pass.h"
#include "shader_recompiler/ir_opt/lens_eye_pass.h"
#include "shader_recompiler/ir_opt/water_volume_pass.h"
#include "vk_program_hooks.h"   // (longshot: the mods' CURVE hooks, program_hooks_now)
#include "shader_recompiler/backend/bindings.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/backend/spirv/msl_scope.h"   // (CompileGaps: scope_bound, logged where a program is kept)
#include "shader_recompiler/environment.h"
#include "shader_recompiler/exception.h"
#include "shader_recompiler/frontend/ampere/lower_to_maxwell.h"
#include "shader_recompiler/frontend/ampere/program_address_map.h"
#include "shader_recompiler/frontend/ampere/program_capture.h"
#include "shader_recompiler/frontend/ir/program.h"
#include "shader_recompiler/frontend/maxwell/control_flow.h"
#include "shader_recompiler/frontend/maxwell/translate_program.h"
#include "shader_recompiler/host_translate_info.h"
#include "shader_recompiler/object_pool.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/program_header.h"
#include "shader_recompiler/runtime_info.h"

#include "vk_paths.h"
#include "vk_internal.h"
#include "flat_map.h"
#include "vk_jobs.h"
#include "vk_draw.h"
#include "vk_progcache.h"
#include "spirv_profile.h"
#include "settings/options.h"
#include "setting_text.h"   // (setting_choice: global_table_loop as RX_VK_GM_LOOP's text)
#include "switches.h"   // (find_gone: a removed switch is none of the stamp's)

// (EvilOOT, RX_VK_PTR_DIAG) the pointer pass's counts for this thread's translations
// (global_memory_to_storage_buffer_pass.cpp, declared by hand so no Eden header changes)
namespace Shader::Optimization {
struct PointerDiag {
    uint32_t tracked, fallback, fallback_table, mixed, split, fallback_split;
};
extern thread_local PointerDiag g_pointer_diag;
// (collect_shader_info_pass.cpp: NVN2 compute's storage buffer table for the program translated on this thread, and
// where its c0 layout ends: a pointer table at 0x880 when it ends before)
extern thread_local uint32_t g_nvn2_compute_ssbo_base;
extern thread_local uint32_t g_nvn2_compute_ssbo_count;
extern thread_local uint32_t g_nvn2_compute_layout_end;
extern thread_local bool g_nvn2_miss_log_this;
extern thread_local bool g_all_global_this;
extern thread_local bool g_gm_port_this;
}
namespace mkwvk {
struct NvnState;
uint32_t compute_ssbo_table(const NvnState& s, uint32_t* count, uint32_t* layout_end);   // (vk_bank.cpp)
void cs_layout_forget(uint64_t serial);   // (vk_bank.cpp)
bool seed_cs_buffer_word(uint32_t offset);   // (vk_bank.cpp)
bool key_listed(const char* hex, const char* var);   // (below)
// (longshot) Why a movie upscaler's network is not translated on a card that cannot run it as the console does: a trace line, not a failure
constexpr char network_left_out[] = "a network left out on this card";

// (longshot) A network program that this card leaves out is remembered by key in the game's
// cache: the first run pays its translation once, later runs do not translate it to throw it
// away again. The preparation can fill this too. No key is hardcoded; any program that fails
// with network_left_out is recorded.
static std::mutex left_out_mu;
static std::mutex left_out_io_mu;
static std::unordered_set<uint64_t> left_out_keys;
static std::unordered_set<uint64_t> wmma16_fit_checked;
static bool left_out_loaded = false;
static std::string left_out_path();
static FILE* left_out_open(const std::string& path, bool append) {
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, nullptr, 0);
    if (!n) return nullptr;
    std::wstring wide(n, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, wide.data(), n)) return nullptr;
    return _wfopen(wide.c_str(), append ? L"ab" : L"rb");
#else
    return fopen(path.c_str(), append ? "ab" : "rb");
#endif
}
static void left_out_load() {
    if (left_out_loaded) return;
    left_out_loaded = true;
    if (FILE* f = left_out_open(left_out_path(), false)) {
        uint64_t k = 0;
        while (fread(&k, sizeof k, 1, f) == 1) left_out_keys.insert(k);
        fclose(f);
    }
}
static bool left_out_known(uint64_t key) {
    std::lock_guard<std::mutex> lk(left_out_mu);
    left_out_load();
    return left_out_keys.count(key) != 0;
}
ProgramUpscaleFlags program_upscale_flags(uint64_t key) {
    if (!dev.coopmat_ready.load(std::memory_order_acquire) || !dev.device || !dev.props.vendorID || !host) return {};
    std::lock_guard<std::mutex> lk(left_out_mu);
    left_out_load();
    return {left_out_keys.count(key) != 0, left_out_keys.count(~key) != 0};
}
bool program_left_out_known(uint64_t key) {
    if (!dev.coopmat_ready.load(std::memory_order_acquire) || !dev.device || !dev.props.vendorID || !host) return false;
    return left_out_known(key);
}
static void left_out_remember(uint64_t key) {
    std::string path;
    {
        std::lock_guard<std::mutex> lk(left_out_mu);
        left_out_load();
        if (!left_out_keys.insert(key).second) return;
        path = left_out_path();
    }
    std::lock_guard<std::mutex> io_lk(left_out_io_mu);
    if (FILE* f = left_out_open(path, true)) {
        fwrite(&key, sizeof key, 1, f);
        fclose(f);
    }
}
// (a kept network whose WMMA16 fit failed runs the software multiplies, and its program is cached like any other: a cache hit does not
// pass the fit check again, so its key is remembered in this file as its complement, apart from the keys left out; if the key file
// is absent for a seeded cache, program_note_loaded() checks compute cooperative-matrix programs once on cache load against Wmma16Fits)
bool program_software_known(uint64_t key) {
    if (!dev.coopmat_ready.load(std::memory_order_acquire) || !dev.device || !dev.props.vendorID || !host) return false;
    return left_out_known(~key);
}
static void software_remember(uint64_t key) { left_out_remember(~key); }
}
namespace {
bool ptr_diag_on() {
    static const bool on = getenv("RX_VK_PTR_DIAG") && atoi(getenv("RX_VK_PTR_DIAG")) != 0;
    return on;
}
void ptr_diag_reset() { Shader::Optimization::g_pointer_diag = {}; }
/// One line a program whose global memory accesses are not all plain constant buffer pointers
void ptr_diag_log(uint64_t key, const char* kind) {
    if (!ptr_diag_on()) return;
    const auto& d = Shader::Optimization::g_pointer_diag;
    if (!d.fallback && !d.mixed && !d.split) return;
    mkwvk::logf("vk: pointers %s %016llx: %u bound (%u with memory in the address, %u SPLIT), %u run-time search (%u through a table, "
         "%u split)",
         kind, (unsigned long long)key, d.tracked, d.mixed, d.split, d.fallback, d.fallback_table, d.fallback_split);
}
} // namespace
#include "vk_shader.h"
#include "mesh_mode.h"
#ifndef LONGSHOT_ENV_H   // (env_on: the switches' one rule)
#include "longshot_env.h"
#endif

namespace mkwvk {
namespace {

constexpr uint32_t kControlMagic = 0x98761234;
constexpr uint32_t kControlSize = 0xd8;
constexpr uint32_t kAmpereHeader = 128;

uint64_t hash_bytes(const void* p, size_t n, uint64_t h = 0xcbf29ce484222325ull) {
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001b3ull;
    return h;
}

/// A stage's package, read from guest memory and lowered to Maxwell
struct Code {
    int stage = -1;   // NVN stage: 0 vertex, 1 fragment, 5 compute
    uint64_t key = 0;
    std::vector<uint64_t> code;   // header (0x50 bytes, zeros for compute), Maxwell instructions, native address map
    std::vector<uint8_t> c1;
    uint32_t local[3]{};
    uint32_t shared_memory = 0;   // compute: bytes from the NVN2 control section (+0x64; klimovich008's PR 91)
    // (longshot) compute: local memory, bytes a thread, from the control section (+0x68; +0x50 is the same times 32, a warp's).
    // It was never read: a compute program that spills (LDL/STL) had no local array, and the SPIR-V back end aborted the game
    // at its first local access. The game's two largest compute programs have 0xd80
    uint32_t local_memory = 0;
    uint32_t texture_bound = ~0u;   // the bank native TEX instructions name (~0: none; TEXS take the stage's own)
    bool isbe = false;              // an NVN2 task (stage 6) or mesh (stage 7) program: it writes the internal stage buffer
    // (task / mesh: control section +0x58 threads 15:0, payload bytes 31:16; +0x60 max primitives 15:0, max vertices
    // 31:16; +0x5f the output topology, 1 points, 3 triangles)
    uint32_t mesh_threads = 0, payload_bytes = 0, max_vertices = 0, max_primitives = 0, topology = 0;
    bool header_only = false;       // a graphics header and no code (NVN2's per-primitive output map of a mesh program)
    // (longshot) a fragment stage: the words its code holds, for the mods' CURVE hooks' constants (curve_for)
    bool has_words = false;
    program_hooks::Words words;
    // (longshot) fragment: the program asks to run after its depth and stencil tests (GLSL's layout(early_fragment_tests)):
    // control section +0x5b. Set only in programs that write no depth (+0x58, +0x59 and +0x5f are set in those that do)
    bool early_fragment_tests = false;
    uint8_t sph[sizeof(Shader::ProgramHeader)]{};
    // (longshot) a mesh stage: the VTG header whose output map lists its per-primitive outputs (the console's driver binds it
    // as the pass-through geometry program's), in the stage's own area where its control section points: +0x64 its offset,
    // +0x68 its size (0x80; both 0 in a mesh stage with none). The game binds no header-only stage for it: read only from
    // one, the translation had no per-primitive outputs and a fragment stage reading one got (0, 0, 0, 1): the Phantom
    // Ganon paintings' strokes and blots, coloured per primitive, were drawn black
    bool has_primitive_header = false;
    uint8_t primitive_header[sizeof(Shader::ProgramHeader)]{};
    std::array<uint8_t, kControlSize> control{};   // (longshot) the control section lower_stage lowered it from (kept_control)
    bool ok = false;
    std::string why;   // (longshot) not ok: why, for the log ("1 failed" alone said nothing of which program, or why)
};

/// Whether this is a control section, and how much code it says there is
bool control_end(const uint8_t* ctl, uint32_t* end_out) {
    uint32_t magic, len, c1o, end;
    uint16_t st;
    std::memcpy(&magic, ctl, 4);
    std::memcpy(&len, ctl + 0x38, 4);
    std::memcpy(&c1o, ctl + 0x40, 4);
    std::memcpy(&end, ctl + 0x44, 4);
    std::memcpy(&st, ctl + 0x56, 2);
    if (magic != kControlMagic || !len || end > (16u << 20) || c1o > end || len > end || st > 7) return false;
    return *end_out = end, true;
}
uint64_t code_key(const uint8_t* ctl, const uint8_t* area, uint32_t end) {
    return hash_bytes(area, end, hash_bytes(ctl, kControlSize));
}
Code parse_code(const uint8_t* ctl, const std::vector<uint8_t>& area, uint64_t key);

struct StageBytes {
    std::array<uint8_t, kControlSize> control;
    std::vector<uint8_t> area;
    uint64_t key = 0;
};

/// read: MkwVkHost's gpu_read, or its nvn_gpu_snapshot at a program's release (program_keep: no file written there)
bool read_stage_bytes(const nvn_stage_data& sd, StageBytes& bytes, int (*read)(uint64_t gpu, void* dst, uint64_t n)) {
    uint32_t end = 0;
    if (!sd.control || !sd.data || !read(sd.control, bytes.control.data(), kControlSize) ||
        !control_end(bytes.control.data(), &end)) return false;
    bytes.area.resize(end);
    if (!read(sd.data, bytes.area.data(), end)) return false;
    bytes.key = code_key(bytes.control.data(), bytes.area.data(), end);
    return true;
}
void dump_stage_bytes(const StageBytes& bytes) {   // (RX_VK_DUMP_STAGES: a stage the replay lowers or reads)
    if (const char* dir = getenv("RX_VK_DUMP_STAGES")) {
        char path[512];
        snprintf(path, sizeof path, "%s/%016llx.bin", dir, (unsigned long long)bytes.key);
        if (FILE* f = fopen(path, "wb")) {
            fwrite(bytes.control.data(), 1, kControlSize, f);
            fwrite(bytes.area.data(), 1, bytes.area.size(), f);
            fclose(f);
        }
    }
}

using SharedCode = std::shared_ptr<const Code>;

// The serial owns its lowered stages. This lookup keeps up to 2 MiB of code bytes to
// recognize recent duplicates, and a weak reference so it cannot retain the lowered code.
SharedCode lower_stage(StageBytes bytes) {
    dump_stage_bytes(bytes);
    struct Slot {
        StageBytes bytes;
        bool native_mma = false;
        std::weak_ptr<const Code> lowered;
    };
    static std::array<Slot, 32> recent;
    auto& slot = recent[bytes.key % recent.size()];
    static const bool dump_native = getenv("RX_VK_DUMP_NATIVE") != nullptr;
    const bool reuse = !dump_native && bytes.area.size() <= (64u << 10);
    if (reuse && slot.bytes.key == bytes.key && slot.native_mma == dev.native_mma) {
        if (auto lowered = slot.lowered.lock(); lowered && slot.bytes.control == bytes.control && slot.bytes.area == bytes.area)
            return lowered;
    }
    Code code = parse_code(bytes.control.data(), bytes.area, bytes.key);
    if (!code.ok) return {};
    code.control = bytes.control;
    auto lowered = std::make_shared<const Code>(std::move(code));
    if (reuse) slot = {std::move(bytes), dev.native_mma, lowered};
    return lowered;
}

/// A control section and its code, from the game's memory or the archives (the seed)
Code parse_code(const uint8_t* ctl, const std::vector<uint8_t>& area, uint64_t key) {
    Code c;
    uint32_t len, c1o;
    uint16_t st;
    std::memcpy(&len, ctl + 0x38, 4);
    std::memcpy(&c1o, ctl + 0x40, 4);
    std::memcpy(&st, ctl + 0x56, 2);
    c.key = key;
    c.stage = st;
    if (st == 1) c.words = program_hooks::Words::of(area.data(), area.size()), c.has_words = true;
    c.early_fragment_tests = st == 1 && ctl[0x5b] != 0;
    if (st == 6 || st == 7) {
        uint32_t w58, w60;
        std::memcpy(&w58, ctl + 0x58, 4), std::memcpy(&w60, ctl + 0x60, 4);
        c.isbe = true;
        c.mesh_threads = w58 & 0xFFFF, c.payload_bytes = w58 >> 16;
        c.max_primitives = w60 & 0xFFFF, c.max_vertices = w60 >> 16;
        c.topology = ctl[0x5f];
        uint32_t prim_at, prim_size, prim_word;
        std::memcpy(&prim_at, ctl + 0x64, 4), std::memcpy(&prim_size, ctl + 0x68, 4);
        // (and only a VTG header of a geometry program, sph type 1 and shader type 4, as the game's four are: other bytes
        // read as one could name outputs past the generics, which fail the program's translation)
        if (st == 7 && prim_size >= sizeof c.primitive_header && prim_at <= area.size() &&
            area.size() - prim_at >= prim_size &&
            (std::memcpy(&prim_word, area.data() + prim_at, 4), (prim_word & 0x1f) == 1 && ((prim_word >> 10) & 0xf) == 4))
            std::memcpy(c.primitive_header, area.data() + prim_at, sizeof c.primitive_header), c.has_primitive_header = true;
    }
    const bool graphics = st != 5;
    const uint32_t hdr = graphics ? kAmpereHeader : 0;
    if (graphics) std::memcpy(c.sph, area.data(), std::min<size_t>(sizeof c.sph, area.size()));
    if (graphics && len <= hdr + 16) {   // (a header alone)
        c.header_only = true;
        c.ok = true;
        return c;
    }
    using Shader::Ampere::Instruction;
    std::vector<Instruction> native;
    Shader::Ampere::ProgramCaptureState capture;
    // (longshot) A word the capture reads as a branch that would leave every program (to before its start, between two
    // instructions, or past the largest program, 16 MiB: program_address_map.h) is no instruction of this one. The
    // capture's end rules are narrower than the lowering's (a loop left only by predicated EXITs, a library function that
    // ends the shader), so it can read on past the program's end into what follows it there. The program ends before
    // that word: the lowering, which takes a program only to its own end with every branch inside it (an indirect one's
    // targets when it translates), says whether it does, and only if it does not is the program refused, naming the word
    // as before.
    uint32_t outside = ~0u;   // (that word's instruction number)
    for (uint32_t i = 0; hdr + (i + 1) * sizeof(Instruction) <= len; i++) {
        Instruction& insn = native.emplace_back();
        std::memcpy(&insn, area.data() + hdr + i * sizeof(Instruction), sizeof insn);
        const auto r = capture.Observe(insn, i);
        if (r == Shader::Ampere::ProgramCaptureState::Result::InvalidTarget) {
            native.pop_back();
            outside = i;
            break;
        }
        if (r == Shader::Ampere::ProgramCaptureState::Result::Complete) break;
    }
    {   // (longshot, for bisecting a bad translation) RX_VK_REJECT_STAGES=<n,...> (NVN stages) and RX_VK_REJECT_KEYS=
        // <hex prefix,...>: those programs are taken as untranslatable, as a lowering failure leaves them
        static const std::string stages = getenv("RX_VK_REJECT_STAGES") ? getenv("RX_VK_REJECT_STAGES") : "";
        // (none by default: the game's mesh program 32423793502c71e7 stayed out while it lost the device; it no longer does)
        static const std::string keys = getenv("RX_VK_REJECT_KEYS") && strcmp(getenv("RX_VK_REJECT_KEYS"), "-") ? getenv("RX_VK_REJECT_KEYS") : "";
        bool reject = false;
        for (size_t at = 0; !reject && at < stages.size();) {
            const size_t e = stages.find(',', at);
            const std::string t = stages.substr(at, e == std::string::npos ? std::string::npos : e - at);
            reject = !t.empty() && (unsigned)atoi(t.c_str()) == st;
            at = e == std::string::npos ? stages.size() : e + 1;
        }
        char hex[24];
        snprintf(hex, sizeof hex, "%016llx", (unsigned long long)c.key);
        for (size_t at = 0; !reject && at < keys.size();) {
            const size_t e = keys.find(',', at);
            const std::string t = keys.substr(at, e == std::string::npos ? std::string::npos : e - at);
            reject = !t.empty() && !strncmp(hex, t.c_str(), t.size());
            at = e == std::string::npos ? keys.size() : e + 1;
        }
        if (reject) return c.why = "left out by RX_VK_REJECT_STAGES or RX_VK_REJECT_KEYS", c;
    }
    // (compute only: the host's cooperative matrices are, vk_coopmat.cpp)
    // (longshot) and for every compute program: one left without them is expanded only with EDEN_NX2_TENSOR set, and is
    // otherwise not lowered at all (a list of programs by key dropped the game's other gameplay networks, e409733c and others)
    Shader::Ampere::native_matrix_multiply = dev.native_mma && !graphics;
    {   // (super build) RX_VK_LOWER_SKIP=<key prefix,...>: those programs left unlowered, as if they did not lower (a bisection)
        static const std::string skip = getenv("RX_VK_LOWER_SKIP") ? getenv("RX_VK_LOWER_SKIP") : "";
        if (!skip.empty()) {
            char hex[24];
            snprintf(hex, sizeof hex, "%016llx", (unsigned long long)c.key);
            for (size_t at = 0; at < skip.size();) {
                const size_t e = skip.find(',', at);
                const std::string t = skip.substr(at, e == std::string::npos ? std::string::npos : e - at);
                if (!t.empty() && !strncmp(hex, t.c_str(), t.size())) return c;
                at = e == std::string::npos ? skip.size() : e + 1;
            }
        }
    }
    const auto lowered = Shader::Ampere::LowerToMaxwell(native);
    if (lowered && lowered.register_map_words) {   // (longshot) which programs run with extended registers
        static std::atomic<int> logged{0};
        if (logged++ < 64)
            logf("vk: NVN2 program %016llx (stage %u) lowered with extended registers (%u REGMAP words)",
                 (unsigned long long)c.key, st, lowered.register_map_words);
    }
    if (const char* want = getenv("RX_VK_DUMP_NATIVE")) {   // (longshot) <key prefix,...>: native code of those programs
        char hex[24];
        snprintf(hex, sizeof hex, "%016llx", (unsigned long long)c.key);
        for (const char* q = want; *q;) {
            const char* e = q;
            while (*e && *e != ',') e++;
            if (e > q && !strncmp(hex, q, (size_t)(e - q))) {
                char path[64];
                snprintf(path, sizeof path, "native_%u_%s.bin", st, hex);
                if (FILE* f = fopen(path, "wb")) {
                    fwrite(native.data(), sizeof(Instruction), native.size(), f);
                    fclose(f);
                }
            }
            q = *e ? e + 1 : e;
        }
    }
    if (!lowered) {   // (longshot: each program once, up to 400, with the native opcode it stopped at)
        static std::mutex mu;
        static std::unordered_set<uint64_t> seen;
        std::lock_guard lk(mu);
        if (seen.size() < 400 && seen.insert(c.key).second) {
            const uint32_t at = lowered.error_offset / (uint32_t)sizeof(Instruction);
            const uint32_t op = at < native.size() ? (uint32_t)native[at].Bits(0, 12) : 0xFFFFFFFFu;
            logf("vk: NVN2 program %016llx (stage %u) does not lower at +%#x: %s (native op %#x, %08x %08x %08x %08x)", (unsigned long long)c.key,
                 st, lowered.error_offset, std::string(lowered.error).c_str(), op, at < native.size() ? native[at].words[0] : 0,
                 at < native.size() ? native[at].words[1] : 0, at < native.size() ? native[at].words[2] : 0, at < native.size() ? native[at].words[3] : 0);
            // (RX_VK_DUMP_FAILED=<folder>: the native code, for scripts/lower_test.py: <stage>_<key>.bin, 16-byte words)
            if (const char* dir = getenv("RX_VK_DUMP_FAILED")) {
                char path[512];
                snprintf(path, sizeof path, "%s/%u_%016llx.bin", dir, st, (unsigned long long)c.key);
                if (FILE* f = fopen(path, "wb")) {
                    fwrite(native.data(), sizeof(Instruction), native.size(), f);
                    fclose(f);
                }
            }
        }
        char why[256];
        if (outside != ~0u)   // (the code before the word the capture stopped at does not lower: refused for that word, as before)
            snprintf(why, sizeof why, "the branch at instruction %u (+%#x) goes outside the program (%#x code bytes), and the "
                     "code before it does not lower at +%#x: %s", outside, (unsigned)(outside * sizeof(Instruction)),
                     len - hdr, lowered.error_offset, std::string(lowered.error).c_str());
        else
            snprintf(why, sizeof why, "does not lower at +%#x: %s", lowered.error_offset, std::string(lowered.error).c_str());
        c.why = why;
        return c;
    }
    if (outside != ~0u) {   // (longshot: each program once, up to 64: it ended before the word the capture stopped at)
        static std::mutex mu;
        static std::unordered_set<uint64_t> seen;
        std::lock_guard lk(mu);
        if (seen.size() < 64 && seen.insert(c.key).second)
            logf("vk: NVN2 program %016llx (stage %u) ends at +%#x, before the word at +%#x that would branch outside it "
                 "(%#x code bytes)", (unsigned long long)c.key, st, lowered.source_size,
                 (unsigned)(outside * sizeof(Instruction)), len - hdr);
    }
    c.texture_bound = lowered.required_texture_buffer;
    c.code.assign(sizeof(Shader::ProgramHeader) / 8, 0);
    if (graphics) std::memcpy(c.code.data(), area.data(), sizeof(Shader::ProgramHeader));
    for (const uint64_t instruction : lowered.instructions) {
        if (c.code.size() * 8 % 32 == 0) c.code.push_back(0);   // (the Maxwell scheduling word)
        c.code.push_back(instruction);
    }
    c.code.push_back(0);
    Shader::Ampere::AppendNativeAddressMap(c.code, lowered.source_instruction_offsets);
    c.c1.assign(area.begin() + c1o, area.end());
    if (!graphics) {
        std::memcpy(c.local, ctl + 0x58, 12);
        std::memcpy(&c.shared_memory, ctl + 0x64, 4);
        std::memcpy(&c.local_memory, ctl + 0x68, 4);
        uint32_t warp_local = 0;   // (+0x50: the same times 32, a warp's; a size that does not match it is not trusted)
        std::memcpy(&warp_local, ctl + 0x50, 4);
        if (c.local_memory && (uint64_t{c.local_memory} * 32 != warp_local || c.local_memory > (64u << 10))) {
            static std::atomic<int> told{0};
            if (told++ < 8)
                logf("vk: compute program %016llx: local memory %#x a thread, %#x a warp: not used", (unsigned long long)c.key,
                     c.local_memory, warp_local);
            c.local_memory = 0;
        }
    }
    c.ok = true;
    return c;
}

Code parse_code(const uint8_t* ctl, const std::vector<uint8_t>& area) {
    return parse_code(ctl, area, code_key(ctl, area.data(), (uint32_t)area.size()));
}

Shader::TextureType texture_type(int target) {
    switch (target) {
    case NVN_TEXTURE_TARGET_1D: return Shader::TextureType::Color1D;
    case NVN_TEXTURE_TARGET_3D: return Shader::TextureType::Color3D;
    case NVN_TEXTURE_TARGET_1D_ARRAY: return Shader::TextureType::ColorArray1D;
    case NVN_TEXTURE_TARGET_2D_ARRAY: case NVN_TEXTURE_TARGET_2D_MULTISAMPLE_ARRAY: return Shader::TextureType::ColorArray2D;
    case NVN_TEXTURE_TARGET_RECTANGLE: return Shader::TextureType::Color2DRect;
    case NVN_TEXTURE_TARGET_CUBEMAP: return Shader::TextureType::ColorCube;
    case NVN_TEXTURE_TARGET_CUBEMAP_ARRAY: return Shader::TextureType::ColorArrayCube;
    case NVN_TEXTURE_TARGET_BUFFER: return Shader::TextureType::Buffer;
    default: return Shader::TextureType::Color2D;
    }
}

} // namespace

Shader::TextureType handle_texture_type(uint32_t handle) {
    nvn_tex t;
    nvn_view v;
    bool has_view = false;
    if (!handle || !texture_of((int)(handle & 0xFFFFF), &t, &v, &has_view)) return Shader::TextureType::Color2D;
    return texture_type(has_view && v.set_target ? v.target : t.d.target);
}

VkFormatFeatureFlags texel_buffer_features(VkFormat f) {
    static std::mutex mu;   // (variant checks and view creation ask from the recording threads)
    std::lock_guard lk(mu);
    static std::unordered_map<int, VkFormatFeatureFlags> known;
    if (const auto it = known.find((int)f); it != known.end()) return it->second;
    VkFormatProperties p{};
    if (f != VK_FORMAT_UNDEFINED) vkGetPhysicalDeviceFormatProperties(dev.physical, f, &p);
    known.emplace((int)f, p.bufferFeatures);
    return p.bufferFeatures;
}

bool texel_codecs_on() {
    static const bool on = [] {
        const char* e = getenv("RX_VK_TEXEL_CODECS");
        std::string missing;   // (the formats a codec reads that this GPU gives no texel buffer view)
        for (const VkFormat f : texel_codec::kCodecFormats)
            if ((texel_buffer_features(f) & texel_codec::kViewFeatures) != texel_codec::kViewFeatures)
                missing += std::string(missing.empty() ? "" : ", ") + Shader::TexelCodecName(texel_codec::carrier_codec(f));
        // (dev.policy.texel_codecs_auto: on where a format has no view; elsewhere as before the codecs, unless asked)
        const bool want = e ? e[0] == '1' : dev.policy.texel_codecs_auto && !missing.empty();
        logf("vk: texel codecs: %s (formats with no texel buffer view on this GPU: %s)%s", want ? "on" : "off",
             missing.empty() ? "none" : missing.c_str(), e ? " (RX_VK_TEXEL_CODECS)" : "");
        return want;
    }();
    return on;
}

texel_codec::Plan texel_plan(VkFormat native, Shader::ImageFormat declared, bool storage) {
    const bool without_format = dev.features.shaderStorageImageReadWithoutFormat && dev.features.shaderStorageImageWriteWithoutFormat;
    return texel_codec::plan(native, declared, storage, texel_codecs_on(), without_format, texel_buffer_features);
}

texel_codec::Plan texel_plan_native(VkFormat native, Shader::ImageFormat declared, bool storage) {
    texel_codec::Plan p = texel_plan(native, declared, storage);
    if (p.element_bytes == 0) {   // (the format's own view, its alias's, or zeros: the view stands; the shader's texels are its plain ones)
        p.codec = Shader::TexelCodec::Native;
        return p;
    }
    p = texel_codec::Plan{};
    p.view = VK_FORMAT_R32_SFLOAT;
    p.zero = true;
    return p;
}

namespace {

bool handle_is_integer(uint32_t handle) {
    nvn_tex t;
    nvn_view v;
    bool has_view = false;
    if (!handle || !texture_of((int)(handle & 0xFFFFF), &t, &v, &has_view)) return false;
    const VkFormat f = vk_format(has_view && v.set_format ? v.format : t.d.format).format;
    switch (f) {
    case VK_FORMAT_R8_UINT: case VK_FORMAT_R8_SINT: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8_SINT:
    case VK_FORMAT_R8G8B8A8_UINT: case VK_FORMAT_R8G8B8A8_SINT: case VK_FORMAT_R16_UINT: case VK_FORMAT_R16_SINT:
    case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R16G16B16A16_UINT:
    case VK_FORMAT_R16G16B16A16_SINT: case VK_FORMAT_R32_UINT: case VK_FORMAT_R32_SINT: case VK_FORMAT_R32G32_UINT:
    case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32B32A32_UINT: case VK_FORMAT_R32G32B32A32_SINT:
    case VK_FORMAT_A2B10G10R10_UINT_PACK32: case VK_FORMAT_S8_UINT: return true;
    default: return false;
    }
}

// (longshot) A compute program's texture variants (seed_compute): translated with nothing bound, every texture question of a compute program
// is asked of handle 0, and which slot asks is not known. Under `forced`, c0's texture and image handles read as tokens of their
// slots, each question is noted once by its handle, and the answer wanted for it is given in place of an unbound slot's
struct Forced {
    uint32_t lo = 0, hi = 0;   // c0's texture and image handles (the program's layout)
    std::vector<std::pair<uint32_t, uint8_t>> asked;   // (handle, 0: its type / 1: whether its format is integer), in order
    std::map<std::pair<uint32_t, uint8_t>, uint8_t> want;
    uint8_t answer(uint32_t handle, uint8_t kind, uint8_t plain) {
        const std::pair<uint32_t, uint8_t> q{handle, kind};
        if (std::find(asked.begin(), asked.end(), q) == asked.end()) asked.push_back(q);
        const auto it = want.find(q);
        return it != want.end() ? it->second : plain;
    }
};
thread_local Forced* forced = nullptr;
thread_local std::vector<std::vector<uint32_t>>* seed_capture = nullptr;   // (the translation's SPIR-V, kept here and not on disk)

// (longshot) The texture questions of a translation, in the order asked: noted in play (Program::questions), given back in that order
// when the pipeline state list makes the same variant before the game, with nothing bound to ask about
thread_local std::vector<uint8_t>* questions_out = nullptr;
thread_local const std::vector<uint8_t>* questions_in = nullptr;
thread_local size_t questions_at = 0;
uint8_t question_answer(uint8_t live) {
    if (questions_in) return questions_at < questions_in->size() ? (*questions_in)[questions_at++] : live;
    if (questions_out) questions_out->push_back(live);
    return live;
}
struct QuestionsNoted {
    explicit QuestionsNoted(Program& p) {
        p.questions.clear();
        if (questions_in) p.questions = *questions_in;
        else questions_out = &p.questions;
    }
    ~QuestionsNoted() { questions_out = nullptr; }
};
thread_local const std::vector<Program::Answer>* answers_in = nullptr;   // (and the variant's answers then)

class Env final : public Shader::Environment {
public:
    Env(const NvnState& state, const Code& c, Shader::Stage st) : s{state}, nvn{c} {
        stage = st;
        start_address = st == Shader::Stage::Compute ? static_cast<u32>(sizeof(Shader::ProgramHeader)) : 0;
        if (st != Shader::Stage::Compute) {
            std::memcpy(&sph, reinterpret_cast<const uint8_t*>(nvn.code.data()), sizeof sph);
            local_memory = static_cast<uint32_t>(sph.LocalMemorySize()) + sph.common3.shader_local_memory_crs_size;
        } else {
            local_memory = nvn.local_memory;   // (its control section's: a compute program has no header)
        }
        is_proprietary_driver = true;
    }
    u64 ReadInstruction(u32 address) override {
        return address / 8 < nvn.code.size() ? nvn.code[address / 8] : 0;
    }
    u32 TranslateProgramAddress(u32 address) const override {
        if (const auto t = Shader::Ampere::NativeProgramAddress(nvn.code, address)) return *t;
        throw Shader::RuntimeError("indirect branch to native address {:#x}, not in the program", address);
    }
    u32 ReadCbufValue(u32 index, u32 offset) override {
        if (index == 1) {
            uint32_t v = 0;
            if ((size_t)offset + 4 <= nvn.c1.size()) std::memcpy(&v, nvn.c1.data() + offset, 4);
            return v;
        }
        if (forced && index == 0 && nvn.stage == 5 && offset >= forced->lo && offset < forced->hi && !(offset & 7))
            return 0x8000 | offset;   // (a slot's token: nothing is bound in the seed)
        if (index == 0 || index == 2) return driver_bank_word(s, (int)index, nvn.stage, offset);
        if (index >= 3 && index < 3 + 16) {
            const nvn_p_bind_buf& u = s.ubo[nvn.stage][index - 3];
            uint32_t v = 0;
            if (u.addr && (uint64_t)offset + 4 <= (uint64_t)u.size) host->gpu_read(u.addr + offset, &v, 4);
            return v;
        }
        return 0;
    }
    Shader::TextureType ReadTextureType(u32 handle) override {
        texture_questions++;
        if (forced && handle) return (Shader::TextureType)forced->answer(handle, 0, (uint8_t)Shader::TextureType::Color2D);
        return static_cast<Shader::TextureType>(question_answer(static_cast<uint8_t>(handle_texture_type(handle))));
    }
    Shader::TexturePixelFormat ReadTexturePixelFormat(u32) override {
        return Shader::TexturePixelFormat{};   // (only for formatless image loads, which the device has)
    }
    bool IsTexturePixelFormatInteger(u32 handle) override {
        texture_questions++;
        if (forced && handle) return forced->answer(handle, 1, 0) != 0;
        return question_answer(handle_is_integer(handle) ? 1 : 0) != 0;
    }
    int texture_questions = 0;   // (the variant then depends on the bound textures: Program::answers)
    u32 ReadViewportTransformState() override {
        return 1;
    }
    u32 TextureBoundBuffer() const override {
        if (nvn.texture_bound != ~0u) return nvn.texture_bound;   // (as Eden's GraphicsEnvironment: TEX names it)
        return stage == Shader::Stage::Compute ? 0 : 2;   // (NVN2 compute: handles in c0)
    }
    u32 LocalMemorySize() const override {
        return local_memory;
    }
    u32 SharedMemorySize() const override {
        // (what the program declares, from the control section: 48 KB for every one was past an RX 9070 XT's 32 KB, and its
        // pipelines were invalid. klimovich008, Longshot PR 91)
        return nvn.shared_memory;
    }
    std::array<u32, 3> WorkgroupSize() const override {
        return {std::max(1u, nvn.local[0]), std::max(1u, nvn.local[1]), std::max(1u, nvn.local[2])};
    }
    // NVN's draw macros put the draw's base vertex, base instance and draw index in the vertex stage's driver bank, at
    // 0x640, 0x644 and 0x648 (Eden's macro.cpp HLE: DrawIndexedInstanced and the indirect forms); a program reads
    // them there for gl_BaseVertex / gl_BaseInstance / gl_DrawID. They are Vulkan's BaseVertex, BaseInstance and
    // DrawIndex, right for indirect draws too. The bank had zeros there: MKW's terrain patches, which pass log2 of
    // their template grid as the base instance (4: 16 x 16, 3: 8 x 8), took a 1 x 1 grid, every vertex on a corner:
    // each patch two triangles, one of them often degenerate (the triangular holes in the far terrain).
    bool HasHLEMacroState() const override {
        return stage == Shader::Stage::VertexA || stage == Shader::Stage::VertexB;
    }
    bool HasNativeInstructions() const override { return true; }   // (lowered NVN2 programs: Lichii's passes ask)
    bool IsNativeProgram() const override { return true; }   // (Fritchii's storage buffer pass asks: EDEN_NX2_GM_NATIVE=0 off)
    /// (Fritchii's storage buffer pass) whether the 8 bytes at c<index>+offset are a buffer's address now: in a memory pool
    /// the game made. A texture handle and a float next to it (0x10001c00a, c5+0x60 of the game's mesh programs) are not; nor is
    /// anything in c1, the program's own constants. Answered once per word (the pass asks per access).
    bool IsCbufStorageBufferPointer(u32 index, u32 offset) override {
        if (index == 1) return false;
        // (the seed's compute programs, before anything is bound: c0's buffer tables, as play has them)
        if (seed_cs_control && stage == Shader::Stage::Compute) return index == 0 && seed_cs_buffer_word(offset);
        const uint64_t key = (uint64_t)index << 32 | offset;
        if (const auto it = pointer_answers.find(key); it != pointer_answers.end()) return it->second;
        const uint64_t v = ReadCbufValue(index, offset) | (uint64_t)ReadCbufValue(index, offset + 4) << 32;
        // (4-byte aligned: a pointer the program reads words through. vk_bank.cpp's pointer table asks the same)
        const bool pointer = v && !(v & 3) && host->gpu_guest(v) && gpu_pool_end(v) > v;
        pointer_answers.emplace(key, pointer);
        return pointer;
    }
    std::optional<Shader::ReplaceConstant> GetReplaceConstBuffer(u32 bank, u32 offset) override {
        if (bank != 0 || !HasHLEMacroState()) return std::nullopt;
        switch (offset) {
        case 0x640: return Shader::ReplaceConstant::BaseVertex;
        case 0x644: return Shader::ReplaceConstant::BaseInstance;
        case 0x648: return Shader::ReplaceConstant::DrawID;
        default: return std::nullopt;
        }
    }
    void Dump(u64, u64) override {}
    /// A task or mesh program's SET_MESH_SHADER_A / B and SET_MESH_INIT_SHADER, and (mesh) the header whose output map
    /// lists its per-primitive outputs: a header-only stage's, or the one in the mesh stage's own area (Code's
    /// primitive_header; Eden's GraphicsEnvironment reads the pass-through geometry program's header for that)
    void set_mesh(const std::array<u32, 3>& registers, const uint8_t* primitive_sph) {
        mesh_registers = registers;
        if (primitive_sph) std::memcpy(&mesh_primitive_header, primitive_sph, sizeof mesh_primitive_header);
    }

private:
    const NvnState& s;
    const Code& nvn;
    uint32_t local_memory = 0;
    std::unordered_map<uint64_t, bool> pointer_answers;   // (IsCbufStorageBufferPointer's)
};

/// (Lichii bd0171f7) Handle tables as descriptor arrays: a texture handle the shader reads from a table at an index of its
/// own (the game's clustered lights: each light's shadow map, read per pixel from the light table) becomes an array of the
/// table's first entries, which the shader indexes per pixel. Without them those samples took a constant word on their
/// path for the handle (the light table's address), bound no texture, and the lights' shadow tests read nothing: dark
/// and green blocks on Zora's Domain's ice and snow (https://git.magicbean.dev/MagicBeanDev/Longshot/issues/52,
/// https://github.com/NotRexed/Hookshot/issues/2509). Needs nonuniform sampled image array indexing (Vulkan 1.2's descriptor
/// indexing) and room for the arrays in the descriptor limits. RX_VK_HANDLE_TABLES=0: off, the translation as without them
/// (a test; in the cache's stamp). The log line names the check that turned them off
bool handle_tables_on() {
    static const bool on = [] {
        const VkPhysicalDeviceLimits& l = dev.props.limits;
        // (the first check that fails, with the device's value, so a tester's log says which; empty when all pass)
        char why[160] = "";
        const auto need = [&why](const char* what, uint64_t have, uint64_t least) {
            if (!why[0] && have < least)
                snprintf(why, sizeof why, "%s is %llu, under %llu", what, (unsigned long long)have, (unsigned long long)least);
        };
        if (!dev.vk12.shaderSampledImageArrayNonUniformIndexing)
            snprintf(why, sizeof why, "no shaderSampledImageArrayNonUniformIndexing");
        need("maxPerStageDescriptorSampledImages", l.maxPerStageDescriptorSampledImages, 256);
        need("maxPerStageDescriptorSamplers", l.maxPerStageDescriptorSamplers, 256);
        need("maxPerStageResources", l.maxPerStageResources, 256);
        need("maxDescriptorSetSampledImages", l.maxDescriptorSetSampledImages, 512);
        need("maxDescriptorSetSamplers", l.maxDescriptorSetSamplers, 512);
        const bool can = !why[0];
        const char* e = getenv("RX_VK_HANDLE_TABLES");
        const bool want = !e || atoi(e) != 0;
        if (!want) logf("vk: handle tables as descriptor arrays: off (RX_VK_HANDLE_TABLES=0)");
        else if (can) logf("vk: handle tables as descriptor arrays: on");
        else logf("vk: handle tables as descriptor arrays: off (%s)", why);
        return want && can;
    }();
    return on;
}

#if defined(__APPLE__)
/// (longshot, GmLoop) Profile::search_tables_in_loops: MoltenVK and KosmicKrisp, with dynamic indexing of storage buffer arrays (a
/// table indexed by the loop's counter). SPIRV-Cross's MSL (MoltenVK) and Mesa's NIR (KosmicKrisp) inline every function, so each
/// global access of the culling programs carried every entry of its tables written out: compute modules of 100k-560k SPIR-V words,
/// minutes in Metal's compiler service, and allocation failures there (reports/2026-11-14-gm-loop.md). RX_VK_GM_LOOP=0: written
/// out, as before (in the cache's stamp). Apple only, by the parent's gate; mma_layout.h global_table_loop stays Intel's switch
bool table_loops_wanted(VkDriverId driver, bool dynamic_indexing, const char* env) {
    return (driver == VK_DRIVER_ID_MOLTENVK || driver == VK_DRIVER_ID_MESA_KOSMICKRISP) && dynamic_indexing && !(env && env_value_off(env));
}

bool table_loops_on() {
    static const bool on = [] {
        const SettingText e = setting_choice(settings_start().global_table_loop);   // (RX_VK_GM_LOOP sets it)
        const bool want = table_loops_wanted(dev.driver_id, dev.features.shaderStorageBufferArrayDynamicIndexing, e.c_str());
        if (want) logf("vk: storage buffer tables searched in loops by every global memory fallback (RX_VK_GM_LOOP=0: written out)");
        return want;
    }();
    return on;
}

/// (longshot, LocalMemBuffer) Profile::zero_local_memory_by_loop: MoltenVK only. SPIRV-Cross writes a local memory array's
/// OpConstantNull initializer out element by element (24 KB of Metal source at 4 KiB a thread, 362 KB at 64 KiB); local memory
/// indexed at a computed word is zeroed by a loop at main's start instead, exactly as the initializer leaves it
/// (reports/2026-11-14-local-mem-buffer.md). KosmicKrisp has no SPIRV-Cross: NIR keeps an initializer whole. RX_VK_LOCAL_ZERO_LOOP=0:
/// the initializer, as before (in the cache's stamp). Apple only, by the parent's gate
bool local_zero_loop_wanted(VkDriverId driver, const char* env) {
    return driver == VK_DRIVER_ID_MOLTENVK && !(env && env_value_off(env));
}

bool local_zero_loop_on() {
    static const bool on = [] {
        const bool want = local_zero_loop_wanted(dev.driver_id, getenv("RX_VK_LOCAL_ZERO_LOOP"));
        if (want) logf("vk: local memory at computed offsets zeroed by a loop, not an initializer (RX_VK_LOCAL_ZERO_LOOP=0: the initializer)");
        return want;
    }();
    return on;
}
#endif

Shader::Profile make_profile() {
    Shader::Profile p{};
    p.supported_spirv = 0x00010600;
    p.unified_descriptor_binding = true;
    p.support_descriptor_aliasing = true;
    p.support_int8 = p.support_int16 = p.support_int64 = true;
    p.support_uniform_and_storage_buffer_8bit = p.support_storage_buffer_8bit = true;
    p.support_uniform_and_storage_buffer_16bit = p.support_storage_buffer_16bit = true;
    p.support_vertex_instance_id = false;
    p.support_float_controls = true;
    // (the float execution modes the GPU takes, VkPhysicalDeviceFloatControlsProperties: each one declared without it is invalid
    // SPIR-V, VUID-RuntimeSpirv-shaderSignedZeroInfNanPreserveFloat32-06294 and the denorm ones. With no independence, every float
    // type must have the same denorm mode (06290): none is declared then)
    const auto& fc = dev.float_controls;
    p.support_separate_denorm_behavior = fc.denormBehaviorIndependence == VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL;
    p.support_separate_rounding_mode = fc.roundingModeIndependence == VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL;
    const bool denorm_modes = fc.denormBehaviorIndependence != VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE;
    p.support_fp32_denorm_preserve = denorm_modes && fc.shaderDenormPreserveFloat32 != VK_FALSE;
    p.support_fp32_denorm_flush = denorm_modes && fc.shaderDenormFlushToZeroFloat32 != VK_FALSE;
    p.support_fp16_signed_zero_nan_preserve = fc.shaderSignedZeroInfNanPreserveFloat16 != VK_FALSE;
    p.support_fp32_signed_zero_nan_preserve = fc.shaderSignedZeroInfNanPreserveFloat32 != VK_FALSE;
    p.support_vote = true;
    // (subgroup operations only in the stages of subgroupSupportedStages, VUID-RuntimeSpirv-None-06343; the translator's stages
    // are bits by Shader::Stage)
    p.supported_subgroup_stages = 0;
    {
        using Shader::Stage;
        const struct { Stage stage; VkShaderStageFlags vk; } stages[] = {
            {Stage::VertexA, VK_SHADER_STAGE_VERTEX_BIT}, {Stage::VertexB, VK_SHADER_STAGE_VERTEX_BIT},
            {Stage::TessellationControl, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT},
            {Stage::TessellationEval, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT}, {Stage::Geometry, VK_SHADER_STAGE_GEOMETRY_BIT},
            {Stage::Fragment, VK_SHADER_STAGE_FRAGMENT_BIT}, {Stage::Compute, VK_SHADER_STAGE_COMPUTE_BIT},
            {Stage::Task, VK_SHADER_STAGE_TASK_BIT_EXT}, {Stage::Mesh, VK_SHADER_STAGE_MESH_BIT_EXT}};
        for (const auto& s : stages)
            if (dev.subgroup_stages & s.vk) p.supported_subgroup_stages |= 1u << static_cast<uint32_t>(s.stage);
    }
    p.support_viewport_index_layer_non_geometry = true;
    p.support_typeless_image_loads = true;
    p.support_demote_to_helper_invocation = true;
    p.support_int64_atomics = dev.vk12.shaderBufferInt64Atomics != VK_FALSE;   // (VUID-RuntimeSpirv-None-06278)
    p.support_float32_atomic_add = dev.float_atomic_add;   // (one OpAtomicFAddEXT for a float add, not a compare-exchange loop: vk_main.cpp)
    p.support_texel_codecs = texel_codecs_on();   // (longshot: texel buffer formats the GPU cannot view, through codecs: texel_codec.h)
#if defined(__APPLE__)
    // (longshot, NullShader) MoltenVK has no nullDescriptor (reports/2026-11-14-null-descriptors-design.md): the renderer binds real
    // dummies there, and the translation keeps what a null descriptor gives (Profile::emulate_null_descriptors). Apple only, by the
    // parent's gate: another GPU without nullDescriptor keeps the translation it has
    p.emulate_null_descriptors = dev.policy.null_emulation && !dev.null_descriptor;
    // (longshot, TexOrder) SPIRV-Cross prints a storage image's or image buffer's read where its value is used, after the same
    // invocation's later writes and atomics on that image (reports/2026-11-14-tex-order.md): each read is stored in place on MoltenVK,
    // with an image barrier before each write and atomic (TO-02: Metal itself returned a texture_buffer read stored before a native
    // atomic as the atomic's result). KosmicKrisp has no SPIRV-Cross, but its Metal does the same: TO-01 with the flag off read a whole
    // image buffer after the same invocation's later atomic (128 of 128 lanes; 4 of 128 without the write), and with it on all 44
    // cases read before (reports/2026-11-14-kosmickrisp.md, section 6). So both drivers get it
    p.materialize_image_reads = dev.driver_id == VK_DRIVER_ID_MOLTENVK || dev.driver_id == VK_DRIVER_ID_MESA_KOSMICKRISP;
    // (longshot, GmLoop) the global memory fallbacks' table searches in loops (table_loops_on: MoltenVK and KosmicKrisp)
    p.search_tables_in_loops = table_loops_on();
    // (longshot, LocalMemBuffer) local memory at computed offsets zeroed by a loop, not SPIRV-Cross's written-out initializer
    // (local_zero_loop_on: MoltenVK)
    p.zero_local_memory_by_loop = local_zero_loop_on();
#endif
    p.support_derivative_control = true;
    p.support_native_ndc = false;   // (the vertex stage converts NVN's -1..1 depth: RuntimeInfo::convert_depth_mode)
    p.support_scaled_attributes = false;   // (*_UI2F / *_I2F read as integers, converted in the shader: R32 has no scaled format)
    p.support_multi_viewport = true;
    p.support_sampled_image_array_nonuniform_indexing = true;
    // (storage images, image buffers and texture buffers picked by an index that can differ between invocations: NonUniform on the
    // index and what it reaches, as for sampled images, where the GPU indexes that kind of array nonuniformly (Vulkan 1.2's
    // descriptor indexing; vk_main.cpp creates the device with every feature it reports). Without the feature the index is taken
    // as the same in every invocation, as before: there an index that differs is undefined. In the cache's stamp)
    p.support_storage_image_array_nonuniform_indexing = dev.vk12.shaderStorageImageArrayNonUniformIndexing;
    p.support_uniform_texel_buffer_array_nonuniform_indexing = dev.vk12.shaderUniformTexelBufferArrayNonUniformIndexing;
    p.support_storage_texel_buffer_array_nonuniform_indexing = dev.vk12.shaderStorageTexelBufferArrayNonUniformIndexing;
    // Unpinned SPIR-V 1.6 stages can use any supported subgroup size, even when the default is 32.
    // The stage-specific profiles below keep the short path only where pin_subgroup actually pins 32 lanes.
    // (device_policy.h warp64: a subgroup can have more than 32 lanes)
    p.warp_size_potentially_larger_than_guest = dev.policy.warp64;
    // (RX_VK_WARP64=0 or 1, a test: the graphics stages' long warp path off or on, whatever the GPU; in the cache's stamp)
    if (const char* e = getenv("RX_VK_WARP64")) p.warp_size_potentially_larger_than_guest = e[0] == '1';
    p.lower_left_origin_mode = false;
    p.need_declared_frag_colors = false;
    // (the lanes the broadcast fallbacks walk: all of the host's when a warp may be larger than the guest's)
    p.max_subgroup_size = p.warp_size_potentially_larger_than_guest ? dev.subgroup_max : 32;
    // (device_policy.h frag_shuffle_fallback: AMD's Windows driver) fragment-stage subgroup shuffles through
    // broadcasts and selects
    p.has_broken_spirv_fragment_shuffle = dev.policy.frag_shuffle_fallback;
    // (the frag_shuffle_fallback setting's Off or On, RX_VK_FRAG_SHUFFLE_FALLBACK=0 or 1, a test: the fragment stages' shuffles
    // native or through broadcasts, whatever the driver; in the cache's stamp)
    if (const int set = settings_start().frag_shuffle_fallback; set == 1 || set == 2) p.has_broken_spirv_fragment_shuffle = set == 2;
    // Mesa encodes driverVersion with VK_MAKE_VERSION; an unknown version keeps the workaround on for RADV.
    p.need_mesh_num_workgroups = dev.driver_id == VK_DRIVER_ID_MESA_RADV &&
                                dev.props.driverVersion < VK_MAKE_VERSION(26, 2, 5);
    // (longshot) gathers nudged by 1/512 of a texel on AMD's and Intel's drivers, as Eden and Lichii have it (device_policy.h
    // gather_offset, the gather_offset setting over it; in the cache's stamp)
    p.need_gather_subpixel_offset = dev.policy.gather_offset;
    // (longshot) MoltenVK: no expression SPIRV-Cross forwards nests deeper than Metal's compiler takes (msl_depth.h; in the
    // cache's stamp)
    p.bound_forwarded_depth = dev.driver_id == VK_DRIVER_ID_MOLTENVK;
    // (longshot) the model follows SPIRV-Cross 6c09849f, the one in MoltenVK 1.4.2 (driverVersion 10402, MVK_VERSION): another
    // MoltenVK may choose its temporaries otherwise, so there no value counts as one and every use as forwarded (more values
    // stored, none refused; in the cache's stamp)
    p.bound_forwarded_conservative = p.bound_forwarded_depth && dev.props.driverVersion != 10402;
    // (longshot, CompileGaps) MoltenVK: no function's control flow nests deeper than Metal's compiler takes (msl_scope.h; in the
    // cache's stamp)
    p.bound_scope_nesting = dev.driver_id == VK_DRIVER_ID_MOLTENVK;
    // (longshot, SubgroupVertex) MoltenVK: Metal has SIMD-group functions and lane ids in kernel and fragment functions only (MSL 4.1
    // section 6.10; tables 5.2-5.5), MoltenVK lists only the stages it runs as those in subgroupSupportedStages (fragment, compute,
    // tessellation control), and SPIRV-Cross refuses a lane id in a vertex function. A stage Metal runs as a vertex function (the
    // vertex programs, tessellation evaluation, geometry) that the device does not list gets one-lane warps (emit_spirv_warp.cpp
    // StageSupportsSubgroups; reports/2026-11-14-subgroup-vertex.md; in the cache's stamp). Task and mesh programs keep theirs:
    // with no mesh shaders they are compute shaders (the mesh fallback)
    if (dev.driver_id == VK_DRIVER_ID_MOLTENVK) {
        const struct { VkShaderStageFlags vk; Shader::Stage stage; } vertex_functions[] = {
            {VK_SHADER_STAGE_VERTEX_BIT, Shader::Stage::VertexA}, {VK_SHADER_STAGE_VERTEX_BIT, Shader::Stage::VertexB},
            {VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, Shader::Stage::TessellationEval},
            {VK_SHADER_STAGE_GEOMETRY_BIT, Shader::Stage::Geometry}};
        for (const auto& f : vertex_functions)
            if (!(dev.subgroup_stages & f.vk)) p.supported_subgroup_stages &= ~(1u << static_cast<uint32_t>(f.stage));
    }
    p.min_ssbo_alignment = storage_binding_align();   // (at least 16: vk_internal.h)
    return p;
}

Shader::HostTranslateInfo host_info() {
    Shader::HostTranslateInfo h{};
    h.support_handle_table_arrays = handle_tables_on();
    h.support_float64 = true;
    // (RX_VK_NO_F16, a test: the game's f16 math lowered to f32, as a card without f16 shaders would need (GTX 10xx, issue 98). Eden's
    // lowering made a picture of noise of Kokiri on an RTX card, so it is not used by itself)
    // (k10) and only where the GPU runs f16 shaders: RADV gives Polaris (RX 400/500) none (shaderFloat16 false), and f16 SPIR-V
    // there drew Kokiri Forest as coloured noise on an RX 580. Eden's lowering to f32 is what Pascal takes as well
    h.support_float16 = !env_on("RX_VK_NO_F16") && dev.vk12.shaderFloat16;
    h.support_int64 = true;
    h.needs_demote_reorder = false;
    h.support_snorm_render_buffer = true;
    h.support_viewport_index_layer = true;
    h.min_ssbo_alignment = storage_binding_align();
    h.support_geometry_shader_passthrough = false;
    h.support_conditional_barrier = true;   // (barriers in loops kept: see the WebGPU renderer's 4f5e3e6)
    return h;
}

/// The pools a translation's IR lives in, with small block chunks (the default chunk of 8192 IR::Blocks of 8 KB each
/// committed 68 MB a stage)
struct Pools {
    Shader::ObjectPool<Shader::IR::Inst> insts{8192};
    Shader::ObjectPool<Shader::IR::Block> blocks{32};
    Shader::ObjectPool<Shader::Maxwell::Flow::Block> flow_blocks{32};
};
/// (each thread's pools of its finished translations, emptied, for its next ones: fresh pages were 20-30% of a stage's
/// translation time. Room for three, the most alive at once: task, mesh and fragment)
std::vector<std::unique_ptr<Pools>>& spare_pools() {
    static thread_local std::vector<std::unique_ptr<Pools>> spare = [] {
        std::vector<std::unique_ptr<Pools>> v;
        v.reserve(3);
        return v;
    }();
    return spare;
}
/// (a released pool keeps the size of the largest stage it held for the thread's life: one bigger than this is freed)
constexpr size_t kSparePoolBytes = 8u << 20;

/// A translated stage: its IR program (kept for the next stage's inputs) and the pools its IR lives in
struct Translation {
    std::unique_ptr<Pools> pools;
    Shader::IR::Program program;
    bool lens_eye = false;   // (longshot: the Lens of Truth's eye, lens_eye_pass.h: its vertex program's ring follows)
    Translation() {
        auto& spare = spare_pools();
        if (spare.empty()) {
            pools = std::make_unique<Pools>();
        } else {
            pools = std::move(spare.back());
            spare.pop_back();
        }
    }
    ~Translation() {
        size_t bytes = program.blocks.size() * (sizeof(Shader::IR::Block) + sizeof(Shader::Maxwell::Flow::Block));
        for (const auto* block : program.blocks) bytes += block->Instructions().size() * sizeof(Shader::IR::Inst);
        program = {};
        if (bytes > kSparePoolBytes) return;
        // (#2604) a pool that outgrew its first chunk is squashed into one chunk of its whole size: an allocation, here inside
        // translate_into's NewNothrow scope, where a refused one throws std::bad_alloc at once. Out of a destructor that was
        // std::terminate, the game's end with no crash record; refused, these pools are freed with the translation instead
        try {
            pools->flow_blocks.ReleaseContents();
            pools->blocks.ReleaseContents();
            pools->insts.ReleaseContents();
        } catch (const std::bad_alloc&) {
            return;
        }
        spare_pools().push_back(std::move(pools));
    }
};

std::unique_ptr<Translation> translate(Env& env, bool graphics, bool one_exit = false) {
    auto t = std::make_unique<Translation>();
    // (NVN2 task / mesh programs get one exit: their counts are set there, as Eden's pipeline cache does)
    Shader::Maxwell::Flow::CFG cfg{env, t->pools->flow_blocks,
                                   env.StartAddress() + (graphics ? static_cast<u32>(sizeof(Shader::ProgramHeader)) : 0u),
                                   one_exit};
    t->program = Shader::Maxwell::TranslateProgram(t->pools->insts, t->pools->blocks, env, cfg, host_info());
    // (longshot) the Lens of Truth's eye at the picture's shape (lens_eye_pass.h): its fragment program, whichever pipeline draws it
    if (graphics && t->program.stage == Shader::Stage::Fragment && !Shader::Optimization::LensEyePass(t->program)) t->lens_eye = true;
    return t;
}

} // namespace

thread_local uint64_t module_program = 0;   // (translate_into's program, for make_module's callers that do not name it)
VkShaderModule make_module(const std::vector<uint32_t>& spirv, uint64_t program, bool* busy) {
    if (!program) program = module_program;
    if (driver_faulted_program(program)) return VK_NULL_HANDLE;
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = spirv.size() * 4;
    ci.pCode = spirv.data();
    VkShaderModule m = VK_NULL_HANDLE;
    // (busy given: Intel's gate only tried, the dispatch's program_cache_complete_ask. A preparation thread's: side by side
    // where intel_prepare_open, a module being no compute pipeline)
    IntelDriverGate gate(busy != nullptr, true);
    if (gate.busy) {
        *busy = true;
        return VK_NULL_HANDLE;
    }
    if (const VkResult r = extern_guarded_shader_module(&ci, &m); r != VK_SUCCESS) {
        if (r == (VkResult)-77) driver_faulted_module(program);
        return VK_NULL_HANDLE;
    }
    return m;
}

/// A word of a stage's constant bank: c0 / c2 the driver's banks, c1 its own constants, c3.. its uniform buffers
uint32_t stage_cbuf_word(const NvnState& s, const Stage& st, uint32_t index, uint32_t offset) {
    if (index == 1) {
        uint32_t v = 0;
        if ((size_t)offset + 4 <= st.c1.size()) std::memcpy(&v, st.c1.data() + offset, 4);
        return v;
    }
    if (index == 0 || index == 2) return driver_bank_word(s, (int)index, st.nvn_stage, offset);
    if (index >= 3 && index < 3 + 16 && st.nvn_stage >= 0 && st.nvn_stage < kNvnStages) {
        const nvn_p_bind_buf& u = s.ubo[st.nvn_stage][index - 3];
        uint32_t v = 0;
        // (as the stream's place sees it, not the game's memory now: that may be its next frames' already, and a
        // handle read from it sampled their textures, for one frame: MKW's shadows in bands)
        // (EvilOOT: and a binding of no recorded size read as far as asked, as the storage buffer descriptors had it before)
        if (u.addr && (!u.size || (uint64_t)offset + 4 <= (uint64_t)u.size)) ub_read(u.addr + offset, &v, 4);
        return v;
    }
    return 0;
}

namespace {
/// Storage buffer `binding` of a stage: its address, as the stage's constant bank has it (0: none)
uint64_t stage_storage_base(const NvnState& s, const Stage& st, uint32_t binding) {
    if (binding >= st.info.storage_buffers_descriptors.size()) return 0;
    const auto& d = st.info.storage_buffers_descriptors[binding];
    const uint32_t off = Shader::SimTurfStorageOrig(d);   // (a private one: the address it stands for, sim_turf_pool_pass.h)
    return stage_cbuf_word(s, st, d.cbuf_index, off) | (uint64_t)stage_cbuf_word(s, st, d.cbuf_index, off + 4) << 32;
}
uint32_t stage_storage_word(uint64_t base, uint32_t offset) {
    uint32_t v = 0;
    if (base) ub_read(base + offset, &v, 4);   // (as the stream's place sees it: stage_cbuf_word)
    return v;
}
} // namespace

uint32_t stage_handle(const NvnState& s, const Stage& st, uint32_t program, uint32_t element) {
    if (program >= st.info.handle_programs.size()) return 0;
    return Shader::EvaluateHandleProgram(
               st.info.handle_programs[program],
               [&](u32 index, u32 offset) -> u32 { return stage_cbuf_word(s, st, index, offset); },
               [&](u32 binding, u32 offset) -> u32 { return stage_storage_word(stage_storage_base(s, st, binding), offset); },
               element)
        .value_or(0U);
}

/// (longshot) A handle table's array has HANDLE_TABLE_SIZE elements, the game's table as many records as the frame needs
/// (the game's light table: 3 in Kokiri Forest, about 20 in Castle Town by day, 40 by night). The records behind them are
/// leftovers of earlier frames, whose handles name slots the game has released and given to other textures since: a 3840x2160
/// frame target, a 4096x4096 depth. No pixel asks for them (the lists a pixel's light index comes from hold only numbers
/// under the count), but the draw fetched every element's texture, and a fetch uploads it from guest memory when a GPU
/// buffer write has marked it: one such picture on every present or every second one, 4 to 8 GB in the 15 seconds after the
/// pause menu closes. The elements at and behind the table's own count name nothing now.
/// The count is taken only from a table that says it is one: records of one size from byte 16, element k's handle inside
/// record k, word 0 the number of records and word 2 the capacity, which must be the storage buffer's size in whole records
/// past the header, rounded down (the game's 1024-light buffer has 48 bytes over). Anything else: every element, as before.
/// RX_VK_HANDLE_TABLE_COUNT=0: every element.
/// off0, off1: the storage offsets elements 0 and 1 read their handles at; size: the storage buffer's; n, cap: its words 0 and 2
uint32_t handle_table_live(uint32_t count, uint32_t off0, uint32_t off1, uint64_t size, uint32_t n, uint32_t cap) {
    if (off1 <= off0) return count;
    const uint64_t record = off1 - off0;
    if (record < 4 || off0 < 16 || off0 - 16 >= record) return count;   // (the handle is not a word of record 0)
    if (!cap || size < 16 || (size - 16) / record != cap || n > cap) return count;   // (not that header, or not that buffer)
    return std::min(count, n);
}
bool handle_table_count_on() {
    static const bool on = [] {
        const char* e = getenv("RX_VK_HANDLE_TABLE_COUNT");
        return !e || atoi(e) != 0;
    }();
    return on;
}

void stage_handles(const NvnState& s, const Stage& st, uint32_t program, uint32_t count, uint32_t* out, uint64_t key) {
    if (program >= st.info.handle_programs.size()) {
        std::fill(out, out + count, 0u);
        return;
    }
    // (the constant words and storage buffer addresses the program reads are the same for every element: read once)
    struct Word { u32 index, offset, value; };
    std::array<Word, 16> words;
    size_t num_words = 0;
    const auto read_cbuf = [&](u32 index, u32 offset) -> u32 {
        for (size_t w = 0; w < num_words; w++)
            if (words[w].index == index && words[w].offset == offset) return words[w].value;
        const u32 value = stage_cbuf_word(s, st, index, offset);
        if (num_words < words.size()) words[num_words++] = {index, offset, value};
        return value;
    };
    static_assert(Shader::Info::MAX_SSBOS <= 64, "one bit a binding");
    std::array<uint64_t, Shader::Info::MAX_SSBOS> bases;
    uint64_t known = 0;
    const auto storage_base = [&](u32 binding) -> uint64_t {
        if (!(known >> binding & 1)) bases[binding] = stage_storage_base(s, st, binding), known |= uint64_t{1} << binding;
        return bases[binding];
    };
    const auto read_storage = [&](u32 binding, u32 offset) -> u32 {
        return binding < bases.size() ? stage_storage_word(storage_base(binding), offset) : 0U;
    };
    const auto& code = st.info.handle_programs[program];
    // (longshot) the elements behind the game's own count of its table name nothing: handle_table_live. The count first, so
    // that only the game's elements are computed
    uint32_t capacity = 0;
    const uint32_t live = [&]() -> uint32_t {
        if (count < 2 || !handle_table_count_on()) return count;
        // (the layout: the program run with each storage read's offset for its word, so no memory is read. One storage read
        // in each run (the program has no branches: a nested read shows as two); elements 0 and 1 give the record's size,
        // element 2 and the last must lie on the same line, so a masked or clamped index ((k & 7) * 96 + 16, min(k, 39) * 96
        // + 16), which would name live records from elements behind the count, is bound whole)
        u32 table = ~0U, reads = 0;
        const auto read_offset = [&](u32 binding, u32 offset) -> u32 {
            table = binding, ++reads;
            return offset;
        };
        const auto offset_of = [&](u32 k) -> std::optional<u32> {
            reads = 0;
            const auto off = Shader::EvaluateHandleProgram(code, read_cbuf, read_offset, k);
            return reads == 1 ? off : std::nullopt;
        };
        const auto first = offset_of(0), second = offset_of(1);
        if (!first || !second || *second <= *first) return count;
        const u32 off0 = *first, off1 = *second;
        for (const u32 k : {2U, count - 1}) {
            if (k < 2 || k >= count) continue;
            const auto off = offset_of(k);
            if (!off || *off != off0 + k * (off1 - off0)) return count;
        }
        if (table >= st.info.storage_buffers_descriptors.size() || table >= bases.size()) return count;
        // (the layout first, as handle_table_live asks it: for a table of another shape nothing more is read)
        if (off0 < 16 || off0 - 16 >= off1 - off0) return count;
        const uint64_t base = storage_base(table);
        if (!base || (base & 15)) return count;   // (the offsets are from the address rounded down to 16)
        const auto& d = st.info.storage_buffers_descriptors[table];
        const uint64_t size = read_cbuf(d.cbuf_index, Shader::SimTurfStorageOrig(d) + 8);
        // (words 0 to 2 in one read, and only from a read that succeeded: a failed one gives zeros, which would pass for an
        // empty table and leave every element unbound)
        uint32_t header[3]{};
        if (!ub_read(base, header, sizeof header)) return count;
        capacity = header[2];
        return handle_table_live(count, off0, off1, size, header[0], capacity);
    }();
    for (uint32_t k = 0; k < live; k++) out[k] = Shader::EvaluateHandleProgram(code, read_cbuf, read_storage, k).value_or(0U);
    if (live >= count) return;
    std::fill(out + live, out + count, 0u);
    // (once a program: which programs the count cuts, for a tester's log)
    static thread_local uint64_t last_told = ~0ULL;
    if (key == last_told) return;
    last_told = key;
    static std::mutex told_mu;
    static std::vector<uint64_t> told;
    std::lock_guard lk(told_mu);
    if (told.size() >= 64 || std::find(told.begin(), told.end(), key) != told.end()) return;
    told.push_back(key);
    logf("vk: handle table: program %016llx: %u of its %u elements are the game's (its table's count; capacity %u): the others "
         "name nothing (RX_VK_HANDLE_TABLE_COUNT=0: every element)", (unsigned long long)key, live, count, capacity);
}

namespace {

/// Whether the textures a variant was translated for still have its types (each texture descriptor's handle word)
/// The handle a texture descriptor reads (its primary word, ORed with the secondary one as Eden's TexturePair does;
/// a handle the shader reads from a storage buffer, its handle program's)
uint32_t descriptor_handle(const NvnState& s, const Stage& st, const Shader::TextureDescriptor& d) {
    if (d.handle_program != ~0U) return stage_handle(s, st, d.handle_program);
    uint32_t h = stage_cbuf_word(s, st, d.cbuf_index, d.cbuf_offset);
    if (d.has_secondary)
        h = h << d.shift_left | stage_cbuf_word(s, st, d.secondary_cbuf_index, d.secondary_cbuf_offset)
                                    << d.secondary_shift_left;
    else if (d.shift_single_word)
        h <<= d.shift_left;
    return h;
}
/// (longshot) a storage image descriptor's handle word (its handle program's, read from a storage buffer)
uint32_t descriptor_handle(const NvnState& s, const Stage& st, const Shader::ImageDescriptor& d) {
    if (d.handle_program != ~0U) return stage_handle(s, st, d.handle_program);
    return stage_cbuf_word(s, st, d.cbuf_index, d.cbuf_offset);
}
/// (longshot) a texture buffer descriptor's handle word, as a texture descriptor's (vk_draw.cpp handle_of reads the same)
uint32_t descriptor_handle(const NvnState& s, const Stage& st, const Shader::TextureBufferDescriptor& d) {
    if (d.handle_program != ~0U) return stage_handle(s, st, d.handle_program);
    uint32_t h = stage_cbuf_word(s, st, d.cbuf_index, d.cbuf_offset);
    if (d.has_secondary)
        h = h << d.shift_left | stage_cbuf_word(s, st, d.secondary_cbuf_index, d.secondary_cbuf_offset)
                                    << d.secondary_shift_left;
    return h;
}
/// (longshot) an image buffer descriptor's handle word, as a storage image descriptor's
uint32_t descriptor_handle(const NvnState& s, const Stage& st, const Shader::ImageBufferDescriptor& d) {
    if (d.handle_program != ~0U) return stage_handle(s, st, d.handle_program);
    return stage_cbuf_word(s, st, d.cbuf_index, d.cbuf_offset);
}
/// (longshot) the VkFormat of the texture at handle (its view's), UNDEFINED when none is registered there
VkFormat handle_format(uint32_t handle) {
    nvn_tex t;
    nvn_view v;
    bool has_view = false;
    if (!handle || !texture_of((int)(handle & 0xFFFFF), &t, &v, &has_view)) return VK_FORMAT_UNDEFINED;
    return vk_format(has_view && v.set_format ? v.format : t.d.format).format;
}
/// (longshot) What a texture slot answers, all at once: its type and whether its format is integer (a texture descriptor's
/// answer), and with texel codecs on its codec at a texture buffer and at an untyped image buffer (texel_plan's)
struct SlotAnswer {
    uint8_t texture, texbuf, imgbuf;
};
SlotAnswer slot_answer(uint32_t handle) {
    // (by the texture slot, until a slot is registered anew: variant checks ask on every draw)
    // (longshot, fps: a flat table by slot, not a hash map: every draw's variant check asks this for each texture it samples,
    // and the map's lookups were ~16% of the back end's time on the replay thread. Slots are the texture pool's indices, ~33k in the game)
    struct Known { uint32_t version; SlotAnswer answer; uint8_t set; };
    static thread_local std::vector<Known> known;
    const uint32_t id = handle & 0xFFFFF;
    const uint32_t version = texture_slot_version((int)id);
    if (id >= known.size()) known.resize(std::min<size_t>(std::max<size_t>(id + 1, known.size() * 2), 1u << 20));
    Known& k = known[id];
    if (k.set && k.version == version) return k.answer;
    SlotAnswer a{(uint8_t)((uint8_t)handle_texture_type(handle) | (handle_is_integer(handle) ? 0x80 : 0)), 0, 0};
    if (texel_codecs_on()) {
        const VkFormat f = handle_format(handle);
        a.texbuf = (uint8_t)texel_plan(f, Shader::ImageFormat::Typeless, false).codec;
        a.imgbuf = (uint8_t)texel_plan(f, Shader::ImageFormat::Typeless, true).codec;
    }
    k = {version, a, 1};
    return a;
}
uint8_t texture_answer(uint32_t handle) {
    return handle ? slot_answer(handle).texture : 0xFF;
}
/// (longshot) A texel buffer descriptor's codec as the texture at handle answers it (0xFF: none bound). A typed storage access's
/// is Native whatever is bound: it reads and writes a view of the format it declares (texel_codec::plan, rule 2)
uint8_t texel_answer(uint32_t handle, bool image, bool typed) {
    if (!handle) return 0xFF;
    if (image && typed) return (uint8_t)Shader::TexelCodec::Native;
    const SlotAnswer a = slot_answer(handle);
    return image ? a.imgbuf : a.texbuf;
}
/// (longshot) Program::Answer's two kinds: a texture or storage image descriptor's (desc its index), a texel buffer descriptor's
/// codec (desc | Program::kTexelAnswer)
bool is_texel(const Program::Answer& a) {
    return (a.desc & Program::kTexelAnswer) != 0;
}
uint16_t slot_of(const Program::Answer& a) {
    return (uint16_t)(a.desc & ~Program::kTexelAnswer);
}
/// What the bound textures answer now, for a program whose translation asked about them
// (longshot) storage images too: whether the bound image's format is integer is baked into the translation (Eden's
// is_integer, the SPIR-V image's sampled type). The game writes R11G11B10 and RGBA8 targets through R32UI views of them,
// packing the bits itself; a variant translated while that slot held a float texture wrote the packed words as
// floats, which the R32UI view converted: the scene went NaN and yellow before the TAAU
/// (longshot) whether every answer names a stage of the program and a slot of that stage: answers come from the program
/// cache and the pipeline state list, files that are passed around, and index the stages' descriptor lists
} // namespace
bool answers_fit(const Program& p, const std::vector<Program::Answer>& answers) {
    for (const Program::Answer& a : answers) {
        if (a.stage >= p.stages.size()) return false;
        const auto& info = p.stages[a.stage].info;
        if (a.desc & Program::kTexelAnswer) {   // (longshot: a texel buffer descriptor's codec, with texel codecs on)
            const size_t slots = a.image ? info.image_buffer_descriptors.size() : info.texture_buffer_descriptors.size();
            if ((size_t)(a.desc & ~Program::kTexelAnswer) >= slots) return false;
            continue;
        }
        if (a.desc >= (a.image ? info.image_descriptors.size() : info.texture_descriptors.size())) return false;
    }
    return true;
}
namespace {
uint32_t answer_handle(const NvnState& s, const Program& p, const Program::Answer& a) {
    const Stage& st = p.stages[a.stage];
    if (is_texel(a))
        return a.image ? descriptor_handle(s, st, st.info.image_buffer_descriptors[slot_of(a)])
                       : descriptor_handle(s, st, st.info.texture_buffer_descriptors[slot_of(a)]);
    return a.image ? descriptor_handle(s, st, st.info.image_descriptors[a.desc])
                   : descriptor_handle(s, st, st.info.texture_descriptors[a.desc]);
}
bool typed_image_buffer(const Program& p, const Program::Answer& a) {
    return a.image && p.stages[a.stage].info.image_buffer_descriptors[slot_of(a)].format != Shader::ImageFormat::Typeless;
}
uint8_t answer_of(const Program& p, const Program::Answer& a, uint32_t handle) {
    if (is_texel(a)) return texel_answer(handle, a.image, typed_image_buffer(p, a));
    return a.image ? (uint8_t)(handle ? texture_answer(handle) & 0x80 : 0xFF) : texture_answer(handle);
}
// Only ignore an answer bit when the translated module already has the corresponding type.
// Keep the entries themselves: handle/version tracking and binding-stage masks still use them.
uint8_t canonical_answer(const Program& p, const Program::Answer& a, uint8_t type) {
    static const bool strict = [] {
        const char* capture = getenv("RX_VK_CAPTURE");
        return capture && atoi(capture) == 0;
    }();
    if (strict) return type;
    const auto& info = p.stages[a.stage].info;
    if (is_texel(a)) {   // (longshot) a texel buffer descriptor's codec
        if (!a.image) return type;
        const auto& d = info.image_buffer_descriptors[slot_of(a)];
        // (a typed access reads and writes a view of the format it declares, no codec; an untyped one of an integer format's
        // own view has the module the descriptor's is_integer made, U32 for either sign)
        if (d.format != Shader::ImageFormat::Typeless) return (uint8_t)Shader::TexelCodec::Native;
        return type == (uint8_t)Shader::TexelCodec::NativeSint ? (uint8_t)Shader::TexelCodec::NativeUint : type;
    }
    if (a.image) {
        const auto& d = info.image_descriptors[a.desc];
        if (d.is_integer) {
            switch (d.format) {
            case Shader::ImageFormat::R8_UINT:
            case Shader::ImageFormat::R16_UINT:
            case Shader::ImageFormat::R32_UINT:
            case Shader::ImageFormat::R32G32_UINT:
            case Shader::ImageFormat::R32G32B32A32_UINT:
                return 0x80;
            default:
                break;
            }
        }
    } else {
        const auto& d = info.texture_descriptors[a.desc];
        // (the type is the instruction's own, texture_pass.cpp: whatever is bound there runs the same module through the same
        // view (vk_draw.cpp's view_type(d.type)), so its dimension is no answer. A rectangle and a buffer still are: the pass
        // rewrites an implicit 2D sample and a 1D fetch for them)
        const uint8_t dim = type & 0x7f;
        if (d.type_fixed && dim != (uint8_t)Shader::TextureType::Color2DRect && dim != (uint8_t)Shader::TextureType::Buffer)
            type = (uint8_t)((type & 0x80) | (uint8_t)d.type);
        if (d.is_depth && !d.is_integer) return type & 0x7f;
    }
    return type;
}

}  // namespace
uint64_t answers_hash(const Program& p) {
    uint64_t h = 0;
    for (const Program::Answer& a : p.answers)
        h = (h ^ ((uint64_t)a.stage << 32 | (uint64_t)a.desc << 16 | (uint64_t)a.type << 1 | (uint64_t)a.image)) * 1099511628211ull;
    return h;
}
uint64_t answers_hash_of(const std::vector<Program::Answer>& answers) {   // (longshot: answers no program holds)
    Program q;
    q.answers = answers;
    return answers_hash(q);
}
SegSig seg_sig(std::vector<SegSig::Entry> entries) {
    const auto same = [](const SegSig::Entry& a, const SegSig::Entry& b) {
        return a.stage == b.stage && a.e.kind == b.e.kind && a.e.desc == b.e.desc;
    };
    std::sort(entries.begin(), entries.end(), [](const SegSig::Entry& a, const SegSig::Entry& b) {
        if (a.stage != b.stage) return a.stage < b.stage;
        if (a.e.kind != b.e.kind) return a.e.kind < b.e.kind;
        return a.e.desc < b.e.desc;
    });
    SegSig sig;
    for (const SegSig::Entry& e : entries) {
        if (!sig.entries.empty() && same(sig.entries.back(), e)) sig.entries.back().e.pieces = std::max(sig.entries.back().e.pieces, e.e.pieces);
        else sig.entries.push_back(e);
    }
    uint64_t h = 0xcbf29ce484222325ull;
    for (const SegSig::Entry& e : sig.entries)
        h = (h ^ ((uint64_t)e.stage << 32 | (uint64_t)e.e.kind << 24 | (uint64_t)e.e.desc << 8 | e.e.pieces)) * 1099511628211ull;
    sig.hash = sig.entries.empty() ? 0 : h ? h : 1;
    return sig;
}
uint64_t seg_variant(uint64_t plain_variant, uint64_t seg_hash) {
    return seg_hash ? ((plain_variant ^ seg_hash) * 1099511628211ull) | (1ull << 63) : plain_variant;
}
// (longshot) An answer's stage as every GPU numbers it: the mesh fallback's program has a generated vertex stage after its mesh stage
// ((task,) mesh, vertex, fragment), which asks nothing; a native mesh program has none ((task,) mesh, fragment). Counted without it,
// the fragment stage's answers are the same on both, and so is the variant's hash (the pipeline state list, vk_draw.cpp)
namespace {
size_t generated_stage(const Program& p) {
    if (p.fallback)
        for (size_t k = 0; k < p.stages.size(); k++)
            if (p.stages[k].vk_stage == VK_SHADER_STAGE_VERTEX_BIT) return k;
    return SIZE_MAX;
}
}  // namespace
std::vector<Program::Answer> answers_portable(const Program& p) {
    const size_t g = generated_stage(p);
    std::vector<Program::Answer> out = p.answers;
    for (Program::Answer& a : out)
        if (a.stage > g) a.stage--;
    return out;
}
std::vector<Program::Answer> answers_here(const Program& p, std::vector<Program::Answer> portable) {
    const size_t g = generated_stage(p);
    for (Program::Answer& a : portable)
        if (a.stage >= g) a.stage++;
    return portable;
}
uint64_t portable_variant(const Program& p) {   // (a segmented variant's: its signature mixed in, as its own variant has it)
    return generated_stage(p) == SIZE_MAX ? p.variant : seg_variant(answers_hash_of(answers_portable(p)), p.seg.hash);
}
namespace {
/// What an unbound slot answers: the type its instruction declares (record_answers; program_find_plain looks for a variant whose
/// slots all answer it)
uint8_t declared_answer(const Program& p, size_t stage, size_t desc, bool image) {
    const auto& info = p.stages[stage].info;
    if (image) return (uint8_t)(info.image_descriptors[desc].is_integer ? 0x80 : 0);
    const auto& d = info.texture_descriptors[desc];
    return (uint8_t)((uint8_t)d.type | (d.is_integer ? 0x80 : 0));
}
/// (longshot) An unbound image buffer descriptor's codec: the one of its plain declaration (an untyped one's U32 texels,
/// NativeUint, when its instruction made it integer; Native otherwise). An unbound texture buffer's is Native (F32 texels)
uint8_t declared_image_buffer(const Shader::ImageBufferDescriptor& d) {
    return (uint8_t)(d.format == Shader::ImageFormat::Typeless && d.is_integer ? Shader::TexelCodec::NativeUint
                                                                               : Shader::TexelCodec::Native);
}
uint8_t declared_of(const Program& p, const Program::Answer& a) {
    if (!is_texel(a)) return declared_answer(p, a.stage, a.desc, a.image);
    return a.image ? declared_image_buffer(p.stages[a.stage].info.image_buffer_descriptors[slot_of(a)])
                   : (uint8_t)Shader::TexelCodec::Native;
}
// (an unbound slot answers what the instruction itself says: nothing to tell the variants apart by, and a program prepared before
// the game, with nothing bound at all, comes out as the plain variant of each of its slots)
// (longshot) textures: the texture and storage image answers too (the translation asked about them, or was given answers); texel:
// the translation's texel buffer codecs (texel_entries), after them, as every recording has them. A variant given answers keeps
// their texture and image answers as given, and takes the texel codecs it was translated with: the given ones where it had them
// (texel_entries took those), so a variant made from its own answers is the same variant; none on a GPU with texel codecs off
void record_answers(Program& p, const NvnState& s, bool textures, const std::vector<Program::Answer>& texel) {
    p.answers.clear();
    // (the pipeline state list's variant: the answers it was made with, numbered as every GPU numbers its stages: answers_portable)
    std::vector<Program::Answer> here;
    if (answers_in) here = answers_here(p, *answers_in);
    if (answers_in && answers_fit(p, here)) {
        for (const Program::Answer& a : here)
            if (!is_texel(a)) p.answers.push_back(a);
        for (Program::Answer a : texel) {
            a.type = canonical_answer(p, a, a.type);
            p.answers.push_back(a);
        }
        p.variant = answers_hash(p);
        return;
    }
    for (size_t k = 0; textures && k < p.stages.size(); k++) {
        const auto& list = p.stages[k].info.texture_descriptors;
        for (size_t i = 0; i < list.size(); i++)
            if (list[i].count == 1) {
                const uint32_t h = descriptor_handle(s, p.stages[k], list[i]);
                p.answers.push_back({(uint16_t)k, (uint16_t)i, h ? texture_answer(h) : declared_answer(p, k, i, false)});
            }
        const auto& images = p.stages[k].info.image_descriptors;
        for (size_t i = 0; i < images.size(); i++)
            if (images[i].count == 1) {
                const uint32_t h = descriptor_handle(s, p.stages[k], images[i]);
                const Program::Answer a{(uint16_t)k, (uint16_t)i, 0, true};
                p.answers.push_back({(uint16_t)k, (uint16_t)i, h ? answer_of(p, a, h) : declared_answer(p, k, i, true), true});
            }
    }
    p.answers.insert(p.answers.end(), texel.begin(), texel.end());
    for (Program::Answer& a : p.answers) a.type = canonical_answer(p, a, a.type);
    p.variant = answers_hash(p);
}
/// Whether the textures bound now answer what the variant's translation was told (a variant whose translation
/// asked nothing stands for any, and an unbound slot takes any)
bool still_valid(const NvnState& s, const Program& p) {
    for (const Program::Answer& a : p.answers) {
        const uint32_t h = answer_handle(s, p, a);
        if (h && canonical_answer(p, a, answer_of(p, a, h)) != canonical_answer(p, a, a.type)) return false;
    }
    return true;
}

/// (longshot) Stage `stage`'s texel buffer codecs (RuntimeInfo::texel_codecs; st: the stage as translated, its info and banks),
/// with their answers added to *answers: each count-1 texel buffer descriptor's codec, the one the variant was given when it was
/// given answers (answers_in: the pipeline state list, a segmented variant's plain), otherwise the one the texture bound now answers,
/// an unbound one's its declaration's (Native). An entry for each that changes the SPIR-V: a texture buffer's every codec but
/// Native, an image buffer's carrier codecs. Nothing with texel codecs off: the SPIR-V and the answers are as before them
std::vector<Shader::TexelEntry> texel_entries(const NvnState& s, const Program& p, const Stage& st, size_t stage,
                                              std::vector<Program::Answer>* answers) {
    std::vector<Shader::TexelEntry> entries;
    if (!texel_codecs_on()) return entries;
    std::vector<Program::Answer> given;
    if (answers_in) given = answers_here(p, *answers_in);
    const auto add = [&](bool image, size_t i, uint32_t handle, bool typed) {
        Program::Answer a{(uint16_t)stage, (uint16_t)(i | Program::kTexelAnswer), 0, image};
        bool from_given = false;
        for (const Program::Answer& g : given)
            if (g.stage == a.stage && g.desc == a.desc && g.image == image && g.type < (uint8_t)Shader::TexelCodec::Count &&
                (!image || !typed || g.type == (uint8_t)Shader::TexelCodec::Native))
                a.type = g.type, from_given = true;
        if (!from_given) {
            const uint8_t live = texel_answer(handle, image, typed);
            a.type = live != 0xFF ? live
                     : image      ? declared_image_buffer(st.info.image_buffer_descriptors[i])
                                  : (uint8_t)Shader::TexelCodec::Native;
        }
        answers->push_back(a);   // (record_answers makes it canonical)
        const auto codec = (Shader::TexelCodec)a.type;
        if (image ? Shader::IsTexelCarrierCodec(codec) : codec != Shader::TexelCodec::Native)
            entries.push_back({image ? Shader::SegEntry::Kind::ImgBuf : Shader::SegEntry::Kind::TexBuf, (u16)i, codec});
    };
    const auto& texbufs = st.info.texture_buffer_descriptors;
    for (size_t i = 0; i < texbufs.size(); i++)
        if (texbufs[i].count == 1) add(false, i, descriptor_handle(s, st, texbufs[i]), false);
    const auto& imgbufs = st.info.image_buffer_descriptors;
    for (size_t i = 0; i < imgbufs.size(); i++)
        if (imgbufs[i].count == 1)
            add(true, i, descriptor_handle(s, st, imgbufs[i]), imgbufs[i].format != Shader::ImageFormat::Typeless);
    return entries;
}

} // namespace
std::mutex shader_mu;
std::unordered_map<uint64_t, std::vector<std::unique_ptr<Program>>> programs;   // by the stages' code keys
namespace {
std::unordered_map<uint64_t, std::vector<SharedCode>> codes;                          // by program serial
/// (longshot) A released program's code while a recording or a queue's state may bind it (HOS_NVN_PROG_KEEP, host/nvn_native.c):
/// the stages' bytes read at the release on the game's thread (program_keep: a recording may have bound the program), and their
/// code lowered, or the code the draws before the release made (program_released). codes_of and cs_layout take it, never the
/// program's memory, which the game may have written since: a recording made before the release and replayed after it draws
/// with the program as it was. A stage whose bytes did not read at the release has no code here (bytes holds the others), unless
/// a draw before the release lowered it: its draws go without it, as a live read that fails. The code the draws made is the
/// serial's code, as program_for's picks by serial have it, and a kept compute stage's layout is its code's control section
/// (kept_control). Let go at a present once no live recording binds the program and no queue's
/// state has it bound, its code by serial with it (program_kept_drop)
struct Kept {
    std::vector<StageBytes> bytes;
    std::vector<SharedCode> lowered;
    size_t size = 0;   // (bytes' bytes)
};
std::mutex kept_mu;   // (alone: the game's thread adds, and shader_mu is held through whole translations; taken after it)
std::unordered_map<uint64_t, Kept> kept;   // by program serial
bool kept_codes(uint64_t serial, std::vector<SharedCode>& v) {   // (shader_mu held)
    std::vector<StageBytes> bytes;
    {
        std::lock_guard lk(kept_mu);
        const auto it = kept.find(serial);
        if (it == kept.end()) return false;
        if (!it->second.lowered.empty()) return v = it->second.lowered, true;
        bytes = it->second.bytes;
    }
    for (StageBytes& b : bytes)
        if (auto code = lower_stage(std::move(b))) v.push_back(std::move(code));
    std::lock_guard lk(kept_mu);
    if (const auto it = kept.find(serial); it != kept.end() && it->second.lowered.empty()) it->second.lowered = v;
    return true;
}
const Shader::Profile& profile() {
    static const Shader::Profile p = make_profile();
    return p;
}

/// The profile of a stage pinned to 32 lanes (compute, and the mesh fallback's compute stages, pin_subgroup): the guest's warp
/// is the host's there, so the short path for warp ops, as before. The long one in every compute program made their SPIR-V new
/// and longer: the driver's cache had none of it, and AMD compiled the shaders for hours
const Shader::Profile& profile_pinned(uint64_t invocations = 64) {
    // (the mesh fallback's task and mesh programs run as compute shaders: the compute stage's subgroups are theirs)
    static const auto as_compute = [](Shader::Profile q) {
        for (const Shader::Stage s : {Shader::Stage::Task, Shader::Stage::Mesh}) {
            const uint32_t bit = 1u << static_cast<uint32_t>(s);
            q.supported_subgroup_stages = (dev.subgroup_stages & VK_SHADER_STAGE_COMPUTE_BIT) ? q.supported_subgroup_stages | bit
                                                                                             : q.supported_subgroup_stages & ~bit;
        }
        return q;
    };
    static const Shader::Profile p = [] {
        Shader::Profile q = profile();
        q.warp_size_potentially_larger_than_guest = false, q.max_subgroup_size = 32;
        return as_compute(q);
    }();
    static const Shader::Profile u = as_compute(profile());
    // (a workgroup 32-lane subgroups cannot cover is not pinned, pins_32: its program takes the long path)
    return pins_32(VK_SHADER_STAGE_COMPUTE_BIT, invocations) ? p : u;
}

/// The profile of a graphics stage: one the GPU pins to 32 lanes as well (pin_subgroup: RDNA2's and RDNA3's fragment, task
/// and mesh stages, requiredSubgroupSizeStages 0xf0) keeps main's short path; only the ones it cannot pin (the vertex stage
/// there, every graphics stage on RDNA1's 0x20) take the long one. The fragment shuffle fallback stays in both: it is AMD's
/// compiler, not the lanes. RX_VK_WARP64 still sets every graphics stage
const Shader::Profile& profile_graphics(VkShaderStageFlags stage) {
    static const Shader::Profile pinned = [] {
        Shader::Profile q = profile();
        q.warp_size_potentially_larger_than_guest = false, q.max_subgroup_size = 32;
        return q;
    }();
    static const bool forced = getenv("RX_VK_WARP64") != nullptr;
    return !forced && pins_32(stage) ? pinned : profile();
}

const std::vector<SharedCode>& codes_of(const NvnState& s) {
    auto& v = codes[s.prog.serial];
    if (v.empty() && !kept_codes(s.prog.serial, v)) {
        std::vector<StageBytes> read;
        for (uint32_t i = 0; i < s.prog.nstage && i < 6; i++)
            if (StageBytes b; read_stage_bytes(s.prog.sd[i], b, host->gpu_read)) read.push_back(std::move(b));
        // (released during that read, on the game's thread: the game may have written the memory since; the bytes read at
        // the release, then, and nothing lowered or dumped from this read)
        if (!kept_codes(s.prog.serial, v))
            for (StageBytes& b : read)
                if (auto code = lower_stage(std::move(b))) v.push_back(std::move(code));
    }
    return v;
}

/// (longshot) Header-only stage metadata by serial (shader_mu held): reuses created_codes or
/// reads headers without running Ampere::LowerToMaxwellRules(), which is only needed on a
/// cache miss that must translate the program.
std::unordered_map<uint64_t, std::vector<SharedCode>> code_heads;
Code parse_code_head(const uint8_t* ctl, const std::vector<uint8_t>& area, uint64_t key);
Code read_code_head(const nvn_stage_data& sd);
bool created_code_heads(uint64_t serial, std::vector<SharedCode>& v);
bool kept_code_heads(uint64_t serial, std::vector<SharedCode>& v) {   // (shader_mu held)
    std::vector<StageBytes> bytes;
    {
        std::lock_guard lk(kept_mu);
        const auto it = kept.find(serial);
        if (it == kept.end()) return false;
        if (!it->second.lowered.empty()) return v = it->second.lowered, true;
        bytes = it->second.bytes;
    }
    for (const StageBytes& b : bytes) {
        Code c = parse_code_head(b.control.data(), b.area, b.key);
        if (c.ok) v.push_back(std::make_shared<const Code>(std::move(c)));
    }
    return true;
}
const std::vector<SharedCode>& codes_head_of(const NvnState& s) {
    auto env_active = [](const char* name, bool dash_off = false) {
        const char* v = getenv(name);
        return v && *v && (!dash_off || std::strcmp(v, "-") != 0);
    };
    static const bool need_full = env_active("RX_VK_DUMP_STAGES") || env_active("RX_VK_DUMP_NATIVE") ||
                                  env_active("RX_VK_REJECT_STAGES") || env_active("RX_VK_REJECT_KEYS", true) ||
                                  env_active("RX_VK_LOWER_SKIP");
    if (need_full) return codes_of(s);
    if (const auto it = codes.find(s.prog.serial); it != codes.end() && !it->second.empty()) return it->second;
    auto& v = code_heads[s.prog.serial];
    if (v.empty() && !kept_code_heads(s.prog.serial, v) && !created_code_heads(s.prog.serial, v)) {
        std::vector<SharedCode> read;
        for (uint32_t i = 0; i < s.prog.nstage && i < 6; i++)
            if (Code c = read_code_head(s.prog.sd[i]); c.ok) read.push_back(std::make_shared<const Code>(std::move(c)));
        if (!kept_code_heads(s.prog.serial, v)) v = std::move(read);
    }
    return v;
}

std::atomic<int64_t> st_translated, st_failed, st_translate_ns;
// (longshot) The "not translated" lines name 30 programs each, so that a log is not flooded; these count every program each
// line stands for, the ones past its 30 too, and shader_fail_lines logs them after the preparation's "N failed". Each failure
// st_failed counts is in exactly one of them: a Mac start's "70 failed" named 31 programs, and the other 39 networks left out
// were counted nowhere
constexpr int64_t kFailNamed = 30;
std::atomic<int64_t> st_left_out, st_not_translated, st_mesh_not_translated, st_stage_failed;
std::atomic<int64_t> st_translate_wait_ns;   // (the translations a draw waited for, program_pick: the performance summary's hitches)

} // namespace

Shader::AttributeType attribute_type_of(uint32_t vattr) {
    // (NVN vertex formats: the integer ones read as integers, everything else as float)
    const nvn_va_st a = *reinterpret_cast<const nvn_va_st*>(&vattr);
    switch (a.fmt) {
    case NVN_FORMAT_R8UI: case NVN_FORMAT_RG8UI: case NVN_FORMAT_RGB8UI: case NVN_FORMAT_RGBA8UI:
    case NVN_FORMAT_R16UI: case NVN_FORMAT_RG16UI: case NVN_FORMAT_RGB16UI: case NVN_FORMAT_RGBA16UI:
    case NVN_FORMAT_R32UI: case NVN_FORMAT_RG32UI: case NVN_FORMAT_RGB32UI: case NVN_FORMAT_RGBA32UI:
    case NVN_FORMAT_RGB10A2UI:
        return Shader::AttributeType::UnsignedInt;
    case NVN_FORMAT_R8I: case NVN_FORMAT_RG8I: case NVN_FORMAT_RGB8I: case NVN_FORMAT_RGBA8I: case NVN_FORMAT_R16I:
    case NVN_FORMAT_RG16I: case NVN_FORMAT_RGB16I: case NVN_FORMAT_RGBA16I: case NVN_FORMAT_R32I: case NVN_FORMAT_RG32I:
    case NVN_FORMAT_RGB32I: case NVN_FORMAT_RGBA32I: case NVN_FORMAT_RGB10A2I:
        return Shader::AttributeType::SignedInt;
    case NVN_FORMAT_RGB10A2_UI2F: return Shader::AttributeType::UnsignedScaled;
    case NVN_FORMAT_RGB10A2_I2F: return Shader::AttributeType::SignedScaled;
    default:
        if (a.fmt >= NVN_FORMAT_R8_UI2F && a.fmt <= NVN_FORMAT_RGBA32_I2F)
            return (a.fmt - NVN_FORMAT_R8_UI2F) & 1 ? Shader::AttributeType::SignedScaled : Shader::AttributeType::UnsignedScaled;
        return Shader::AttributeType::Float;
    }
}

namespace {
const Shader::ProgramHeader& header_of(const Code& c) {
    return *reinterpret_cast<const Shader::ProgramHeader*>(c.sph);
}
/// The colour output types a fragment program can tell apart: those of the targets it writes. They were all in the program's key,
/// and the same program drawn with another integer target it never writes was another program
void written_types(const Code* fs, const uint8_t color_types[8], uint8_t out[8]) {
    for (int i = 0; i < 8; i++) out[i] = fs && header_of(*fs).ps.HasOutputComponents(i) ? color_types[i] : 0;
}
/// A vertex and fragment program's key: their code, and the vertex input and colour output types that change what they translate to
/// (longshot) The mods' CURVE hook this fragment stage's program may take (program_hooks.h, ir_opt/curve_pass.h), or null:
/// its code holds the hook's constants. In its key, so a hook's change translates only the programs it may take, and
/// every other program keeps its key and its cache
static_assert(Shader::Optimization::kCurveImm == GAME_CURVE_IMM && Shader::Optimization::kCurveSelect == GAME_CURVE_SELECT &&
                  Shader::Optimization::kCurveAnd == GAME_CURVE_AND && Shader::Optimization::kCurveInputs == GAME_CURVE_INPUTS,
              "ir_opt/curve_pass.h's operations are game/game.h's");
std::shared_ptr<const program_hooks::Curve> curve_for(const Code* fs) {
    if (!fs || !fs->has_words) return nullptr;
    const program_hooks::Table* t = program_hooks_now();
    return t && !t->curves.empty() ? t->curve_for(fs->words) : nullptr;
}
uint64_t graphics_key(const Code& vs, const Code* fs, const uint32_t vattr[16], const uint8_t color_types[8],
                      const program_hooks::Curve* curve = nullptr) {
    uint64_t key = vs.key ^ (fs ? fs->key * 31 : 0);
    if (curve) key = hash_bytes(&curve->hash, sizeof curve->hash, hash_bytes("curve", 5, key));
    for (int i = 0; i < 16; i++) {
        const auto used = header_of(vs).vtg.InputGeneric((size_t)i);
        const bool read = used[0] || used[1] || used[2] || used[3];
        key = key * 1099511628211ull ^ (uint64_t)(read ? attribute_type_of(vattr[i]) : Shader::AttributeType::Float) << i;
    }
    uint8_t written[8];
    written_types(fs, color_types, written);
    return hash_bytes(written, 8, key);
}
uint64_t mesh_key(const Code* task, const Code& mesh, const Code* fs, const Code* prim, const uint8_t color_types[8]) {
    uint64_t key = hash_bytes("mesh", 4, mesh.key);
    if (task) key = key * 1099511628211ull ^ task->key;
    if (fs) key = key * 1099511628211ull ^ fs->key;
    if (prim) key = hash_bytes(prim->sph, sizeof prim->sph, key);
    uint8_t written[8];
    written_types(fs, color_types, written);
    return hash_bytes(written, 8, key);
}
} // namespace

void log_program_stages(const NvnState& s, const char* why) {
    {
        std::lock_guard lk(kept_mu);   // (released: its memory is the game's again, not read for a log)
        if (kept.count(s.prog.serial)) {
            logf("vk: %s: program %llx, released: its kept code", why, (unsigned long long)s.prog.serial);
            return;
        }
    }
    char line[1024];
    int n = snprintf(line, sizeof line, "vk: %s: program %llx, %u stages:", why, (unsigned long long)s.prog.serial,
                     s.prog.nstage);
    for (uint32_t i = 0; i < s.prog.nstage && i < 6 && n < (int)sizeof line - 32; i++) {
        uint8_t ctl[0x60]{};   // (read as a release reads: no page committed, nothing dumped; a log only)
        host->nvn_gpu_snapshot(s.prog.sd[i].control, ctl, sizeof ctl);
        uint16_t st = 0;
        uint32_t magic = 0;
        std::memcpy(&magic, ctl, 4);
        std::memcpy(&st, ctl + 0x56, 2);
        StageBytes b;
        const Code c = read_stage_bytes(s.prog.sd[i], b, host->nvn_gpu_snapshot) ? parse_code(b.control.data(), b.area, b.key) : Code{};
        uint32_t sph0 = 0;
        if (c.ok && !c.code.empty()) std::memcpy(&sph0, c.code.data(), 4);
        n += snprintf(line + n, sizeof line - n, " [%u: stage %u%s, code %#llx, sph type %u bits24-25 %u, isbe %d payload %u]",
                      i, st, magic == kControlMagic ? "" : " ?", (unsigned long long)s.prog.sd[i].data,
                      (sph0 >> 10) & 0xf, (sph0 >> 24) & 3, (int)c.isbe, c.payload_bytes);
    }
    logf("%s", line);
}

namespace {

/// RX_VK_IR=<program key>[,...] (hex, a prefix is enough): the stages' Eden IR written to ir_<key>_<stage>.txt in the
/// working folder when the program is translated (diagnostics)
void dump_ir(const Program& p, const char* stage, const Shader::IR::Program& prog, uint64_t code_key = 0) {
    static const char* want = getenv("RX_VK_IR");
    if (!want) return;
    char key[24], alt[24];
    snprintf(key, sizeof key, "%016llx", (unsigned long long)p.key);
    snprintf(alt, sizeof alt, "%016llx", (unsigned long long)code_key);   // (longshot: or the stage code's own key)
    bool match = false;
    for (const char* q = want; *q;) {
        const char* e = q;
        while (*e && *e != ',') e++;
        if (e > q && (!strncmp(key, q, (size_t)(e - q)) || (code_key && !strncmp(alt, q, (size_t)(e - q))))) match = true;
        q = *e ? e + 1 : e;
    }
    if (!match) return;
    char path[96];
    snprintf(path, sizeof path, "ir_%s_%s.txt", key, stage);
    if (FILE* f = fopen(path, "w")) {
        const std::string text = Shader::IR::DumpProgram(prog);
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
        logf("vk: IR of program %s, %s stage, written to %s", key, stage, path);
    }
}

/// Translates a program variant's stages into p (on a worker for graphics programs: s and the codes are copies)

// (longshot) RX_VK_MESH_NOCULL=<task shader code key prefixes,...>, off unless set. The game's meshlet
// culling task shader walks every cell of a coarse depth grid its meshlet covers, reading four words a cell from c3 by a
// dynamic index: on RDNA 2 one draw runs past the kernel's 10 s and the GPU is reset. Its answer is
// visible = (result & 1) | (c3[2320] & 4), bit 4 being the game's own "draw everything". That comparison becomes true,
// and dead code elimination takes the grid walk with it: every meshlet is drawn (the rasterizer clips what is off
// screen), none is left out; RX_VK_SKIP_CODE left these programs out instead, and their models with them. The Steam
// Deck plays with RX_VK_MESH_NOCULL=2c56dc1006942f74. A name under RX_VK_MESH, so the program cache starts
// again when it changes.
// On Apple (Metal through MoltenVK) the grid walk answers "hidden" for models in plain view: the boulder over Kokiri
// Forest's cave entrance and part of a house went missing for runs of frames, with the GPU's occlusion queries
// (RX_VK_OCC_QUERIES=0) and the host occlusion rasterizer (HOS_NATIVE_OCC_RASTER=0) ruled out. Culling off drew them in
// every frame for about 1.5% of the frame rate, so Apple takes the Deck's list by default (RX_VK_MESH_NOCULL=0: culling on).
constexpr const char* kMeshNocullList = "2c56dc1006942f74";   // (dev.policy.mesh_nocull_list's default list)
const char* mesh_nocull_default() { return dev.policy.mesh_nocull_list ? kMeshNocullList : ""; }
bool mesh_nocull_wanted(uint64_t code_key) {
    static const std::string list = getenv("RX_VK_MESH_NOCULL") ? getenv("RX_VK_MESH_NOCULL") : mesh_nocull_default();
    if (list.empty() || list == "0") return false;
    char hex[24];
    snprintf(hex, sizeof hex, "%016llx", (unsigned long long)code_key);
    for (size_t at = 0; at < list.size();) {
        const size_t e = list.find(',', at);
        const std::string k = list.substr(at, e == std::string::npos ? std::string::npos : e - at);
        if (!k.empty() && !strncmp(hex, k.c_str(), k.size())) return true;
        at = e == std::string::npos ? list.size() : e + 1;
    }
    return false;
}

} // namespace
uint32_t mesh_fallback_layout() {
    static const uint32_t layout = [] {
        const mesh_rule::Choice c = mesh_rule::fb_layout(getenv("RX_VK_MESH_FB_LAYOUT"));
        // (once, on a GPU that translates a fallback program: which layout its records take, set or not)
        logf("vk: mesh fallback records: %s (%s)",
             c.mode == 2 ? "packed four lines (#1477 BC-1a; programs with per-primitive lines take line after line)"
                         : c.mode == 1 ? "line after line (soa)" : "record after record (aos)",
             c.why);
        return (uint32_t)c.mode;
    }();
    return layout;
}
namespace {

bool reads_c3_2320_bit4(const Shader::IR::Value& v) {   // (BitwiseAnd32 of #4 and GetCbufU32 #3, #2320, through Identity)
    using namespace Shader::IR;
    const Value r = v.Resolve();
    if (r.IsImmediate()) return false;
    const Inst* and_ = r.InstRecursive();
    if (and_->GetOpcode() != Opcode::BitwiseAnd32) return false;
    bool four = false, cbuf = false;
    for (size_t i = 0; i < 2; i++) {
        const Value a = and_->Arg(i).Resolve();
        if (a.IsImmediate()) {
            four = four || a.U32() == 4;
            continue;
        }
        const Inst* c = a.InstRecursive();
        if (c->GetOpcode() != Opcode::GetCbufU32) continue;
        const Value bank = c->Arg(0).Resolve(), off = c->Arg(1).Resolve();
        cbuf = cbuf || (bank.IsImmediate() && off.IsImmediate() && bank.U32() == 3 && off.U32() == 2320);
    }
    return four && cbuf;
}

void mesh_nocull(Shader::IR::Program& program, uint64_t code_key) {
    using namespace Shader::IR;
    if (!mesh_nocull_wanted(code_key)) return;
    int made = 0;
    for (Block* block : program.blocks)
        for (Inst& inst : block->Instructions()) {
            if (inst.GetOpcode() != Opcode::INotEqual) continue;
            const Value zero = inst.Arg(1).Resolve();
            if (!zero.IsImmediate() || zero.U32() != 0) continue;
            const Value orv = inst.Arg(0).Resolve();
            if (orv.IsImmediate()) continue;
            const Inst* o = orv.InstRecursive();
            if (o->GetOpcode() != Opcode::BitwiseOr32) continue;
            if (!reads_c3_2320_bit4(o->Arg(0)) && !reads_c3_2320_bit4(o->Arg(1))) continue;
            inst.ReplaceUsesWith(Value{true});
            made++;
        }
    if (made) Shader::Optimization::DeadCodeEliminationPass(program);
    static std::atomic<int> told{0};
    if (told++ < 8)
        logf("vk: task code %016llx: culling %s (RX_VK_MESH_NOCULL)", (unsigned long long)code_key,
             made ? "off, every meshlet drawn" : "pattern not found, left as it is");
}

// Simulated turf's renderer-owned lists and runtime caps (ir_opt/sim_turf_pool_pass.h; vk_draw.cpp sim_turf_private_binding).
void sim_turf_pools(Shader::IR::Program& program, uint64_t code_key, bool actor_turf) {
    if (!actor_turf) return;
    const std::string what = Shader::Optimization::SimTurfPools(program, code_key);
    if (what.empty()) return;
    if (what.find("made larger") != std::string::npos) Shader::Optimization::DeadCodeEliminationPass(program);
    static std::atomic<int> told{0};
    if (told++ < 32) logf("vk: simulated turf: program %016llx: %s", (unsigned long long)code_key, what.c_str());
}

// (longshot) A fragment program runs after its depth and stencil tests (EarlyFragmentTests) when the game asks for it
// (Code::early_fragment_tests), as the hardware does: the fragments the tests reject make no stores. Vulkan otherwise runs a
// program that stores before its tests, and every fragment's stores counted. The camera fade's occluder test (80x44, one draw
// an object, its fragments in front of Link counted with atomics) then counted the fence behind Link as in front of him, and
// the game drew that fence after the fog, crisp against the warp's light (issue 1463). Not for a program that writes depth,
// which cannot be tested first. RX_VK_EARLY_FRAGMENT_TESTS=0: never, as before
bool early_fragment_tests_on() {
    static const bool on = [] {
        const char* e = getenv("RX_VK_EARLY_FRAGMENT_TESTS");
        return !(e && e[0] == '0');
    }();
    return on;
}
bool fragment_tests_early(const Code& fs, bool stores_frag_depth) {
    return fs.early_fragment_tests && !stores_frag_depth && early_fragment_tests_on();
}

// (longshot) What the program cache's records are good for, as far as the translation goes: this translator (LONGSHOT_SHADER_STAMP,
// builder/crates/build-compile) and what it is told of the GPU and the environment. The cache's own format and I/O are vk_progcache.cpp's, outside
// the stamp, with a version of their own (kProgramCacheFormat): a change to how the cache is read or scheduled no longer throws
// every player's translated programs away
} // namespace
bool sim_turf_pools_available() {
    static const bool enabled = env_on_or("RX_VK_SIM_TURF_POOLS", 1);
    return enabled && dev.push_descriptor && vkCmdPushDescriptorSetKHR && dev.max_push_descriptors >= 4;
}

bool sim_turf_pools_on() {
    return sim_turf_actor_selected() && sim_turf_pools_available();
}

uint64_t translator_stamp() {
    uint64_t h = 0xCBF29CE484222325ull;
    const auto add = [&h](const void* d, size_t n) {
        for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t*)d)[i]) * 1099511628211ull;
    };
    // (what translates shaders, builder/crates/build-compile: a rebuild of anything else keeps the cache. It was the DLL's bytes, and every build
    // lost it)
    const uint64_t translator = LONGSHOT_SHADER_STAMP;
    add(&translator, sizeof translator);
    const uint32_t depth = host->depth_minus_w() != 0;   // (d3zessete's PR 54: programs made in either depth mode are kept apart)
    add(&depth, sizeof depth);
    // (and a GPU's mesh shaders: a file of native task and mesh programs is no use to the compute fallback, nor its to one)
    const uint32_t mesh = (dev.mesh_shader ? 1u : 0u) | (dev.mesh_fallback ? 2u : 0u) |
                          (dev.task_mesh_fallback ? 4u : 0u) | (dev.mesh_only_fallback ? 8u : 0u) |
                          (profile().need_mesh_num_workgroups ? 16u : 0u);
    add(&mesh, sizeof mesh);
    // (and what of the GPU the translator is told (make_profile): its warps' lanes and the driver's shuffle workaround, and
    // which stages it pins to 32 lanes, which keep the short path: profile_graphics. An explicit warp override bypasses
    // the pinned graphics profile even if the base profile already has the requested width. The first three are the device
    // policy's (device_policy.h warp64, frag_shuffle_fallback) with their switches over them, as the profile has them)
    const uint32_t lanes[] = {profile().warp_size_potentially_larger_than_guest ? 1u : 0u, profile().max_subgroup_size,
                              profile().has_broken_spirv_fragment_shuffle ? 1u : 0u, (uint32_t)dev.sg32_stages,
                              getenv("RX_VK_WARP64") ? 1u : 0u,
                              // (and where the translation starts a storage binding: offsets are counted from there, so a cache
                              // made on a 16-aligned GPU is no use on a 64-aligned one in the same folder, a laptop's two GPUs)
                              (uint32_t)storage_binding_align()};
    add(lanes, sizeof lanes);
    // (and a GPU whose 32-lane subgroups cannot cover the largest guest workgroup, 1024 invocations: its larger compute programs
    // are not pinned, pins_32, and take the long path. Only then, so other GPUs keep their caches)
    if (dev.sg32_stages && 32ull * dev.max_workgroup_subgroups < 1024) add(&dev.max_workgroup_subgroups, sizeof dev.max_workgroup_subgroups);
    // (k10) f16 lowered to f32 on a GPU without f16 shaders (host_info): only then, so other GPUs keep their caches
    if (!dev.vk12.shaderFloat16) {
        const uint32_t no_f16 = 0x6e663136u;   // ("nf16")
        add(&no_f16, sizeof no_f16);
    }
    // (the records keep Shader::Info as it lies in memory: a cache written by another C++ library (the MSVC build's, then the
    // llvm-mingw one's libc++) has other layouts, and reading it crashed at start. The library and the sizes, so it starts again.
    // Only what a record holds as it lies: not Program's size, whose records are written field by field (vk_progcache.cpp
    // put_head, under kProgramCacheFormat and its static_asserts), so a member for the running game keeps every cache)
    const uint32_t abi[] = {(uint32_t)sizeof(Shader::Info), (uint32_t)sizeof(std::vector<uint32_t>),
#if defined(_LIBCPP_VERSION)
                            1u, (uint32_t)_LIBCPP_VERSION
#elif defined(_MSVC_STL_VERSION)
                            2u, (uint32_t)_MSVC_STL_VERSION
#elif defined(_GLIBCXX_RELEASE)
                            3u, (uint32_t)_GLIBCXX_RELEASE
#else
                            3u, 0u
#endif
    };
    add(abi, sizeof abi);
    // (the compute mesh path's record layout, as resolved: its default is mesh_mode.h's, which LONGSHOT_SHADER_STAMP does not
    // hold, so another default read the programs of the one before. Only where task and mesh programs take that path)
    if (dev.mesh_fallback || dev.task_mesh_fallback) {
        const uint32_t layout = mesh_fallback_layout();
        add(&layout, sizeof layout);
    }
    // (and early fragment tests left out, RX_VK_EARLY_FRAGMENT_TESTS=0: only then, so the default keeps one cache)
    if (!early_fragment_tests_on()) {
        const uint32_t no_early = 0x6e656674u;   // ("neft")
        add(&no_early, sizeof no_early);
    }
    // (and handle tables off, host_info: only then, so the GPUs that have them keep one cache)
    if (Shader::Backend::SPIRV::frag_nan_guard) {   // (the guard reaches storage image writes too, emit_spirv_image.cpp GuardStoredColor)
        const uint32_t store_guard = 0x6e736761u;   // ("nsga": and float atomic adds, emit_spirv_atomic.cpp)
        add(&store_guard, sizeof store_guard);
    }
    if (!handle_tables_on()) {
        const uint32_t no_tables = 0x6e687462u;   // ("nhtb")
        add(&no_tables, sizeof no_tables);
    }
    {   // (the translation's per-GPU settings, set by coopmat_init at device creation: AMD/Intel's invariant positions, the colour
        // NaN guard, the matrix layout measured on this device. Without them a cache made on one GPU was used on another (a laptop's
        // integrated and dedicated GPUs), and position_invariant / RX_VK_NAN_GUARD did nothing for programs already cached)
        using namespace Shader::Backend::SPIRV;
        const bool staged_b = mma_software && mma_software_staged_b && mma_software_full_subgroups;   // (vk_coopmat.cpp choose_staged_b)
        // (and the vendor fixes of the translation, device_policy.h: out-of-bounds fetches, NaN tests, the gather offset)
        const uint32_t flags = (position_invariant ? 1u : 0u) | (frag_nan_guard ? 2u : 0u) | (mma_software ? 4u : 0u) |
                               (global_table_loop ? 8u : 0u) | (fetch_bounds ? 16u : 0u) | (nan_bits ? 32u : 0u) |
                               (profile().need_gather_subpixel_offset ? 64u : 0u) | (fetch_bounds_buffers ? 128u : 0u) |
                               // (and the software multiplies' form, vk_coopmat.cpp choose_software_form: 0 for the loop, as before)
                               (mma_software ? mma_software_form << 8 | (mma_software_form && mma_software_quad ? 1024u : 0u) : 0u) |
                               (mesh_fallback_pages ? 2048u : 0u) | (mesh_fallback_global_attributes ? 4096u : 0u) |
                               (mesh_fallback_shared_warp ? 8192u : 0u) | (mesh_fallback_shared_warp_check ? 16384u : 0u) |
                               (mesh_fallback_strict_fmul ? 32768u : 0u) |
                               (mma_wmma16 ? 65536u : 0u) | (mma_wmma16_fast ? 131072u : 0u) |
                               // (graphics_table_loads is 0, 1 or 2: bits 19 and 20)
                               (mma_wmma16 && mma_wmma16_fused ? 262144u : 0u) | (uint32_t)graphics_table_loads << 19 |
                               // (and B through workgroup memory, bit 21, past graphics_table_loads' two; its limit below)
                               (staged_b ? 2097152u : 0u);
        add(&flags, sizeof flags);
        if (staged_b) add(&mma_software_staged_b, sizeof mma_software_staged_b);
        // (and the page table's vector loads as words, mma_layout.h table_split_vector_loads: only when on, so elsewhere the cache stays)
        if (table_split_vector_loads && graphics_table_loads) {
            const uint32_t split = 0x73706c74u;   // ("splt")
            add(&split, sizeof split);
        }
        // (and the demoted fragments' writes dropped, mma_layout.h demote_guard: only when on)
        if (Shader::Backend::SPIRV::demote_guard) {
            const uint32_t dg = 0x33677264u;   // ("drg3": SampleMask 0 at the end once demoted)
            add(&dg, sizeof dg);
        }
        // (and the default meshlet culling list, when one applies and RX_VK_MESH_NOCULL is unset: the variable itself is hashed below)
        if (!getenv("RX_VK_MESH_NOCULL") && *mesh_nocull_default()) {
            const uint32_t nc = 0x6c75636eu;   // ("ncul")
            add(&nc, sizeof nc);
        }
        // (and the task programs' mesh workgroup cap, the task_mesh_cap setting (RX_VK_TASK_CAP): only when set, so the default keeps one cache)
        if (task_mesh_cap) {
            const uint32_t cap[] = {0x74636170u, task_mesh_cap};   // ("tcap")
            add(cap, sizeof cap);
        }
        add(mma_order_a.data(), sizeof(uint32_t) * mma_order_a.size());
        add(mma_order_b.data(), sizeof(uint32_t) * mma_order_b.size());
        add(mma_order_c.data(), sizeof(uint32_t) * mma_order_c.size());
    }
    {   // (and the two rules translate_into reads from the device policy by themselves: the Deku Tree web's inlined loads and
        // the networks left out. Their rule was this file's text, so LONGSHOT_SHADER_STAMP held it; device_policy.h is no
        // file of that stamp, so the values are held here, or a rule changed there would leave the programs made by the old one)
        const uint32_t policy[] = {dev.policy.inline_deku_web_loads ? 1u : 0u, dev.policy.networks_left_out ? 1u : 0u};
        add(policy, sizeof policy);
    }
    // (and whether a float add is the GPU's own atomic (make_profile): a program made with OpAtomicFAddEXT is no use to a GPU
    // without it, nor one made with RX_VK_NATIVE_FADD=0's loop wanted back once it is native again)
    const uint32_t float_add = profile().support_float32_atomic_add ? 1u : 0u;
    add(&float_add, sizeof float_add);
    // (and which descriptor arrays the GPU indexes nonuniformly (make_profile): a program made with NonUniform on a storage image,
    // image buffer or texture buffer array and that kind's capability is no use to a GPU without the feature, nor one made
    // without them to a GPU that has it. Only when one is missing, so the GPUs that have all three keep one cache)
    if (const uint32_t missing = (profile().support_storage_image_array_nonuniform_indexing ? 0u : 1u) |
                                 (profile().support_uniform_texel_buffer_array_nonuniform_indexing ? 0u : 2u) |
                                 (profile().support_storage_texel_buffer_array_nonuniform_indexing ? 0u : 4u)) {
        const uint32_t no_nonuniform[] = {0x6e6e7561u, missing};   // ("nnua", and which)
        add(no_nonuniform, sizeof no_nonuniform);
    }
    // (and the float modes, 64-bit atomics and subgroup stages the GPU lacks (make_profile): only when one is missing, so the GPUs
    // that have them all keep their caches)
    {
        const Shader::Profile& p = profile();
        // (separate denorm behaviour gates only fp16 denorm modes, which the profile never turns on: not counted. Without native
        // mesh shaders, the fallback translates task and mesh programs with profile_pinned, the compute stage's: not counted)
        const uint32_t task_mesh = (1u << static_cast<uint32_t>(Shader::Stage::Task)) | (1u << static_cast<uint32_t>(Shader::Stage::Mesh));
        const uint32_t all_stages = ((1u << static_cast<uint32_t>(Shader::Stage::Mesh) << 1) - 1) & (dev.mesh_shader ? ~0u : ~task_mesh);
        if (const uint32_t missing = (p.support_fp32_signed_zero_nan_preserve ? 0u : 1u) |
                                     (p.support_fp16_signed_zero_nan_preserve ? 0u : 2u) | (p.support_fp32_denorm_preserve ? 0u : 4u) |
                                     (p.support_fp32_denorm_flush ? 0u : 8u) |
                                     (p.support_int64_atomics ? 0u : 32u) |
                                     ((p.supported_subgroup_stages & all_stages) == all_stages ? 0u : 64u)) {
            const uint32_t no_caps[] = {0x6e636170u, missing, p.supported_subgroup_stages};   // ("ncap", and which)
            add(no_caps, sizeof no_caps);
        }
    }
    // (longshot) and texel codecs on (texel_codecs_on, make_profile): texel buffers' codecs are in their variants' answers and an
    // integer format's own view gives U32 or S32 texels, so a cache made with them is no use without them, nor one made without
    // to a GPU with them. Only then, as the f16 word: GPUs that view every texel buffer format keep their caches
    if (profile().support_texel_codecs) {
        const uint32_t texel_codecs = 0x74786364u;   // ("txcd")
        add(&texel_codecs, sizeof texel_codecs);
    }
    // (longshot, NullShader) and the null descriptors' emulation (make_profile: Apple, no nullDescriptor): its programs guard their
    // storage accesses and read presence bits, which a GPU with nullDescriptor neither needs nor is pushed, and the other way about.
    // Only then, as the f16 word: every other GPU keeps its cache
    if (profile().emulate_null_descriptors) {
        const uint32_t null_descriptors = 0x6e6e756cu;   // ("nnul")
        add(&null_descriptors, sizeof null_descriptors);
    }
    // (longshot, TexOrder) and the reads stored in place (make_profile: MoltenVK and KosmicKrisp): its programs have a store and a
    // load after every storage image and image buffer read. Only then, as the f16 word: every other GPU keeps its cache
    if (profile().materialize_image_reads) {
        const uint32_t image_reads = 0x726f7264u;   // ("rord")
        add(&image_reads, sizeof image_reads);
    }
    // (longshot) and the nesting bound for MoltenVK (make_profile, msl_depth.h): only then, as the f16 word, so that other GPUs
    // keep their caches. "msl2": the model counts only the reads SPIRV-Cross certainly makes (msl_depth.cpp), so programs cached
    // under the first model's "msld", which missed chains through vector extracts, are translated again
    if (profile().bound_forwarded_depth) {
        const uint32_t msl_depth = 0x6d736c32u;   // ("msl2")
        add(&msl_depth, sizeof msl_depth);
        if (profile().bound_forwarded_conservative) {
            const uint32_t conservative = 0x6d736c63u;   // ("mslc": a MoltenVK other than the modeled 1.4.2; msl_scope.h's bound too)
            add(&conservative, sizeof conservative);
        }
    }
    // (longshot, CompileGaps) and the control flow nesting bound for MoltenVK (make_profile, msl_scope.h): only then, as the f16
    // word, so that other GPUs keep their caches, and programs cached without it (two refused for their 257th brace) are translated
    // again
    if (profile().bound_scope_nesting) {
        const uint32_t msl_scope = 0x6d736c62u;   // ("mslb")
        add(&msl_scope, sizeof msl_scope);
    }
    // (longshot, SubgroupVertex) and the stages translated with one-lane warps (make_profile: MoltenVK's vertex stages): only then,
    // as the f16 word, so that other GPUs keep their caches (the stages are the device's list everywhere, #1448: on MoltenVK alone)
    if (dev.driver_id == VK_DRIVER_ID_MOLTENVK) {
        const uint32_t one_lane[] = {0x73677631u, profile().supported_subgroup_stages};   // ("sgv1", and the stages with subgroups)
        add(one_lane, sizeof one_lane);
    }
    // (longshot, GmLoop) and the tables searched in loops by every global memory fallback (make_profile: MoltenVK and KosmicKrisp):
    // only then, as the f16 word, so that other GPUs keep their caches. Not the flags word's global_table_loop bit: that is Intel's
    // form, which leaves the 8/16-bit stores' and float adds' searches written out
    if (profile().search_tables_in_loops) {
        const uint32_t table_loops = 0x676d6c70u;   // ("gmlp")
        add(&table_loops, sizeof table_loops);
    }
    // (longshot, LocalMemBuffer) and local memory at computed offsets zeroed by a loop (make_profile: MoltenVK): only then, as the
    // f16 word, so that other GPUs keep their caches
    if (profile().zero_local_memory_by_loop) {
        const uint32_t local_zero = 0x6c7a6c70u;   // ("lzlp")
        add(&local_zero, sizeof local_zero);
    }
    // (RX_VK_GP_, not RX_VK_GP: that took RX_VK_GPL with it, which changes no translation, and switching the stage libraries on
    // threw the whole program cache away. What the libraries are good for is the prepare's second stamp, vk_draw.cpp warmed_stamp)
    // (and every other switch the translation reads: the storage buffer pass's (RX_VK_ALL_GLOBAL_PROGS) and the miss log's
    // buffer and block counters (RX_VK_MISS_LOG, RX_VK_BLOCK_PROBE): without them a switch did nothing for the programs
    // already cached. gpu/vk/tests/program/stamp_knobs.cpp checks the translator's switches against this list)
    // (not a name that is no longer a switch (switches.def's GONE rows: nothing reads it), though it begins as a family
    // here does: a run that still sets one keeps the cache of a run that does not)
    for (char** e = _environ; e && *e; e++) {
        const char* const eq = strchr(*e, '=');
        if (eq && switches::find_gone(std::string(*e, (size_t)(eq - *e)).c_str())) continue;
        // (RX_VK_GP_TABLE: what it does is graphics_table_loads, in the flags above; by its name too, setting it to the default
        // prepared every shader again)
        if (!strncmp(*e, "RX_VK_GP_TABLE=", 15)) continue;
        for (const char* pre : {"RX_VK_MMA", "RX_VK_NATIVE", "RX_VK_NAN", "RX_VK_NETWORK", "RX_VK_GP_", "RX_VK_FOLLOW", "RX_VK_NO_F16", "RX_VK_MESH", "RX_VK_MARKERS",
                                "RX_VK_ALL_GLOBAL_PROGS", "RX_VK_MISS_LOG", "RX_VK_BLOCK_PROBE", "RX_VK_TEXEL_CODECS", "EDEN_"})
            if (!strncmp(*e, pre, strlen(pre))) add(*e, strlen(*e));
    }
    return h;
}
// A rejection depends on the translator, switches and the device's matrix limits.
// Use a new filename so unscoped records from older builds are never read.
static std::string left_out_path() {
    using namespace Shader::Backend::SPIRV;
    uint64_t h = translator_stamp();
    const auto add = [&h](uint64_t v) {
        for (int i = 0; i < 8; i++, v >>= 8) h = (h ^ (v & 255)) * 1099511628211ull;
    };
    add(dev.props.vendorID), add(dev.props.deviceID), add(dev.props.driverVersion);
    add(mma_wmma16_full_subgroups), add(mma_wmma16_max_subgroups), add(mma_wmma16_shared_limit);
    const auto& p = profile();
    add(p.support_explicit_workgroup_layout), add(p.support_workgroup_layout_8bit_access), add(p.support_workgroup_layout_16bit_access);
    char name[64];
    snprintf(name, sizeof name, "longshot_left_out_%016llx.bin", (unsigned long long)h);
    return cache_path(name);
}

namespace {
/// (longshot) Stage stage's descriptors bound as pieces (Program::seg, by Program::stages index): its translation's
/// RuntimeInfo::segmented. None in the plain variant
std::vector<Shader::SegEntry> seg_entries(const Program& p, size_t stage) {
    std::vector<Shader::SegEntry> out;
    for (const SegSig::Entry& e : p.seg.entries)
        if (e.stage == stage) out.push_back(e.e);
    return out;
}
/// (longshot) texel_entries for the stage this translation is making (index p.stages.size()), before its Stage exists: its NVN
/// stage (whose banks its handles are read from), its c1 and its info as translated. None with texel codecs off or no texel buffer
std::vector<Shader::TexelEntry> stage_texel_entries(const NvnState& s, const Program& p, int nvn_stage, const std::vector<uint8_t>& c1,
                                                    const Shader::Info& info, std::vector<Program::Answer>* answers) {
    if (!texel_codecs_on() || (info.texture_buffer_descriptors.empty() && info.image_buffer_descriptors.empty())) return {};
    Stage st;
    st.nvn_stage = nvn_stage;
    st.c1 = c1;
    st.info = info;
    return texel_entries(s, p, st, p.stages.size(), answers);
}
/// (longshot, NullShader) Program::presence_words from the stages' Bindings (backend/bindings.h): ceil(presence / 32) when a stage
/// reads a presence bit (Profile::emulate_null_descriptors, Apple only), else 0. More words than the push constants hold after
/// PRESENCE_PUSH_OFFSET (maxPushConstantsSize) fail the program loudly: no layout could push what its stages read
void set_presence_words(Program& p, const Shader::Backend::Bindings& b) {
    const uint32_t words = b.presence_read ? (b.presence + 31) / 32 : 0;
    const uint32_t room = (dev.props.limits.maxPushConstantsSize - Shader::Backend::SPIRV::PRESENCE_PUSH_OFFSET) / 4;
    if (words > room) throw Shader::LogicError("{} presence words, past the push constants' {}", words, room);
    p.presence_words = static_cast<uint16_t>(words);
}

// (longshot, RX_VK_SPV_PROFILE: spirv_profile.h, reports/2026-11-14-spv-size.md) What the big modules translated in a run are made
// of, for Metal's slow compiles: RX_VK_SPV_PROFILE=1, modules over RX_VK_SPV_PROFILE_MIN SPIR-V words (100000). The log's switch
// alone: the SPIR-V is the same with it, so it is not in translator_stamp's list
bool spv_profile_on() {
    static const bool on = env_on("RX_VK_SPV_PROFILE");
    return on;
}
size_t spv_profile_min() {
    static const size_t min = [] {
        const int n = env_int("RX_VK_SPV_PROFILE_MIN", spirv_profile::kMinWords);
        return static_cast<size_t>(n < 0 ? spirv_profile::kMinWords : n);
    }();
    return min;
}
namespace spv_profiled {
/// Shader::Backend::SPIRV::EmitSPIRV, and with RX_VK_SPV_PROFILE on and a module over its size, the same program emitted again with
/// each Apple-only feature off (spirv_profile.h emit_measured), kept for the module's line (spv_profile_lines). Off: that one call
std::vector<uint32_t> EmitSPIRV(const Shader::Profile& profile, const Shader::RuntimeInfo& rt, Shader::IR::Program& program,
                                Shader::Backend::Bindings& bindings) {
    return spirv_profile::emit_measured(spv_profile_on(), spv_profile_min(), profile, rt, bindings,
                                        [&program](const Shader::Profile& q, const Shader::RuntimeInfo& r, Shader::Backend::Bindings& b) {
                                            return Shader::Backend::SPIRV::EmitSPIRV(q, r, program, b);
                                        });
}
} // namespace spv_profiled
/// (RX_VK_SPV_PROFILE) A line for each module of p over the size (spirv_profile.h line), where a translated program is kept: kind,
/// key, variant and stage as the precompile hand-off's slow compile line names them (its vk_draw.cpp compute_tag, graphics_tag, the
/// mesh fallback's)
void spv_profile_lines(const Program& p, const std::vector<std::vector<uint32_t>>& spirv) {
    if (!spv_profile_on() || spirv.size() != p.stages.size()) return;
    for (size_t k = 0; k < spirv.size(); k++) {
        if (spirv[k].size() <= spv_profile_min()) continue;
        const spirv_profile::FeatureWords features = spirv_profile::take(spirv[k].data(), spirv[k].size());
        bool cap_line = false;
        const int n = spirv_profile::take_line(&cap_line);
        if (cap_line) logf("%s", spirv_profile::cap_reached().c_str());
        if (!n) continue;
        if (n == 1) logf("%s", spirv_profile::intro(spv_profile_min()).c_str());
        const VkShaderStageFlags vs = p.stages[k].vk_stage;
        const char* kind = p.compute                                     ? "compute"
                           : p.fallback && vs == VK_SHADER_STAGE_COMPUTE_BIT ? "mesh fallback"
                           : p.fallback                                  ? "mesh fallback graphics"
                                                                         : "graphics";
        const char* stage = vs == VK_SHADER_STAGE_COMPUTE_BIT    ? "compute"
                            : vs == VK_SHADER_STAGE_VERTEX_BIT   ? "vertex"
                            : vs == VK_SHADER_STAGE_FRAGMENT_BIT ? "fragment"
                            : vs == VK_SHADER_STAGE_TASK_BIT_EXT ? "task"
                            : vs == VK_SHADER_STAGE_MESH_BIT_EXT ? "mesh"
                                                                 : "stage";
        logf("%s", spirv_profile::line(n, kind, p.key, p.variant, stage, spirv_profile::count(spirv[k].data(), spirv[k].size()), features)
                       .c_str());
    }
}

void translate_into(Program& p, const NvnState& s, const Code* vsc, const Code* fsc, const Code* csc,
                    const uint8_t color_types[8], bool actor_turf = false) {
    const auto t0 = std::chrono::steady_clock::now();
    QuestionsNoted noted{p};
    ptr_diag_reset();
    struct ModuleProgram {
        explicit ModuleProgram(uint64_t key) { module_program = key; }
        ~ModuleProgram() { module_program = 0; }
    } module_for{p.key};
    Shader::Backend::SPIRV::scope_bound = {};   // (CompileGaps: what msl_scope.h's bound does to this program's stages, logged below)
    try {
        // (an allocation refused in the translation fails this program (NewNothrow), rather than wait 5 s in the renderer's
        // new_handler and stop the game: a bad shader can ask for a size no PC has)
        const NewNothrow nothrow;
        const bool trial = forced && !forced->want.empty();   // (an answer seed_compute tries: it may well not translate)
        if (!trial && left_out_known(p.key)) throw std::runtime_error(network_left_out);
        if (driver_faulted_program(p.key)) throw std::runtime_error("the driver faulted on this program before: not asked of it again");
        Shader::Backend::Bindings bindings{};
        int questions = 0;
        std::vector<std::vector<uint32_t>> kept;   // (each stage's SPIR-V, for the program cache)
        std::vector<Program::Answer> texel;        // (longshot: the stages' texel buffer codecs, texel_entries)
        if (csc) {
            Env env{s, *csc, Shader::Stage::Compute};
            {   // (EvilOOT) where this program's storage buffer table is in c0 (NVN2's layout, not Maxwell's 0x310)
                uint32_t count = 0, end = 0;
                const uint32_t base = compute_ssbo_table(s, &count, &end);
                Shader::Optimization::g_nvn2_compute_ssbo_base = count ? base : 0;   // (no table found: Maxwell's, as before)
                Shader::Optimization::g_nvn2_compute_ssbo_count = count ? count : 16;
                Shader::Optimization::g_nvn2_compute_layout_end = count ? end : 0;
                // (RX_VK_MISS_LOG_PROG=<key prefix>: the miss log for that program only)
                static const char* only = getenv("RX_VK_MISS_LOG_PROG");
                char hex[24];
                snprintf(hex, sizeof hex, "%016llx", (unsigned long long)p.key);
                Shader::Optimization::g_nvn2_miss_log_this = !only || !strncmp(hex, only, strlen(only));
                // (RX_VK_ALL_GLOBAL_PROGS=<key prefix>[,...], a test: no access of those programs bound to a descriptor)
                bool all_global = false;
                if (const char* ag = getenv("RX_VK_ALL_GLOBAL_PROGS"))
                    for (const char* q = ag; *q;) {
                        const char* e = strchr(q, ',');
                        const size_t len = e ? (size_t)(e - q) : strlen(q);
                        if (len && !strncmp(hex, q, len)) all_global = true;
                        q = e ? e + 1 : q + len;
                    }
                Shader::Optimization::g_all_global_this = all_global;
                if (all_global) logf("vk: program %s: every memory access left global (RX_VK_ALL_GLOBAL_PROGS)", hex);
                Shader::Optimization::g_gm_port_this = key_listed(hex, "EDEN_NX2_GM_PORT_PROGS");
                if (Shader::Optimization::g_gm_port_this) logf("vk: program %s: the Fritchii tracking (EDEN_NX2_GM_PORT_PROGS)", hex);
            }
            struct ResetTable {
                ~ResetTable() {
                    Shader::Optimization::g_nvn2_compute_ssbo_base = 0, Shader::Optimization::g_nvn2_compute_ssbo_count = 16;
                    Shader::Optimization::g_nvn2_compute_layout_end = 0;
                    Shader::Optimization::g_all_global_this = false;
                    Shader::Optimization::g_gm_port_this = false;
                }
            } reset_table;
            auto t = translate(env, false);
            questions += env.texture_questions;
            sim_turf_pools(t->program, csc->key, actor_turf);
            Shader::RuntimeInfo rt{};
            dump_ir(p, "compute", t->program);   // (before the SPIR-V: the programs it fails on are the ones to read)
            if (getenv("RX_VK_IR"))
                logf("vk: compute %016llx: workgroup %ux%ux%u, shared memory %u bytes, local memory %u", (unsigned long long)p.key,
                     t->program.workgroup_size[0], t->program.workgroup_size[1], t->program.workgroup_size[2],
                     t->program.shared_memory_size, t->program.local_memory_size);
            // (longshot) The movie upscaler's dozen networks, on a card that cannot run them as the console does: their software matrix multiplies
            // took minutes each for AMD's compiler (the black screen with sound, Longshot issue 26: JaredEzz's analysis) and the movies ran at 10 fps
            // (issues 38, 43). Left out, the last pass becomes a linear upscale of the movie (upscale_stub in vk_draw.cpp): the same picture at 60
            // fps, a little softer. The default keep list exempts the 75% spatial gameplay network (fd029a317a9a4b94,
            // preceded by SMAA) and the 100% pass (9dc98871eb7fc101) from that policy. RX_VK_NETWORK_KEEP=<key prefixes>,
            // "all": exempt every network. Cooperative-matrix programs still require shader float16.
            if (t->program.info.uses_cooperative_matrix) {
                static const char* keep_env = getenv("RX_VK_NETWORK_KEEP");   // (amd-fix: 9dc98871 resolves the dynamic-resolution scene to 2048x1152; left out, the 3D picture is black under the HUD)
                const bool kept_one = game_upscale_policy::key_kept(p.key, keep_env);
                // (device_policy.h networks_left_out: every vendor but NVIDIA; and where the multiplies run in software, whoever made the GPU;
                // kept where the WMMA 16x16x16 tiles run them: Wmma16Fits, or EmitSPIRV would compile the software multiply)
                const auto& wg = t->program.workgroup_size;
                game_upscale_policy::Inputs gate{};
                gate.mma_software = Shader::Backend::SPIRV::mma_software;
                gate.networks_left_out = dev.policy.networks_left_out;
                gate.mma_wmma16 = Shader::Backend::SPIRV::mma_wmma16;
                gate.wmma16_fits = !gate.mma_wmma16 || gate.mma_software ||
                                   Shader::Backend::SPIRV::Wmma16Fits(profile_pinned(uint64_t(wg[0]) * wg[1] * wg[2]), t->program);
                gate.no_f16 = env_on("RX_VK_NO_F16");
                gate.shader_f16 = dev.vk12.shaderFloat16;
                if (game_upscale_policy::network_left_out(kept_one, gate)) {
                    // (left out here rather than thrown: on macOS the renderer's C++ exceptions cross two libc++ images and the
                    // catch below does not match, so the worker's noexcept body took std::terminate. The same bookkeeping as the
                    // catch, then return: the movie upscaler falls back to a linear upscale)
                    p.failed = true;
                    const bool trial = forced && !forced->want.empty();
                    if (!trial) {
                        left_out_remember(p.key);
                        st_failed++;
                        if (st_left_out++ < kFailNamed)
                            logf_at(log_trace, "vk: program %016llx not translated: %s", (unsigned long long)p.key, network_left_out);
                    }
                    st_translate_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
                    p.ready.store(true, std::memory_order_release);
                    return;
                }
                // (kept on the software multiplies, and the program cache's hit skips this fit check: remember it when saved)
                p.wmma16_software |= !gate.wmma16_fits;
            }
            // (pinned to 32 lanes only where 32-lane subgroups cover its workgroup, as its pipeline is: pin_subgroup, pins_32)
            const auto& wg = t->program.workgroup_size;
            rt.segmented = seg_entries(p, p.stages.size());   // (longshot: the stage this one will be)
            rt.texel_codecs = stage_texel_entries(s, p, 5, csc->c1, t->program.info, &texel);   // (longshot: texel codecs)
            const std::vector<uint32_t> spirv = spv_profiled::EmitSPIRV(profile_pinned(uint64_t(wg[0]) * wg[1] * wg[2]), rt, t->program, bindings);
            // (EvilOOT) RX_VK_DUMP_SPV=<folder>: the SPIR-V of the programs RX_VK_MISS_LOG_PROG names (all: unset), for spirv-val
            if (const char* dir = getenv("RX_VK_DUMP_SPV"); dir && Shader::Optimization::g_nvn2_miss_log_this) {
                char path[512];
                snprintf(path, sizeof path, "%s/%016llx.spv", dir, (unsigned long long)p.key);
                if (FILE* f = fopen(path, "wb")) fwrite(spirv.data(), 4, spirv.size(), f), fclose(f);
            }
            if (const char* d = getenv("RX_VK_IR")) {   // (the SPIR-V too, for spirv-val)
                char name[64];
                snprintf(name, sizeof name, "spv_%016llx.spv", (unsigned long long)p.key);
                if (strstr(d, name + 4 > name ? name + 4 : name) || true)
                    if (std::string(d).find(std::string(name + 4, 16)) != std::string::npos)
                        if (FILE* f = fopen(name, "wb")) fwrite(spirv.data(), 4, spirv.size(), f), fclose(f);
            }
            Stage st;
            st.nvn_stage = 5;
            st.info = t->program.info;
            st.module = make_module(spirv);
            kept.push_back(spirv);
            st.vk_stage = VK_SHADER_STAGE_COMPUTE_BIT;
            st.c1 = csc->c1;
            p.workgroup = {t->program.workgroup_size[0], t->program.workgroup_size[1], t->program.workgroup_size[2]};
            p.shared_memory = t->program.shared_memory_size;
            p.stages.push_back(std::move(st));
        } else {
            Env vs_env{s, *vsc, Shader::Stage::VertexB};
            auto vs = translate(vs_env, true);
            questions += vs_env.texture_questions;
            std::unique_ptr<Translation> fs;
            if (fsc) {
                Env fs_env{s, *fsc, Shader::Stage::Fragment};
                fs = translate(fs_env, true);
                questions += fs_env.texture_questions;
            }
            if (fs && fs->lens_eye) {   // (the eye's ring narrowed with it: lens_eye_pass.h)
                const char* swirl = nullptr;
                const char* why = Shader::Optimization::LensEyeVertexPass(vs->program, &swirl);
                static std::atomic<int> told{0};
                if (told++ < 4)
                    logf("vk: program %016llx: the Lens of Truth's eye at the picture's shape%s%s%s%s", (unsigned long long)p.key,
                         why ? ", its ring left as the game's: " : ", its ring with it", why ? why : "",
                         why ? "" : swirl ? ", its swirl left as the game's: " : ", its swirl too", why || !swirl ? "" : swirl);
            }
            Shader::RuntimeInfo vrt{};
            Shader::RuntimeInfo frt{};
            if (!vs->program.info.stores[Shader::IR::Attribute::PointSize]) vrt.fixed_state_point_size = 1.0f;
            // (an attribute the draw leaves unset: build_graphics gives it a stream of (0, 0, 0, 1). It took Disabled here, under the
            // same key)
            for (int i = 0; i < 16; i++) vrt.generic_input_types[i] = attribute_type_of(s.vattr[i]);
            vrt.previous_stage_stores.mask.set();
            vrt.convert_depth_mode = host->depth_minus_w() != 0;
            // Deku Tree web: with DontInline, NVIDIA's compiled vertex shader substitutes the grid-origin
            // load result for the grid dimensions in the coordinate clamps. The SPIR-V names the right result.
            // (device_policy.h inline_deku_web_loads: NVIDIA)
            constexpr uint64_t kDekuWebVertexCode = 0xb449bcdb69b36a8aull;
            vrt.inline_global_128_loads = dev.policy.inline_deku_web_loads && vsc->key == kDekuWebVertexCode;
            // (the game's Royal Family Tomb water writes clip.xy/clip.w as a noperspective varying. Clipping a
            // vertex with w close to zero then makes AMD interpolate the wrong depth, whose exp2 overflows
            // into the red dotted line. Write it times Position.w and interpolate perspective-correct in
            // the fragment stage, where multiplying by FragCoord.w restores the screen-linear value.)
            // Indexed fragment reads cannot undo that multiply, transform feedback would capture the
            // scaled value, and mesh pipelines keep their existing per-primitive interpolation.
            if (fs && !fs->program.info.loads_indexed_attributes && vrt.xfb_count == 0) {
                for (size_t i = 0; i < fs->program.info.interpolation.size(); ++i) {
                    if (fs->program.info.interpolation[i] == Shader::Interpolation::NoPerspective) {
                        vrt.noperspective_outputs.set(i);
                    }
                }
                frt.scaled_noperspective_inputs = vrt.noperspective_outputs.any();
            }
            Stage v;
            v.nvn_stage = 0;
            vrt.segmented = seg_entries(p, p.stages.size());
            vrt.texel_codecs = stage_texel_entries(s, p, 0, vsc->c1, vs->program.info, &texel);
            const std::vector<uint32_t> vspirv = spv_profiled::EmitSPIRV(profile_graphics(VK_SHADER_STAGE_VERTEX_BIT), vrt, vs->program, bindings);
            dump_ir(p, "vertex", vs->program);
            {   // (the programs that read the draw's parameters from the driver bank, each once)
                const auto& ld = vs->program.info.loads;
                const bool bi = ld[Shader::IR::Attribute::BaseInstance], bv = ld[Shader::IR::Attribute::BaseVertex],
                           di = ld[Shader::IR::Attribute::DrawID];
                static std::atomic<int> logged{0};
                if ((bi || bv || di) && logged++ < 64)
                    logf("vk: program %016llx reads the draw's%s%s%s", (unsigned long long)p.key, bv ? " base vertex" : "",
                         bi ? " base instance" : "", di ? " draw index" : "");
            }
            v.info = vs->program.info;
            v.module = make_module(vspirv);
            kept.push_back(vspirv);
            v.vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
            v.c1 = vsc->c1;
            p.stages.push_back(std::move(v));
            if (fs) {
                frt.previous_stage_stores = vs->program.info.stores;
                Shader::Optimization::WaterVolumeFrontPass(fs->program);
                frt.force_early_z = fragment_tests_early(*fsc, fs->program.info.stores_frag_depth);
                for (int i = 0; i < 8; i++) frt.color_output_types[i] = static_cast<Shader::AttributeType>(color_types[i]);
                if (p.curve && p.curve->find.size() >= 2) {   // (a mod's CURVE hook; before the NaN guard, which then guards it)
                    const program_hooks::Curve& c = *p.curve;
                    Shader::Optimization::CurveSpec spec;
                    spec.fit_a = c.find[0], spec.fit_b = c.find[1];
                    std::memcpy(spec.weights, c.weights, sizeof spec.weights);
                    spec.ops = c.ops.data(), spec.count = (uint32_t)(c.ops.size() / 4);
                    const char* why = Shader::Optimization::CurvePass(fs->program, spec);
                    static std::atomic<int> told{0};
                    if (told++ < 64)
                        logf("vk: program %016llx: curve hook %016llx %s%s", (unsigned long long)p.key, (unsigned long long)c.id,
                             why ? "not applied: " : "applied", why ? why : "");
                }
                if (Shader::Backend::SPIRV::frag_nan_guard) {   // (RX_VK_NAN_GUARD=0: off, vk_coopmat.cpp coopmat_init)
                    uint32_t float_targets = 0;
                    for (int i = 0; i < 8; i++)
                        if (frt.color_output_types[i] == Shader::AttributeType::Float) float_targets |= 1u << i;
                    Shader::Optimization::GuardFragmentOutputs(fs->program, float_targets);
                }
                frt.segmented = seg_entries(p, p.stages.size());
                frt.texel_codecs = stage_texel_entries(s, p, 1, fsc->c1, fs->program.info, &texel);
                const std::vector<uint32_t> fspirv = spv_profiled::EmitSPIRV(profile_graphics(VK_SHADER_STAGE_FRAGMENT_BIT), frt, fs->program, bindings);
                dump_ir(p, "fragment", fs->program);
                Stage f;
                f.nvn_stage = 1;
                f.info = fs->program.info;
                f.module = make_module(fspirv);
                kept.push_back(fspirv);
                f.vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
                f.c1 = fsc->c1;
                p.stages.push_back(std::move(f));
            }
        }
        set_presence_words(p, bindings);   // (longshot, NullShader: after the last stage, every element counted)
        for (const Stage& st : p.stages)
            if (!st.module) throw Shader::LogicError("vkCreateShaderModule failed");
        // (longshot: and with texel codecs on, a program with texel buffers records their codecs whether it asked or not)
        if (questions || answers_in || !texel.empty()) record_answers(p, s, questions || answers_in, texel);
        st_translated++;
        ptr_diag_log(p.key, csc ? "compute" : fsc ? "graphics" : "vertex");
        // (CompileGaps) a program whose control flow nested deeper than Metal's compiler takes: constructs moved into functions of
        // their own (msl_scope.h), or, if none could be, the program as it is, which Metal will refuse
        if (const Shader::Backend::SPIRV::ScopeBound& sb = Shader::Backend::SPIRV::scope_bound; sb.moved || !sb.bounded)
            logf("vk: program %016llx: control flow %u levels deep, %u constructs moved into functions of their own, %u levels "
                 "after%s (msl_scope.h; Metal takes 256 braces)", (unsigned long long)p.key, sb.deepest, sb.moved,
                 sb.deepest_after, sb.bounded ? "" : ": not bounded, no construct around it could be moved");
        if (seed_capture) *seed_capture = std::move(kept);
        else {
            if (p.wmma16_software) software_remember(p.key);
            spv_profile_lines(p, kept), program_cache_save(p, kept);   // (RX_VK_SPV_PROFILE: a seed trial's at seed_compute, kept)
        }
    } catch (const std::exception& e) {
        p.failed = true;
        const bool trial = forced && !forced->want.empty();   // (an answer seed_compute tries: it may well not translate)
        if (!trial) st_failed++;
        // (a network left out on purpose is a trace line, counted apart: the dozen of them on every AMD card took the 30 lines a failure gets)
        if (!strcmp(e.what(), network_left_out)) {
            if (!trial) left_out_remember(p.key);
            if (!trial && st_left_out++ < kFailNamed) logf_at(log_trace, "vk: program %016llx not translated: %s", (unsigned long long)p.key, e.what());
        } else if (!trial && st_not_translated++ < kFailNamed) logf("vk: program %016llx not translated: %s", (unsigned long long)p.key, e.what());
    } catch (...) {
        // (a C++ exception whose typeinfo does not match the renderer's std::exception — the two libc++ images in a MoltenVK
        // process — took the worker's noexcept body to std::terminate before; a program that cannot translate fails instead)
        p.failed = true;
        if (!forced || forced->want.empty()) {   // (counted as the catch above counts, a seed's trial not)
            st_failed++;
            if (st_not_translated++ < kFailNamed)
                logf("vk: program %016llx not translated: a non-standard C++ exception", (unsigned long long)p.key);
        }
    }
    st_translate_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
    p.ready.store(true, std::memory_order_release);
}

} // namespace

// The two layouts can coexist in the same cache, independently of the current menu selection.
uint64_t turf_program_key(uint64_t stock_key, bool actor_turf) {
    return actor_turf ? hash_bytes("sim-turf-actor", 14, stock_key) : stock_key;
}

namespace {

/// The mesh registers of an NVN2 task / mesh pair as the Switch 2 driver sets them up (clc597.h SET_MESH_SHADER_A / B,
/// SET_MESH_INIT_SHADER), from their control sections: what Eden's recompiler sizes the stage buffer and outputs by
/// A program translated in play: what it was (the shader precompile leaves none of these to be met)
std::unordered_set<uint64_t> seed_keys;   // (RX_VK_SEED_CHECK=1: the seed's stages, for miss_note)
void miss_note(uint64_t key, const char* what, uint64_t a, uint64_t b, const NvnState& s, const uint8_t color_types[8], size_t others) {
    static std::atomic<int> told{0};
    if (told++ >= 1500) return;
    char attrs[20]{};
    for (int i = 0; i < 16; i++) attrs[i] = (char)('0' + (int)attribute_type_of(s.vattr[i]));
    logf("vk: in play: %s %016llx (%016llx%s %016llx%s), inputs %s, outputs %02x %02x %02x %02x %02x %02x %02x %02x, %zu other variants", what,
         (unsigned long long)key, (unsigned long long)a, seed_keys.count(a) ? "+" : "", (unsigned long long)b, seed_keys.count(b) ? "+" : "", attrs,
         color_types[0], color_types[1], color_types[2],
         color_types[3], color_types[4], color_types[5], color_types[6], color_types[7], others);
}

std::array<u32, 3> mesh_registers_of(const Code* task, const Code& mesh) {
    // (the control section's topology in GL's numbers: 3 triangles; 1 points, not lines. The game's four mesh programs with a 1 (the simulated turf
    // drawn into the 2400 x 2400 shadow map around Link) write one index byte per primitive, the primitive count = their vertex
    // count, and a point size. Read as lines, each joined vertex 2i to 2i + 1 of its meshlet: a mesh of long thin dark stripes on
    // the ground, the water and Link around him, on AMD)
    const uint32_t topology = mesh.topology == 3 ? 4 : mesh.topology == 1 ? 0 : mesh.topology;
    const uint32_t lines = task ? (task->payload_bytes + 127) / 128 : 0;
    // (the larger of the two for both: the control section's pair is not always vertices and primitives in that order. The door's
    // says 126 and 64, where its code writes 64 vertices and up to 128 primitives; held to 64, a meshlet's other primitives were
    // never output: holes in models and through the walls of the scene)
    const uint32_t most = std::max(mesh.max_vertices, mesh.max_primitives);
    return {(topology & 0xF) | (std::min(most, 0x100u) << 4) | (std::min(most, 0x100u) << 13),
            std::min(mesh.mesh_threads, 0x3Fu) << 20,
            (task ? std::min(task->mesh_threads, 0x3Fu) : 0) | (std::min(lines, 0x1FFu) << 12) |
                (std::min(lines, 0x1FFu) << 22)};
}

/// The stage whose banks a task / mesh program reads (its control section's stage when it is one of NVN's six)
int bank_stage(const Code& c) {
    return c.stage >= 0 && c.stage < kNvnStages ? c.stage : 0;   // (NVN2: task 6, mesh 7, with their own bindings)
}

void translate_mesh_into(Program& p, const NvnState& s, const Code* task, const Code& mesh, const Code* prim,
                         const Code* fsc, const uint8_t color_types[8], bool actor_turf = false, bool require_pool = false) {
    const auto t0 = std::chrono::steady_clock::now();
    QuestionsNoted noted{p};
    ptr_diag_reset();
    {   // (EvilOOT, RX_VK_MISS_LOG_PROG=<key prefix>: the miss log for that program only)
        static const char* only = getenv("RX_VK_MISS_LOG_PROG");
        char hex[24];
        snprintf(hex, sizeof hex, "%016llx", (unsigned long long)p.key);
        Shader::Optimization::g_nvn2_miss_log_this = !only || !strncmp(hex, only, strlen(only));
    }
    try {
        // (an allocation refused in the translation fails this program (NewNothrow), rather than wait 5 s in the renderer's
        // new_handler and stop the game: a bad shader can ask for a size no PC has)
        const NewNothrow nothrow;
        Shader::Backend::Bindings bindings{};
        std::vector<std::vector<uint32_t>> kept;   // (each stage's SPIR-V, for the program cache: mesh programs were never kept,
                                                   // so each was translated and its pipeline built in the middle of play, every run)
        std::vector<Program::Answer> texel;        // (longshot: the stages' texel buffer codecs, texel_entries)
        const bool fallback = p.fallback;
        std::unique_ptr<Translation> task_t;
        const std::array<u32, 3> mesh_regs = mesh_registers_of(task, mesh);
        if (task) {
            Env env{s, *task, Shader::Stage::Task};
            env.set_mesh(mesh_regs, nullptr);
            task_t = translate(env, true, true);
            mesh_nocull(task_t->program, task->key);
            dump_ir(p, "task", task_t->program, task->key);
            Shader::RuntimeInfo rt{};
            rt.previous_stage_stores.mask.set();
            rt.mesh_fallback = fallback;
            rt.mesh_fallback_capacity = Shader::Backend::SPIRV::MESH_FALLBACK_CAPACITY;
            rt.segmented = seg_entries(p, p.stages.size());   // (longshot: the stage this one will be)
            rt.texel_codecs = stage_texel_entries(s, p, bank_stage(*task), task->c1, task_t->program.info, &texel);
            const std::vector<uint32_t> spirv = spv_profiled::EmitSPIRV(fallback ? profile_pinned() : profile_graphics(VK_SHADER_STAGE_TASK_BIT_EXT), rt, task_t->program, bindings);
            kept.push_back(spirv);
            Stage st;
            st.nvn_stage = bank_stage(*task);
            st.info = task_t->program.info;
            st.module = make_module(spirv);
            st.vk_stage = fallback ? VK_SHADER_STAGE_COMPUTE_BIT : VK_SHADER_STAGE_TASK_BIT_EXT;
            st.c1 = task->c1;
            p.stages.push_back(std::move(st));
        }
        Env menv{s, mesh, Shader::Stage::Mesh};
        menv.set_mesh(mesh_regs, prim ? prim->sph : mesh.has_primitive_header ? mesh.primitive_header : nullptr);
        auto mesh_t = translate(menv, true, true);
        sim_turf_pools(mesh_t->program, mesh.key, actor_turf);
        // Only preparation probes before an indirect buffer identifies the layout. Leave unrelated meshes out
        // before emission and cache_save. seed_variant_made releases any task module already made.
        if (require_pool) {
            const auto& buffers = mesh_t->program.info.storage_buffers_descriptors;
            if (std::none_of(buffers.begin(), buffers.end(), [](const auto& d) { return Shader::IsSimTurfStorage(d); })) {
                p.failed = true;
                return;
            }
        }
        dump_ir(p, "mesh", mesh_t->program, mesh.key);
        {
            static std::atomic<int> told{0};
            if (told++ < 400) {
                const auto& mi = mesh_t->program.mesh;
                char l[300];
                int k = snprintf(l, sizeof l, "vk: mesh %016llx: threads %u max v %u p %u payload %u, %zu vertex lines:", (unsigned long long)p.key,
                                 mesh_t->program.workgroup_size[0], mi.max_vertices, mi.max_primitives, mi.payload_words, mi.vertex_lines.size());
                for (const u32 line : mi.vertex_lines)
                    if (k < 270) k += snprintf(l + k, sizeof l - k, " %x", line);
                k += snprintf(l + k, sizeof l - k, "; %zu primitive", mi.primitive_lines.size());
                logf("%s", l);
            }
        }
        int questions = menv.texture_questions;
        Shader::RuntimeInfo mrt{};
        if (task_t) mrt.previous_stage_stores = task_t->program.info.stores;
        else mrt.previous_stage_stores.mask.set();
        mrt.convert_depth_mode = host->depth_minus_w() != 0;
        mrt.mesh_fallback = fallback;
        mrt.mesh_fallback_capacity = Shader::Backend::SPIRV::MESH_FALLBACK_CAPACITY;
        mrt.mesh_fallback_task = task_t != nullptr;
        mrt.mesh_fallback_task_threads = task_t ? task_t->program.workgroup_size[0] : 0;
        mrt.mesh_fallback_layout = fallback ? mesh_fallback_layout() : 0;
        mrt.segmented = seg_entries(p, p.stages.size());
        mrt.texel_codecs = stage_texel_entries(s, p, bank_stage(mesh), mesh.c1, mesh_t->program.info, &texel);
        const std::vector<uint32_t> mspirv = spv_profiled::EmitSPIRV(fallback ? profile_pinned() : profile_graphics(VK_SHADER_STAGE_MESH_BIT_EXT), mrt, mesh_t->program, bindings);
        kept.push_back(mspirv);
        Stage ms;
        ms.nvn_stage = bank_stage(mesh);
        ms.info = mesh_t->program.info;
        ms.module = make_module(mspirv);
        ms.vk_stage = fallback ? VK_SHADER_STAGE_COMPUTE_BIT : VK_SHADER_STAGE_MESH_BIT_EXT;
        ms.c1 = mesh.c1;
        p.stages.push_back(std::move(ms));
        if (fallback) {   // (the ordinary vertex stage that reads the mesh epilogue's records)
            const Shader::MeshInfo& mi = mesh_t->program.mesh;
            Shader::RuntimeInfo vrt{};
            vrt.mesh_fallback = true;
            vrt.mesh_fallback_vertex = true;
            vrt.mesh_fallback_capacity = Shader::Backend::SPIRV::MESH_FALLBACK_CAPACITY;
            vrt.mesh_fallback_layout = mrt.mesh_fallback_layout;
            vrt.convert_depth_mode = host->depth_minus_w() != 0;
            const Shader::Stage saved_stage{mesh_t->program.stage};
            // (the generated vertex stage has no descriptors of its own: its inputs are the records. Only the stores
            // (the outputs) are kept from the mesh program's info.)
            Shader::Info saved_info{std::move(mesh_t->program.info)};
            mesh_t->program.info = Shader::Info{};
            mesh_t->program.info.stores = saved_info.stores;
            mesh_t->program.stage = Shader::Stage::VertexB;
            for (const u32 line : mi.primitive_lines) {
                const auto attribute = static_cast<Shader::IR::Attribute>(line);
                if (Shader::IR::IsGeneric(attribute))
                    vrt.per_primitive_generics.set(Shader::IR::GenericAttributeIndex(attribute));
            }
            vrt.segmented = seg_entries(p, p.stages.size());   // (the generated stage has no descriptors: none name it)
            const std::vector<uint32_t> vspirv =
                spv_profiled::EmitSPIRV(profile_graphics(VK_SHADER_STAGE_VERTEX_BIT), vrt, mesh_t->program, bindings);
            mesh_t->program.info = std::move(saved_info);
            mesh_t->program.stage = saved_stage;
            kept.push_back(vspirv);
            Stage v;
            v.nvn_stage = 0;
            v.vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
            v.module = make_module(vspirv);
            v.c1 = mesh.c1;
            p.stages.push_back(std::move(v));
            const u32 topo{mesh.topology == 3 ? 4u : mesh.topology == 1 ? 0u : mesh.topology};
            p.fallback = true;
            p.fallback_task = task_t != nullptr;
            p.fallback_task_threads = task_t ? task_t->program.workgroup_size[0] : 1;
            p.fallback_topology = topo == 0 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
                                 : topo == 1 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST
                                             : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            p.fallback_vertices_per_workgroup = mi.max_primitives * mi.Corners();
            p.fallback_record_words = 1 + static_cast<u32>(mi.vertex_lines.size()) +
                                      static_cast<u32>(mi.primitive_lines.size());
            p.fallback_payload_words = mi.payload_words;
        }
        if (fsc) {
            Env fenv{s, *fsc, Shader::Stage::Fragment};
            auto fs = translate(fenv, true);
            questions += fenv.texture_questions;
            Shader::RuntimeInfo frt{};
            // (what the mesh program stores, and its per-primitive generics: Eden's MakeRuntimeInfo)
            frt.previous_stage_stores = mesh_t->program.info.stores;
            frt.force_early_z = fragment_tests_early(*fsc, fs->program.info.stores_frag_depth);
            for (const u32 line : mesh_t->program.mesh.primitive_lines) {
                const auto attribute = static_cast<Shader::IR::Attribute>(line);
                if (!Shader::IR::IsGeneric(attribute)) continue;
                const u32 index = Shader::IR::GenericAttributeIndex(attribute);
                if (fallback)   // (a vertex pipeline has no PerPrimitiveEXT: Flat the same values, as the generated stage writes them)
                    fs->program.info.interpolation[index] = Shader::Interpolation::Flat;
                else
                    frt.per_primitive_generics.set(index);
            }
            // (points: a generic the fragment program reads and the mesh program never writes is the point sprite's coordinate,
            // as the hardware replaces it. The game's simulated-turf shadow reads its alpha mask at generic 5's (s, t): left at (0, 0, 0, 1),
            // each point was a filled square in the shadow map instead of a tuft)
            if (mesh_t->program.mesh.topology == 0)
                for (size_t i = 0; i < Shader::IR::NUM_GENERICS; i++)
                    if (fs->program.info.loads.Generic(i) && !mesh_t->program.info.stores.Generic(i))
                        frt.point_coord_generics.set(i);
            for (int i = 0; i < 8; i++) frt.color_output_types[i] = static_cast<Shader::AttributeType>(color_types[i]);
            frt.segmented = seg_entries(p, p.stages.size());
            frt.texel_codecs = stage_texel_entries(s, p, 1, fsc->c1, fs->program.info, &texel);
            const std::vector<uint32_t> fspirv = spv_profiled::EmitSPIRV(profile_graphics(VK_SHADER_STAGE_FRAGMENT_BIT), frt, fs->program, bindings);
            kept.push_back(fspirv);
            Stage f;
            f.nvn_stage = 1;
            f.info = fs->program.info;
            f.module = make_module(fspirv);
            f.vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            f.c1 = fsc->c1;
            p.stages.push_back(std::move(f));
        }
        // (RX_VK_DUMP_MESH_SPV=<folder>: each stage's SPIR-V of the mesh programs translated, <key>_<n>_<stage>.spv, for
        // spirv-val; the fallback's compute and generated vertex stages too. A program the cache holds is not translated)
        if (const char* dir = getenv("RX_VK_DUMP_MESH_SPV"); dir && kept.size() == p.stages.size()) {
            static std::atomic<uint32_t> dumped{0};
            const uint32_t n = dumped++;
            for (size_t k = 0; k < kept.size(); k++) {
                const VkShaderStageFlags vs = p.stages[k].vk_stage;
                const char* name = vs == VK_SHADER_STAGE_COMPUTE_BIT     ? (p.fallback_task && k == 0 ? "task_cs" : "mesh_cs")
                                   : vs == VK_SHADER_STAGE_TASK_BIT_EXT  ? "task"
                                   : vs == VK_SHADER_STAGE_MESH_BIT_EXT  ? "mesh"
                                   : vs == VK_SHADER_STAGE_VERTEX_BIT    ? "vert"
                                   : vs == VK_SHADER_STAGE_FRAGMENT_BIT ? "frag"
                                                                         : "stage";
                char path[512];
                snprintf(path, sizeof path, "%s/%016llx_%u_%s.spv", dir, (unsigned long long)p.key, n, name);
                if (FILE* f = fopen(path, "wb")) fwrite(kept[k].data(), 4, kept[k].size(), f), fclose(f);
            }
        }
        set_presence_words(p, bindings);   // (longshot, NullShader: after the last stage, every element counted)
        for (const Stage& st : p.stages)
            if (!st.module) throw Shader::LogicError("vkCreateShaderModule failed");
        record_answers(p, s, true, texel);   // (task questions not counted: kept conservative)
        (void)questions;
        ptr_diag_log(p.key, task ? "task+mesh" : "mesh");
        spv_profile_lines(p, kept);   // (RX_VK_SPV_PROFILE)
        program_cache_save(p, kept);
        // (where its stages read their storage buffers: the driver bank layout of NVN2's stages 6 and 7)
        static std::atomic<int> logged_ssbo;
        for (const Stage& st : p.stages)
            if (!st.info.storage_buffers_descriptors.empty() && logged_ssbo++ < 12)
                logf("vk: mesh program %016llx, NVN stage %d: %zu storage buffers, first in c%u at %#x, base %#x",
                     (unsigned long long)p.key, st.nvn_stage, st.info.storage_buffers_descriptors.size(),
                     st.info.storage_buffers_descriptors[0].cbuf_index, st.info.storage_buffers_descriptors[0].cbuf_offset,
                     st.info.nvn_buffer_base);
        st_translated++;
    } catch (const std::exception& e) {
        p.failed = true;
        st_failed++;
        if (st_mesh_not_translated++ < kFailNamed) logf("vk: mesh program %016llx not translated: %s", (unsigned long long)p.key, e.what());
    }
    st_translate_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
    p.ready.store(true, std::memory_order_release);
}

/// An NVN2 mesh program: the stages that write the internal stage buffer are its task (attribute writes only, when
/// there are two) and mesh programs; a header-only stage, its per-primitive outputs (shader_lock held)
const Program* mesh_program_locked(const NvnState& s, const uint8_t color_types[8], bool actor_turf) {
    if (!dev.mesh_shader && !dev.mesh_fallback) return nullptr;
    const auto& cs = codes_head_of(s);
    SharedCode fsc, prim, task, mesh;
    for (const auto& c : cs) {
        if (c->header_only) prim = c;
        else if (c->stage == 6) task = c;
        else if (c->stage == 7) mesh = c;
        else if (c->stage == 1) fsc = c;
    }
    static int logged;   // (counted only while it logs: on every mesh draw it would overflow and log every draw again)
    if (logged < 6 && ++logged) log_program_stages(s, "mesh draw");
    if (!mesh) return nullptr;
    const bool fallback = dev.uses_mesh_fallback(task != nullptr);
    const uint64_t key = turf_program_key(mesh_key(task.get(), *mesh, fsc.get(), prim.get(), color_types), actor_turf);
    auto& variants = programs[key];
    program_cache_load(key, variants);
    const uint64_t codes[4] = {mesh->key, fsc ? fsc->key : 0, task ? task->key : 0, prim ? prim->key : 0};
    for (auto& p : variants)
        if (!p->codes[0]) std::memcpy(p->codes, codes, sizeof codes);
    for (auto& p : variants) {
        if (p->seg.hash != 0) continue;   // (longshot: a segmented variant, program_segmented's)
        if (p->fallback != fallback || p->mesh == fallback) continue;
        if (!p->ready.load(std::memory_order_acquire)) return p.get();
        if (p->failed) return nullptr;
        if (still_valid(s, *p)) return p.get();
    }
    // (cache miss: lower stage code only when translation is actually needed; recompute identity if lowering dropped a stage)
    fsc.reset(), prim.reset(), task.reset(), mesh.reset();
    for (const auto& c : codes_of(s)) {
        if (c->header_only) prim = c;
        else if (c->stage == 6) task = c;
        else if (c->stage == 7) mesh = c;
        else if (c->stage == 1) fsc = c;
    }
    if (!mesh.get()) return nullptr;
    const bool lowered_fallback = dev.uses_mesh_fallback(task != nullptr);
    const uint64_t lowered_key = turf_program_key(mesh_key(task.get(), *mesh, fsc.get(), prim.get(), color_types), actor_turf);
    const uint64_t lowered_codes[4] = {mesh->key, fsc ? fsc->key : 0, task ? task->key : 0, prim ? prim->key : 0};
    auto* target_variants = &variants;
    if (lowered_key != key || lowered_fallback != fallback) {
        target_variants = &programs[lowered_key];
        if (lowered_key != key) program_cache_load(lowered_key, *target_variants);
        for (auto& p : *target_variants)
            if (!p->codes[0]) std::memcpy(p->codes, lowered_codes, sizeof lowered_codes);
        for (auto& p : *target_variants) {
            if (p->fallback != lowered_fallback || p->mesh == lowered_fallback) continue;
            if (!p->ready.load(std::memory_order_acquire)) return p.get();
            if (p->failed) return nullptr;
            if (still_valid(s, *p)) return p.get();
        }
    }
    miss_note(lowered_key, "mesh", mesh->key, fsc ? fsc->key : 0, s, color_types, target_variants->size());
    auto p = std::make_unique<Program>();
    p->key = lowered_key;
    p->mesh = !lowered_fallback;
    p->fallback = lowered_fallback;
    std::memcpy(p->codes, lowered_codes, sizeof lowered_codes);
    Program* raw = p.get();
    target_variants->push_back(std::move(p));
    struct Job {
        Program* p;
        NvnState s;
        SharedCode task, mesh, prim, fs;
        uint8_t ct[8];
    };
    auto job = std::make_shared<Job>();
    job->p = raw, job->s = s;
    job->task = std::move(task);
    job->mesh = std::move(mesh);
    job->prim = std::move(prim);
    job->fs = std::move(fsc);
    std::memcpy(job->ct, color_types, 8);
    jobs_push([job, actor_turf] {
        translate_mesh_into(*job->p, job->s, job->task.get(), *job->mesh,
                            job->prim.get(), job->fs.get(), job->ct, actor_turf);
    }, false, &raw->ready, [job]() noexcept {
        job->p->failed = true;
        job->p->ready.store(true, std::memory_order_release);
    });   // (a waiting draw can run the job; failure completes it too)
    return raw;
}

const Program* mesh_program_for(const NvnState& s, const uint8_t color_types[8], bool actor_turf) {
    std::lock_guard lk(shader_mu);
    return mesh_program_locked(s, color_types, actor_turf);
}

} // namespace

namespace {
/// Picks by program and inputs (the replay thread's): draws mostly use programs seen a moment ago with the same
/// inputs; the variant search runs again only when those changed, and a variant chosen for its textures' types is
/// kept while the handles it was checked against are the same
struct Pick {
    const Program* p = nullptr;
    std::vector<uint32_t> handles;   // (at its answers' descriptors: their slots and the slots' versions)
};
thread_local FlatMap<uint64_t, Pick> picks;   // (each recording thread's: program_pick has its own lock)
uint64_t pick_inputs(const NvnState& s, const uint8_t color_types[8]) {
    uint64_t h = 0x9E37;
    for (int i = 0; i < 16; i++) h = h * 1099511628211ull ^ (uint64_t)s.vattr[i];
    h = h * 1099511628211ull ^ (uint64_t)s.nvattr;
    uint64_t ct = 0;
    std::memcpy(&ct, color_types, 8);
    return h * 1099511628211ull ^ ct;
}
void answer_handles(const NvnState& s, const Program& p, std::vector<uint32_t>& out) {
    out.clear();
    for (const Program::Answer& a : p.answers) {
        const uint32_t id = answer_handle(s, p, a) & 0xFFFFF;
        out.push_back(id);
        out.push_back(texture_slot_version((int)id));
    }
}
} // namespace

/// (longshot) the bound program's stages and code keys, as "stage:key" words (RX_VK_SKIP_PROG's log)
/// (for logs) what the program's textures resolve to now
std::string program_textures(const NvnState& s, const Program& p) {
    std::string out;
    for (const Stage& st : p.stages)
        for (const auto& d : st.info.texture_descriptors) {
            const uint32_t h = descriptor_handle(s, st, d);
            nvn_tex t;
            nvn_view v;
            bool has_view = false;
            char b[160];
            const bool known = h && texture_of((int)(h & 0xFFFFF), &t, &v, &has_view);
            if (known)
                snprintf(b, sizeof b, " tex %#x %ux%ux%u fmt %#x target %d view %d", h, (unsigned)t.d.width, (unsigned)t.d.height, (unsigned)t.d.depth,
                         (unsigned)t.d.format, (int)t.d.target, (int)has_view);
            else
                snprintf(b, sizeof b, " tex %#x (not registered)", h);
            out += b;
        }
    return out;
}

std::string program_code_keys(const NvnState& s) {
    std::string out;
    if (!s.has_prog) return out;
    std::lock_guard lk(shader_mu);
    for (const auto& c : codes_head_of(s)) {
        char b[40];
        snprintf(b, sizeof b, " %u:%016llx", c->stage, (unsigned long long)c->key);
        out += b;
    }
    return out;
}

/// (longshot) the bound compute program's code key (0: none): what "does not lower" names, for a rejected dispatch
uint64_t compute_code_key(const NvnState& s) {
    if (!s.has_prog) return 0;
    std::lock_guard lk(shader_mu);
    for (const auto& c : codes_head_of(s))
        if (c->stage == 5 && !c->header_only) return c->key;
    return 0;
}

/// The last answer for this serial, these stages, these bindings and these vertex inputs
bool prog_same(int kind, uint64_t serial, uint64_t stages, uint64_t bind, uint64_t reg, uint64_t ub, int nvattr,
               const uint32_t* vattr, const uint8_t* ct, int ckind, uint64_t cserial, uint64_t cstages, uint64_t cbind,
               uint64_t creg, uint64_t cub, int cnvattr, const uint32_t* cvattr, const uint8_t* cct) {
    if (kind != ckind || serial != cserial || stages != cstages || bind != cbind || reg != creg || ub != cub ||
        nvattr != cnvattr)
        return false;
    for (int i = 0; i < 16; i++)
        if (vattr[i] != cvattr[i]) return false;
    for (int i = 0; i < 8; i++)
        if (ct[i] != cct[i]) return false;
    return true;
}
uint64_t prog_stage_sig(const nvn_prog& p) {
    uint64_t h = (uint64_t)p.nstage << 32 | p.magic;
    for (int i = 0; i < 6; i++) h = h * 1099511628211ull ^ p.sd[i].data ^ (p.sd[i].control << 1);
    return h ^ p.serial;
}
// (longshot) The stages whose bindings a graphics program's answers are read from, one bit a stage, when each answer is a handle in c2 of the
// stage itself (a handle program reads uniform memory, another bank other state): then the pick stands while those stages' textures,
// samplers and images do (NvnState::tex_gen), whatever else was bound. ~0: not so, the pick stands while nothing at all was bound anew
uint32_t answer_stage_mask(const Program& p) {
    uint32_t mask = 0;
    for (const Program::Answer& a : p.answers) {
        const Stage& st = p.stages[a.stage];
        if (st.nvn_stage < 0 || st.nvn_stage >= kNvnStages || st.nvn_stage == 5) return ~0u;
        bool c2;
        if (is_texel(a) && a.image) {   // (longshot: a texel buffer descriptor's codec, read from its handle as the others)
            const auto& d = st.info.image_buffer_descriptors[slot_of(a)];
            c2 = d.handle_program == ~0U && d.cbuf_index == 2;
        } else if (is_texel(a)) {
            const auto& d = st.info.texture_buffer_descriptors[slot_of(a)];
            c2 = d.handle_program == ~0U && d.cbuf_index == 2 && (!d.has_secondary || d.secondary_cbuf_index == 2);
        } else if (a.image) {
            const auto& d = st.info.image_descriptors[a.desc];
            c2 = d.handle_program == ~0U && d.cbuf_index == 2;
        } else {
            const auto& d = st.info.texture_descriptors[a.desc];
            c2 = d.handle_program == ~0U && d.cbuf_index == 2 && (!d.has_secondary || d.secondary_cbuf_index == 2);
        }
        if (!c2) return ~0u;
        mask |= 1u << st.nvn_stage;
    }
    return mask;
}
struct ProgFast {
    bool on = false;
    bool actor_turf = false;
    int kind = 0;
    uint64_t serial = 0, stages = 0, bind = 0, reg = 0, ub = 0;
    int nvattr = 0;
    uint32_t vattr[16]{};
    uint8_t ct[8]{};
    const Program* p = nullptr;
    uint32_t amask = ~0u;           // (answer_stage_mask of p, ~0 for a compute program)
    uint64_t tex_gen[kNvnStages]{};   // (the stages' tex_gen it was kept at)
};
constexpr int kProgFastSlots = 4;
thread_local ProgFast prog_fast[kProgFastSlots];

const Program* program_for(const NvnState& s, ProgramKind kind, const uint8_t color_types[8], bool actor_turf) {
    if (!s.has_prog) return nullptr;
    {   // (the mods' CURVE hooks changed: the picks before it name the other variant of the programs they take)
        static thread_local uint64_t curves_seen = 0;
        const program_hooks::Table* hooks = program_hooks_now();
        const uint64_t curves_now = hooks ? hooks->curves_hash : 0;
        if (curves_now != curves_seen) {
            curves_seen = curves_now;
            picks.clear();
            for (ProgFast& f : prog_fast) f.on = false;
        }
    }
    const bool compute = kind == ProgramKind::Compute;
    const bool mesh = kind == ProgramKind::Mesh;
    static constexpr uint32_t kZeroVattr[16]{};
    const int fast_nvattr = (compute || mesh) ? 0 : s.nvattr;
    const uint32_t* const fast_vattr = (compute || mesh) ? kZeroVattr : s.vattr;
    static int64_t st_hit, st_none, st_differ, st_calls, st_by_tex;   // (logged now and then: how the cache does)
    if (++st_calls % 200000 == 0)
        logf("vk: program picks: %lld kept (%lld by the last picks' textures, a uniform buffer bound since), %lld new, %lld with other textures (of %lld)",
             (long long)st_hit, (long long)st_by_tex, (long long)st_none, (long long)st_differ, (long long)st_calls);
    const uint64_t stages = prog_stage_sig(s.prog);
    const uint64_t bind = s.bind_gen, reg = registrations_generation(), ub = ub_generation();
    // (longshot) the recent picks stood only while nothing at all was bound anew, and the game binds a uniform buffer for nearly every
    // draw: a draw of the same program with the same textures found its program through the full pick (the key, the answers' handles, a
    // compare). It stands now while the textures its answers are read from do (answer_stage_mask)
    for (const ProgFast& f : prog_fast) {
        if (f.actor_turf != actor_turf) continue;
        if (!(f.on && f.p && f.p->ready.load(std::memory_order_acquire) && !f.p->failed)) continue;
        uint64_t fbind = f.bind;
        bool by_tex = false;
        if (fbind != bind && !compute && f.amask != ~0u) {
            by_tex = true;
            for (int k = 0; k < kNvnStages; k++)
                if ((f.amask >> k & 1) && f.tex_gen[k] != s.tex_gen[k]) by_tex = false;
            if (by_tex) fbind = bind;
        }
        if (prog_same((int)kind, s.prog.serial, stages, bind, reg, ub, fast_nvattr, fast_vattr, color_types, f.kind, f.serial,
                      f.stages, fbind, f.reg, f.ub, f.nvattr, f.vattr, f.ct)) {
            st_by_tex += by_tex && f.bind != bind;
            return st_hit++, f.p;
        }
    }
    uint64_t input_hash = 0x5EED;
    if (mesh) {
        uint64_t ct = 0;
        std::memcpy(&ct, color_types, 8);
        input_hash = 0x4E54ull * 1099511628211ull ^ ct;
    } else if (!compute) {
        input_hash = pick_inputs(s, color_types);
    }
    const uint64_t key = turf_program_key(input_hash * 1099511628211ull ^ s.prog.serial, actor_turf);
    // (held across program_pick below and written through after it, though an insert into the FlatMap picks would move it
    // (flat_map.h): nothing in between inserts into this thread's picks. program_pick takes shader_mu, which is not recursive,
    // so it cannot reach program_for again; a callback from it into the draw path would have to look pk up anew)
    Pick& pk = picks[key];
    auto keep = [&](const Program* p) {
        if (!p || !p->ready.load(std::memory_order_acquire) || p->failed) return p;
        int replace = kProgFastSlots - 1;
        for (int i = 0; i < kProgFastSlots; i++)
            if (prog_fast[i].on && prog_fast[i].p == p && prog_fast[i].kind == (int)kind &&
                prog_fast[i].serial == s.prog.serial && prog_fast[i].actor_turf == actor_turf) {
                replace = i;
                break;
            }
        for (int i = replace; i > 0; i--) prog_fast[i] = prog_fast[i - 1];
        ProgFast& f = prog_fast[0];
        f.on = true, f.kind = (int)kind, f.serial = s.prog.serial, f.stages = stages, f.bind = bind, f.reg = reg, f.ub = ub;
        f.actor_turf = actor_turf;
        f.nvattr = fast_nvattr, f.p = p;
        f.amask = compute ? ~0u : answer_stage_mask(*p);
        std::memcpy(f.tex_gen, s.tex_gen, sizeof f.tex_gen);
        std::memcpy(f.vattr, fast_vattr, sizeof f.vattr);
        std::memcpy(f.ct, color_types, sizeof f.ct);
        return p;
    };
    if (pk.p && pk.p->ready.load(std::memory_order_acquire) && !pk.p->failed) {
        if (pk.p->answers.empty()) return st_hit++, keep(pk.p);
        static thread_local std::vector<uint32_t> now;
        answer_handles(s, *pk.p, now);
        if (now == pk.handles) return st_hit++, keep(pk.p);
        st_differ++;
        if (still_valid(s, *pk.p)) {   // (other textures of the same types: the same variant)
            pk.handles.swap(now);
            return keep(pk.p);
        }
    } else {
        st_none++;
    }
    const Program* picked = mesh ? mesh_program_for(s, color_types, actor_turf)
                                 : program_pick(s, kind, color_types, actor_turf);
    if (picked && picked->ready.load(std::memory_order_acquire) && !picked->failed) {
        pk.p = picked;
        answer_handles(s, *picked, pk.handles);
    } else {
        pk.p = nullptr;
    }
    if (picks.size() > 65536) picks.clear();
    return keep(picked);
}

const Program* program_pick(const NvnState& s, ProgramKind kind, const uint8_t color_types[8], bool actor_turf) {
    PROF_EXACT();   // (the picks' slow path: a translation, a cache read; PROF_PROGRAM samples the rest)
    const bool compute = kind == ProgramKind::Compute;
    std::lock_guard lk(shader_mu);
    const auto& cs = codes_head_of(s);
    SharedCode stage_code[8];
    for (const auto& c : cs)
        if (!c->header_only) stage_code[c->stage] = c;
    if (compute ? !stage_code[5] : !stage_code[0]) return nullptr;
    if (!compute && (stage_code[2] || stage_code[3] || stage_code[4])) {   // (geometry/tessellation: not translated)
        static int logged;
        if (logged++ < 40) log_program_stages(s, "dropped stages");
    }
    // the variants of these stages, for these vertex input types and colour output types
    auto curve = compute ? nullptr : curve_for(stage_code[1].get());
    actor_turf = actor_turf && compute && Shader::Optimization::IsSimTurfPoolProducer(stage_code[5]->key);
    const uint64_t key = compute ? turf_program_key(stage_code[5]->key, actor_turf) :
                                  graphics_key(*stage_code[0], stage_code[1].get(), s.vattr, color_types, curve.get());
    auto& variants = programs[key];
    program_cache_load(key, variants);
    const uint64_t codes[4] = {stage_code[compute ? 5 : 0]->key, !compute && stage_code[1] ? stage_code[1]->key : 0, 0, 0};
    for (auto& p : variants)
        if (!p->codes[0]) std::memcpy(p->codes, codes, sizeof codes);
    for (auto& p : variants) {
        if (p->seg.hash != 0) continue;   // (longshot: a segmented variant, program_segmented's)
        if (!p->ready.load(std::memory_order_acquire)) return p.get();   // (being translated)
        if (p->failed) return nullptr;
        if (still_valid(s, *p)) return p.get();
    }
    // (cache miss: lower stage code only when translation is actually needed; recompute identity if lowering dropped a stage)
    for (auto& sc : stage_code) sc.reset();
    for (const auto& c : codes_of(s))
        if (!c->header_only) stage_code[c->stage] = c;
    if (compute ? !stage_code[5] : !stage_code[0]) return nullptr;
    auto lowered_curve = compute ? nullptr : curve_for(stage_code[1].get());
    const bool lowered_turf = actor_turf && compute && Shader::Optimization::IsSimTurfPoolProducer(stage_code[5]->key);
    const uint64_t lowered_key = compute ? turf_program_key(stage_code[5]->key, lowered_turf)
                                         : graphics_key(*stage_code[0], stage_code[1].get(), s.vattr, color_types, lowered_curve.get());
    const uint64_t lowered_codes[4] = {stage_code[compute ? 5 : 0]->key, !compute && stage_code[1] ? stage_code[1]->key : 0, 0, 0};
    auto* target_variants = &variants;
    if (lowered_key != key) {
        target_variants = &programs[lowered_key];
        program_cache_load(lowered_key, *target_variants);
        for (auto& p : *target_variants)
            if (!p->codes[0]) std::memcpy(p->codes, lowered_codes, sizeof lowered_codes);
        for (auto& p : *target_variants) {
            if (!p->ready.load(std::memory_order_acquire)) return p.get();   // (being translated)
            if (p->failed) return nullptr;
            if (still_valid(s, *p)) return p.get();
        }
    }
    miss_note(lowered_key, compute ? "compute" : "graphics", stage_code[compute ? 5 : 0]->key,
              stage_code[1] ? stage_code[1]->key : 0, s, color_types, target_variants->size());
    auto p = std::make_unique<Program>();
    p->key = lowered_key;
    p->compute = compute;
    p->curve = std::move(lowered_curve);
    std::memcpy(p->codes, lowered_codes, sizeof lowered_codes);
    Program* raw = p.get();
    target_variants->push_back(std::move(p));
    static const bool sync = env_on("RX_VK_SYNC_SHADERS");
    if (compute || sync) {   // (compute: dispatches are never left out, so they are translated where they are)
        const auto t0 = std::chrono::steady_clock::now();
        translate_into(*raw, s, stage_code[0].get(), stage_code[1].get(), compute ? stage_code[5].get() : nullptr, color_types,
                       lowered_turf);
        st_translate_wait_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        return raw->failed ? nullptr : raw;
    }
    struct Job {
        Program* p;
        NvnState s;
        SharedCode vs, fs;
        uint8_t ct[8];
    };
    auto job = std::make_shared<Job>();
    job->p = raw, job->s = s;
    job->vs = std::move(stage_code[0]);
    job->fs = std::move(stage_code[1]);
    std::memcpy(job->ct, color_types, 8);
    jobs_push([job] { translate_into(*job->p, job->s, job->vs.get(), job->fs.get(), nullptr, job->ct); }, false,
              &raw->ready, [job]() noexcept {
                  job->p->failed = true;
                  job->p->ready.store(true, std::memory_order_release);
              });   // (as the mesh one: a waiting draw runs it, not every job queued before it)
    return raw;
}

void program_wait(const Program* p) {
    if (p && !p->ready.load(std::memory_order_acquire)) jobs_wait(p->ready);
}

namespace {
/// (longshot) Whether two variants of one program lay out the same descriptors, stage by stage
bool same_descriptors(const Program& a, const Program& b) {
    if (a.stages.size() != b.stages.size()) return false;
    for (size_t k = 0; k < a.stages.size(); k++) {
        const Shader::Info& x = a.stages[k].info;
        const Shader::Info& y = b.stages[k].info;
        if (x.constant_buffer_descriptors != y.constant_buffer_descriptors ||
            x.storage_buffers_descriptors != y.storage_buffers_descriptors ||
            x.texture_buffer_descriptors != y.texture_buffer_descriptors ||
            x.image_buffer_descriptors != y.image_buffer_descriptors || x.texture_descriptors != y.texture_descriptors ||
            x.image_descriptors != y.image_descriptors)
            return false;
    }
    return true;
}
}  // namespace

const Program* program_segmented(const NvnState& s, const Program& plain, const SegSig& seg, const uint8_t color_types[8]) {
    if (seg.hash == 0) return &plain;
    if (!plain.ready.load(std::memory_order_acquire) || plain.failed || plain.seg.hash != 0) return nullptr;
    PROF_EXACT();
    std::lock_guard lk(shader_mu);
    auto& variants = programs[plain.key];
    const uint64_t variant = seg_variant(plain.variant, seg.hash);
    for (auto& p : variants)   // (made here under the lock, so ready; one that did not translate stays failed)
        if (p->seg.hash == seg.hash && p->variant == variant && p->seg.entries == seg.entries) return p->failed ? nullptr : p.get();
    // (the stages' codes as program_pick and mesh_program_locked find them for this state, which must be plain's)
    const std::vector<SharedCode>& cs = codes_of(s);
    const bool mesh = plain.mesh || plain.fallback;
    const Code* stage_code[8]{};
    const Code *prim = nullptr, *task = nullptr, *mesh_code = nullptr, *fsc = nullptr;
    for (const SharedCode& sp : cs) {
        const Code& c = *sp;
        if (!mesh) {
            if (!c.header_only) stage_code[c.stage] = &c;
        } else if (c.header_only) prim = &c;
        else if (c.stage == 6) task = &c;
        else if (c.stage == 7) mesh_code = &c;
        else if (c.stage == 1) fsc = &c;
    }
    uint64_t key = 0;
    if (mesh) key = mesh_code ? mesh_key(task, *mesh_code, fsc, prim, color_types) : 0;
    else if (plain.compute) key = stage_code[5] ? stage_code[5]->key : 0;
    else key = stage_code[0] ? graphics_key(*stage_code[0], stage_code[1], s.vattr, color_types, plain.curve.get()) : 0;
    if (key != plain.key) {
        static std::atomic<int> told{0};
        if (told++ < 30)
            logf("vk: program %016llx: segmented variant asked for another state's program (%016llx)", (unsigned long long)plain.key,
                 (unsigned long long)key);
        return nullptr;
    }
    auto made = std::make_unique<Program>();
    Program* p = made.get();
    p->key = plain.key;
    p->compute = plain.compute;
    p->mesh = plain.mesh;
    p->fallback = plain.fallback;
    p->curve = plain.curve;
    std::memcpy(p->codes, plain.codes, sizeof p->codes);
    p->seg = seg;
    variants.push_back(std::move(made));
    {   // (plain's questions answered as plain had them, and its answers taken: the same texture types, so the same IR)
        const std::vector<Program::Answer> answers = answers_portable(plain);
        questions_in = &plain.questions, questions_at = 0, answers_in = &answers;
        struct Reset {
            ~Reset() { questions_in = nullptr, answers_in = nullptr; }
        } reset;
        if (mesh) translate_mesh_into(*p, s, task, *mesh_code, prim, fsc, color_types);
        else translate_into(*p, s, stage_code[0], stage_code[1], plain.compute ? stage_code[5] : nullptr, color_types);
    }
    p->variant = variant;
    if (!p->failed && !same_descriptors(plain, *p)) {   // (the draw's pieces were counted on plain's descriptors)
        p->failed = true;
        for (Stage& st : p->stages)
            if (st.module) vkDestroyShaderModule(dev.device, st.module, nullptr), st.module = VK_NULL_HANDLE;
        static std::atomic<int> told{0};
        if (told++ < 30)
            logf("vk: program %016llx: segmented variant's descriptors are not its plain variant's; not drawn with pieces",
                 (unsigned long long)p->key);
    }
    static std::atomic<int> logged{0};
    if (logged++ < 64)
        logf("vk: program %016llx: segmented variant %016llx, %zu descriptors in pieces%s", (unsigned long long)p->key,
             (unsigned long long)variant, seg.entries.size(), p->failed ? ", not translated" : "");
    return p->failed ? nullptr : p;
}

/// (longshot) Whether the environment variable var lists hex (key prefixes, comma-separated)
bool key_listed(const char* hex, const char* var) {
    const char* list = getenv(var);
    for (const char* q = list ? list : ""; *q;) {
        const char* e = strchr(q, ',');
        const size_t len = e ? (size_t)(e - q) : strlen(q);
        if (len && !strncmp(hex, q, len)) return true;
        q = e ? e + 1 : q + len;
    }
    return false;
}
// ---- (longshot) Every shader of the game before it starts, as TotK Recomp's tools/prepare_shaders.py and totk.exe --prepare-shaders: the
// builder writes longshot_shaders.bin (builder/crates/build-assets/src/census.rs) from the archives, each program's stages, and here each is translated
// for the default state (nothing bound, float inputs and outputs) and kept in longshot_programs.bin. What a draw then asks for is on
// disk, whatever part of the game it is first met in ----
namespace {
struct SeedStage {
    uint64_t key = 0;
    uint32_t stage = 0, end = 0;
    size_t control = 0, code = 0;
    uint8_t sph[sizeof(Shader::ProgramHeader)]{};
};
struct Seed {
    std::vector<uint8_t> blob;
    std::vector<SeedStage> stages;
    std::vector<std::vector<uint32_t>> programs;
    std::unordered_map<uint64_t, uint32_t> index;   // (a stage by its code key: the pipeline state list's programs)
} seed;
Code stage_of_seed(const SeedStage& st) {
    return parse_code(seed.blob.data() + st.control, std::vector<uint8_t>(seed.blob.begin() + (ptrdiff_t)st.code,
                                                                          seed.blob.begin() + (ptrdiff_t)st.code + st.end));
}
/// (longshot) A seed stage that does not parse fails its program: which one, and why (the prepare's "1 failed" named nothing)
void seed_stage_failed(const Code& c, uint64_t program) {
    if (st_stage_failed++ < kFailNamed)
        logf("vk: program %016llx not translated: its NVN stage %d (code %016llx) %s", (unsigned long long)program, c.stage,
             (unsigned long long)c.key, c.why.empty() ? "does not parse" : c.why.c_str());
}
} // namespace

std::string seed_path() { return data_file("longshot_shaders.bin"); }

size_t seed_open() {
    if (FILE* f = fopen(seed_path().c_str(), "rb")) {
        _fseeki64(f, 0, SEEK_END);
        seed.blob.resize((size_t)_ftelli64(f));
        _fseeki64(f, 0, SEEK_SET);
        if (seed.blob.size() < 16 || fread(seed.blob.data(), 1, seed.blob.size(), f) != seed.blob.size() ||
            memcmp(seed.blob.data(), "HKSEED01", 8))
            seed.blob.clear();
        fclose(f);
    }
    if (seed.blob.empty()) return 0;
    static const bool seed_check = env_on("RX_VK_SEED_CHECK");
    disk_init();
    disk_listing = true;
    size_t at = 16;
    // (longshot) every count, size and index is checked against the file before it is used: a file cut short or made
    // wrong is no seed, never a read past it
    const size_t size = seed.blob.size();
    const auto u32 = [](size_t pos) { uint32_t v; std::memcpy(&v, seed.blob.data() + pos, 4); return v; };
    const auto bad = [] {
        seed.blob.clear(), seed.stages.clear(), seed.programs.clear(), seed.index.clear();
        disk_listing = false;
        return (size_t)0;
    };
    const uint32_t nprograms = u32(8), nstages = u32(12);
    if (nstages > (size - 16) / 20 || nprograms > (size - 16) / 4) return bad();
    seed.stages.resize(nstages);
    for (SeedStage& st : seed.stages) {
        if (size - at < 20) return bad();
        const uint32_t csize = u32(at + 12), bytes = u32(at + 16);
        if (csize > size - at - 20 || bytes > size - at - 20 - csize) return bad();
        st.stage = u32(at + 8);
        st.control = at + 20;
        st.code = st.control + csize;
        at = st.code + bytes;
        if (csize < kControlSize || !control_end(seed.blob.data() + st.control, &st.end) || st.end > bytes) {
            st.end = 0;   // (not one this game's programs can be)
            continue;
        }
        st.key = code_key(seed.blob.data() + st.control, seed.blob.data() + st.code, st.end);
        // (only for RX_VK_SEED_CHECK, whose miss_note reads it: a seed opened in play (prepare_background) filled it while the
        // replay's misses read it, an unordered_set rehashed under a reader)
        if (seed_check) seed_keys.insert(st.key);
        seed.index.emplace(st.key, (uint32_t)(&st - seed.stages.data()));
        std::memcpy(st.sph, seed.blob.data() + st.code, std::min<size_t>(sizeof st.sph, st.end));
    }
    seed.programs.resize(nprograms);
    for (auto& list : seed.programs) {
        if (size - at < 4) return bad();
        const uint32_t n = u32(at);
        if (n > (size - at - 4) / 4) return bad();
        list.resize(n);
        if (n) std::memcpy(list.data(), seed.blob.data() + at + 4, (size_t)n * 4);
        for (const uint32_t k : list)
            if (k >= nstages) return bad();
        at += 4 + (size_t)n * 4;
    }
    return seed.programs.size();
}

void seed_close() {
    seed = Seed{};
    disk_listing = false;
}


std::unique_ptr<Program> seed_translate(const SeedStage* const by_stage[8], const uint32_t attributes[16], const uint8_t color_types[8],
                                        uint64_t* key_out);

/// (longshot) How many variants of key are in memory, made or read in already, their variant hashes to *variants. They are kept
/// too, though disk_records no longer lists them: program_cache_load and program_cache_load_some take a key's records out as they
/// read them. By disk_records alone the prepare in play (prepare_background) translated again every program the precompile had
/// read, every kept compute program among them, and kept each a second time
size_t loaded_variants(uint64_t key, std::unordered_set<uint64_t>* variants) {
    std::lock_guard lk(shader_mu);
    const auto it = programs.find(key);
    if (it == programs.end()) return 0;
    size_t n = 0;
    for (const auto& p : it->second)
        if (p->ready.load(std::memory_order_acquire) && !p->failed && p->seg.hash == 0) {   // (longshot: not a segmented one)
            n++;
            if (variants) variants->insert(p->variant);
        }
    return n;
}

// (the game's skinned models read their bone indices as unsigned integers from generic attributes 6 and 7: each vertex program that
// reads those is also made that way)
std::unique_ptr<Program> seed_program(size_t i, int inputs) {
    static const uint8_t no_types[8]{};
    uint32_t attributes[16]{};
    if (inputs) {
        nvn_va_st a{};
        a.fmt = NVN_FORMAT_RGBA8UI;
        std::memcpy(&attributes[6], &a, 4);
        if (inputs == 2) attributes[7] = attributes[6];
    }
    const SeedStage* by_stage[8]{};
    for (const uint32_t k : seed.programs[i]) {
        if (!seed.stages[k].end) return nullptr;
        by_stage[seed.stages[k].stage & 7] = &seed.stages[k];
    }
    const SeedStage* one = by_stage[5] ? by_stage[5] : by_stage[7] ? by_stage[7] : by_stage[0];
    if (!one) return nullptr;
    if (inputs) {   // (a variant only where it changes what the program reads)
        if (by_stage[5] || by_stage[7]) return nullptr;
        const auto read = [&](size_t g) {
            const auto used = reinterpret_cast<const Shader::ProgramHeader*>(by_stage[0]->sph)->vtg.InputGeneric(g);
            return used[0] || used[1] || used[2] || used[3];
        };
        if (!read(6) || (inputs == 2 && !read(7))) return nullptr;
    }
    return seed_translate(by_stage, attributes, no_types, nullptr);
}

/// The program of these seed stages for these vertex inputs and colour outputs, translated and kept (null: kept already, or it does
/// not translate); its key to *key_out
std::unique_ptr<Program> seed_translate(const SeedStage* const by_stage[8], const uint32_t attributes[16], const uint8_t color_types[8],
                                        uint64_t* key_out) {
    // the key first, from what the stages say of themselves: a program kept already is only read back
    Code head[8];   // (the back end's Code is a large object only once parsed)
    for (int k = 0; k < 8; k++)
        if (by_stage[k]) head[k].key = by_stage[k]->key, std::memcpy(head[k].sph, by_stage[k]->sph, sizeof head[k].sph);
    const Code* fs_head = by_stage[1] ? &head[1] : nullptr;
    const uint64_t key = by_stage[5] ? by_stage[5]->key
                         : by_stage[7] ? mesh_key(by_stage[6] ? &head[6] : nullptr, head[7], fs_head, nullptr, color_types)
                                       : graphics_key(head[0], fs_head, attributes, color_types);
    if (key_out) *key_out = key;
    bool have;
    {
        std::lock_guard lk(disk_mu);
        have = disk_records.count(key) != 0;
    }
    if (have || loaded_variants(key, nullptr)) return nullptr;
    Code code[8];
    for (int k = 0; k < 8; k++)
        if (by_stage[k]) {
            code[k] = stage_of_seed(*by_stage[k]);
            if (!code[k].ok) return seed_stage_failed(code[k], key), st_failed++, nullptr;
        }
    auto blank = std::make_unique<NvnState>();
    blank->nvattr = 16;
    std::memcpy(blank->vattr, attributes, sizeof blank->vattr);
    auto p = std::make_unique<Program>();
    p->key = key;
    p->compute = by_stage[5] != nullptr;
    const bool mesh = by_stage[7] != nullptr;
    if (mesh && !dev.mesh_shader && !dev.mesh_fallback) return nullptr;
    p->fallback = mesh && dev.uses_mesh_fallback(by_stage[6] != nullptr);
    p->mesh = mesh && !p->fallback;
    if (mesh)
        translate_mesh_into(*p, *blank, by_stage[6] ? &code[6] : nullptr, code[7], nullptr, by_stage[1] ? &code[1] : nullptr, color_types);
    else if (p->compute) {
        seed_cs_control = seed.blob.data() + by_stage[5]->control;
        translate_into(*p, *blank, nullptr, nullptr, &code[5], color_types);
        seed_cs_control = nullptr;
    } else
        translate_into(*p, *blank, &code[0], by_stage[1] ? &code[1] : nullptr, nullptr, color_types);
    return p;
}

static const SeedStage* seed_compute_stage(size_t i) {
    const SeedStage* cs = nullptr;
    for (const uint32_t k : seed.programs[i])
        if ((seed.stages[k].stage & 7) == 5) cs = &seed.stages[k];
    return cs;
}

bool seed_is_compute(size_t i) {
    return seed_compute_stage(i) != nullptr;
}

size_t seed_compute_warm_count(size_t i, bool (*stock)(uint64_t), bool (*selected)(uint64_t)) {
    const SeedStage* cs = seed_compute_stage(i);
    if (!cs || !cs->end) return 0;
    const bool alternate = Shader::Optimization::IsSimTurfPoolProducer(cs->key) && selected(turf_program_key(cs->key, true));
    return size_t(stock(cs->key)) + size_t(alternate);
}

// (longshot) The seed's compute programs, each with its texture variants. A program's texture questions are answered in play by the
// textures bound (Program::answers), which nothing before the game knows; the questions themselves are few, so each is tried with every
// answer it can get, and an answer that changes the SPIR-V makes a variant. Variants of two answers and more are taken fewest first, up
// to cap: one of them is the variant play makes, which still_valid then finds kept. All go to longshot_programs.bin, as play keeps them,
// and each new one is given to made (its modules live until it returns)
SeedVariants seed_compute(size_t i, size_t cap, const std::function<void(Program&)>& made,
                          const std::function<bool(uint64_t)>& want_actor,
                          const std::function<bool(Program&)>& before_save) {
    static const uint8_t no_types[8]{};
    SeedVariants r;
    const SeedStage* cs = seed_compute_stage(i);
    if (!cs || !cs->end) return r;
    const bool actor_turf = bool(want_actor);
    if (actor_turf && !Shader::Optimization::IsSimTurfPoolProducer(cs->key)) return r;
    const uint64_t key = turf_program_key(cs->key, actor_turf);
    if (actor_turf && !want_actor(key)) return r;
    // (the variants kept already, by play or an earlier prepare: the others are
    // still asked for, as a kept base says nothing of them)
    std::unordered_set<uint64_t> variants;
    {
        std::lock_guard lk(disk_mu);
        if (auto it = disk_records.find(key); it != disk_records.end())
            for (const DiskRecord& d : it->second) {
                std::vector<uint8_t> data(d.size), plain;
                if (_fseeki64(disk_in, d.at, SEEK_SET) || fread(data.data(), 1, d.size, disk_in) != d.size) continue;
                const uint8_t* payload = nullptr;
                size_t payload_size = 0;
                if (!program_cache_payload(data.data(), data.size(), d.kind, plain, &payload, &payload_size)) continue;
                Reader rd{payload, payload + payload_size};
                Program q;
                rd.get<uint32_t>();
                rd.list(q.answers);
                if (!rd.bad) variants.insert(answers_hash(q));
            }
    }
    loaded_variants(key, &variants);
    const size_t had = variants.size();
    const Code code = stage_of_seed(*cs);
    if (!code.ok) return seed_stage_failed(code, key), st_failed++, r.failed = true, r;
    auto blank = std::make_unique<NvnState>();
    blank->nvattr = 16;
    seed_cs_control = seed.blob.data() + cs->control;
    struct Reset { ~Reset() { seed_cs_control = nullptr, forced = nullptr, seed_capture = nullptr; } } reset;
    Forced f;
    uint32_t count = 0, end = 0;
    f.lo = compute_ssbo_table(*blank, &count, &end) + 16 * count;   // (the texture handles follow the storage buffers)
    f.hi = end;
    struct Try {
        std::unique_ptr<Program> p;
        std::vector<std::vector<uint32_t>> spirv;
        std::vector<std::pair<uint32_t, uint8_t>> asked;
    };
    const auto run = [&](std::map<std::pair<uint32_t, uint8_t>, uint8_t> want) {
        Try t;
        f.asked.clear();
        f.want = std::move(want);
        t.p = std::make_unique<Program>();
        t.p->key = key;
        t.p->compute = true;
        forced = &f, seed_capture = &t.spirv;
        translate_into(*t.p, *blank, nullptr, nullptr, &code, no_types, actor_turf);
        forced = nullptr, seed_capture = nullptr;
        t.asked = f.asked;
        return t;
    };
    const auto drop = [](Try& t) {
        for (Stage& st : t.p->stages)
            if (st.module) vkDestroyShaderModule(dev.device, st.module, nullptr), st.module = VK_NULL_HANDLE;
    };
    std::vector<Try> kept;
    kept.push_back(run({}));
    if (kept[0].p->failed) return drop(kept[0]), r.failed = true, r;
    const auto base_asked = kept[0].asked;
    const auto base_spirv = kept[0].spirv;
    r.questions = base_asked.size();
    // each question alone: the answers that change the SPIR-V
    std::vector<std::vector<uint8_t>> options(base_asked.size());
    for (size_t q = 0; q < base_asked.size(); q++) {
        const uint8_t kind = base_asked[q].second, plain = kind ? 0 : (uint8_t)Shader::TextureType::Color2D;
        for (uint8_t a = 0; a < (kind ? 2 : 9); a++) {
            if (a == plain) continue;
            Try t = run({{base_asked[q], a}});
            if (!t.p->failed && t.asked == base_asked && t.spirv != base_spirv && kept.size() < cap) {
                options[q].push_back(a);
                kept.push_back(std::move(t));
            } else {
                drop(t);
            }
        }
    }
    // then two answers and more, fewest first
    std::vector<size_t> open;
    for (size_t q = 0; q < options.size(); q++)
        if (!options[q].empty()) open.push_back(q);
    for (size_t n = 2; n <= open.size() && kept.size() < cap; n++) {
        std::vector<size_t> pick(n), choice(n);
        for (size_t k = 0; k < n; k++) pick[k] = k;
        for (;;) {   // (each n of the open questions, each answer of each)
            std::fill(choice.begin(), choice.end(), 0);
            for (;;) {
                if (kept.size() >= cap) break;
                std::map<std::pair<uint32_t, uint8_t>, uint8_t> want;
                for (size_t k = 0; k < n; k++) want[base_asked[open[pick[k]]]] = options[open[pick[k]]][choice[k]];
                Try t = run(std::move(want));
                if (!t.p->failed && t.asked == base_asked) kept.push_back(std::move(t));
                else drop(t);
                size_t k = 0;
                while (k < n && ++choice[k] == options[open[pick[k]]].size()) choice[k++] = 0;
                if (k == n) break;
            }
            if (kept.size() >= cap) break;
            size_t k = n;
            while (k > 0 && pick[k - 1] == open.size() - n + k - 1) k--;
            if (k == 0) break;
            pick[k - 1]++;
            for (size_t j = k; j < n; j++) pick[j] = pick[j - 1] + 1;
        }
    }
    r.capped = kept.size() >= cap;
    for (Try& t : kept) {
        if (t.p->wmma16_software) software_remember(t.p->key);
        if (variants.insert(t.p->variant).second) {
            if (before_save && !before_save(*t.p)) r.failed = true;
            else {
                spv_profile_lines(*t.p, t.spirv), program_cache_save(*t.p, t.spirv), r.variants++;   // (RX_VK_SPV_PROFILE: the kept ones)
                if (made) made(*t.p);
            }
        }
        drop(t);
    }
    r.kept = had && !r.variants && !r.failed;
    return r;
}


/// (longshot) a program of the pipeline state list (vk_draw.cpp): by its stages' code keys (graphics: vertex, fragment; mesh: mesh,
/// fragment, task), as the seed holds them, and the vertex input and colour output types it was drawn with
std::unique_ptr<Program> seed_program_of(const uint64_t code[3], bool mesh, const uint32_t attributes[16], const uint8_t color_types[8],
                                         uint64_t* key_out) {
    *key_out = 0;
    const SeedStage* by_stage[8]{};
    const int want[3] = {mesh ? 7 : 0, 1, mesh ? 6 : -1};
    for (int k = 0; k < 3; k++) {
        if (!code[k]) continue;
        const auto it = seed.index.find(code[k]);
        if (want[k] < 0 || it == seed.index.end()) return nullptr;
        const SeedStage& st = seed.stages[it->second];
        if ((int)(st.stage & 7) != want[k]) return nullptr;
        by_stage[want[k]] = &st;
    }
    if (!by_stage[want[0]]) return nullptr;
    return seed_translate(by_stage, attributes, color_types, key_out);
}
// A repeat preparation can already have the alternate on disk. Match the same portable answers before translating.
static const Program* seed_draw_kept(uint64_t key, const Program& stock) {
    {
        std::lock_guard lk(shader_mu);
        program_cache_load(key, programs[key]);
    }
    return program_find_portable(key, portable_variant(stock));
}

/// (seed_variant_of, seed_plain_of) the variant translated with the questions and answers given, or with none: nothing bound, each
/// slot answers what its instruction declares (as seed_translate's program), and the questions asked are noted
static const Program* seed_variant_made(const uint64_t code[3], bool mesh, const uint32_t attributes[16], const uint8_t color_types[8],
                                        const std::vector<uint8_t>* questions, const std::vector<Program::Answer>* answers,
                                        const Program* stock = nullptr, std::shared_ptr<const program_hooks::Curve> curve = nullptr) {
    const SeedStage* by_stage[8]{};
    const int want[3] = {mesh ? 7 : 0, 1, mesh ? 6 : -1};
    for (int k = 0; k < 3; k++) {
        if (!code[k]) continue;
        const auto it = seed.index.find(code[k]);
        if (want[k] < 0 || it == seed.index.end()) return nullptr;
        const SeedStage& st = seed.stages[it->second];
        if ((int)(st.stage & 7) != want[k]) return nullptr;
        by_stage[want[k]] = &st;
    }
    if (!by_stage[want[0]]) return nullptr;
    Code code_of[8];
    for (int k = 0; k < 8; k++)
        if (by_stage[k]) {
            code_of[k] = stage_of_seed(*by_stage[k]);
            if (!code_of[k].ok) return nullptr;
        }
    const Code* fs = by_stage[1] ? &code_of[1] : nullptr;
    auto blank = std::make_unique<NvnState>();
    blank->nvattr = 16;
    std::memcpy(blank->vattr, attributes, sizeof blank->vattr);
    auto p = std::make_unique<Program>();
    if (!mesh) p->curve = curve ? curve : curve_for(fs);
    p->key = mesh ? mesh_key(by_stage[6] ? &code_of[6] : nullptr, code_of[7], fs, nullptr, color_types)
                  : graphics_key(code_of[0], fs, attributes, color_types, p->curve.get());
    const bool actor_turf = mesh && stock;
    if (stock) {
        if (actor_turf) p->key = turf_program_key(p->key, true);
        if (p->key == stock->key) return nullptr;
        if (const Program* kept = seed_draw_kept(p->key, *stock)) return kept;
    }
    if (mesh && !dev.mesh_shader && !dev.mesh_fallback) return nullptr;
    p->fallback = mesh && dev.uses_mesh_fallback(by_stage[6] != nullptr);
    p->mesh = mesh && !p->fallback;
    p->codes[0] = code[0], p->codes[1] = code[1], p->codes[2] = code[2];
    if (questions) questions_in = questions, questions_at = 0, answers_in = answers;
    struct Reset { ~Reset() { questions_in = nullptr, answers_in = nullptr; } } reset;
    if (mesh) translate_mesh_into(*p, *blank, by_stage[6] ? &code_of[6] : nullptr, code_of[7], nullptr, fs, color_types,
                                  actor_turf, actor_turf);
    else translate_into(*p, *blank, &code_of[0], fs, nullptr, color_types);
    if (p->failed) {
        for (Stage& st : p->stages)
            if (st.module) vkDestroyShaderModule(dev.device, st.module, nullptr);
        return nullptr;
    }
    std::lock_guard lk(shader_mu);
    auto& variants = programs[p->key];
    for (auto& v : variants)
        if (v->variant == p->variant && v->mesh == p->mesh && v->fallback == p->fallback && v->ready.load(std::memory_order_acquire) &&
            !v->failed) {
            for (Stage& st : p->stages)
                if (st.module) vkDestroyShaderModule(dev.device, st.module, nullptr);
            return v.get();
        }
    variants.push_back(std::move(p));
    return variants.back().get();
}
const Program* seed_variant_of(const uint64_t code[3], bool mesh, const uint32_t attributes[16], const uint8_t color_types[8],
                               const std::vector<uint8_t>& questions, const std::vector<Program::Answer>& answers) {
    return seed_variant_made(code, mesh, attributes, color_types, &questions, &answers);
}
const Program* seed_plain_of(const uint64_t code[3], bool mesh, const uint32_t attributes[16], const uint8_t color_types[8]) {
    return seed_variant_made(code, mesh, attributes, color_types, nullptr, nullptr);
}

const Program* seed_draw_variant(const Program& stock, const uint64_t code[3], bool mesh, const uint32_t attributes[16],
                                 const uint8_t color_types[8], const program_hooks::Table* hooks) {
    std::shared_ptr<const program_hooks::Curve> curve;
    if (mesh) {
        if (!sim_turf_pools_available()) return nullptr;
        // Cheap necessary condition from PatchPoolReader. The IR pass itself decides before SPIR-V is made.
        bool candidate = false;
        for (const Stage& st : stock.stages)
            if (st.nvn_stage == 7)
                for (const auto& d : st.info.storage_buffers_descriptors)
                    if (d.count == 1 && d.cbuf_index == 0) candidate = true;
        if (!candidate) return nullptr;
    } else {
        if (!hooks || hooks->curves.empty() || !code[1]) return nullptr;
        const auto it = seed.index.find(code[1]);
        if (it == seed.index.end()) return nullptr;
        const SeedStage& fs = seed.stages[it->second];
        if (!fs.end || (fs.stage & 7) != 1) return nullptr;
        curve = hooks->curve_for(program_hooks::Words::of(seed.blob.data() + fs.code, fs.end));
        if (!curve) return nullptr;
    }
    const auto answers = answers_portable(stock);
    return seed_variant_made(code, mesh, attributes, color_types, &stock.questions, &answers, &stock, curve);
}

const Program* program_find_portable(uint64_t key, uint64_t variant) {
    std::lock_guard lk(shader_mu);
    auto it = programs.find(key);
    if (it == programs.end()) return nullptr;
    for (auto& p : it->second)
        if (p->ready.load(std::memory_order_acquire) && !p->failed && portable_variant(*p) == variant) return p.get();
    return nullptr;
}
const Program* program_find_plain(uint64_t key) {
    std::lock_guard lk(shader_mu);
    auto it = programs.find(key);
    if (it == programs.end()) return nullptr;
    for (auto& p : it->second) {
        if (!p->ready.load(std::memory_order_acquire) || p->failed || p->seg.hash != 0) continue;
        // (an answer for each slot record_answers counts, each the type its instruction declares, as record_answers makes it with
        // nothing bound: not a variant that asked nothing, which stands for any textures)
        // (longshot) with texel codecs on, a codec for each texel buffer too, each its declaration's; the texture answers then
        // may be none, a variant that asked nothing about its textures
        size_t slots = 0, texels = 0;
        for (const Stage& st : p->stages) {
            for (const auto& d : st.info.texture_descriptors) slots += d.count == 1;
            for (const auto& d : st.info.image_descriptors) slots += d.count == 1;
            if (texel_codecs_on()) {
                for (const auto& d : st.info.texture_buffer_descriptors) texels += d.count == 1;
                for (const auto& d : st.info.image_buffer_descriptors) texels += d.count == 1;
            }
        }
        size_t texture_answers = 0, texel_answers = 0;
        for (const Program::Answer& a : p->answers) (is_texel(a) ? texel_answers : texture_answers)++;
        bool plain = texel_answers == texels && (texture_answers == slots || (texture_answers == 0 && texels > 0));
        for (size_t i = 0; plain && i < p->answers.size(); i++) {
            const Program::Answer& a = p->answers[i];
            plain = answers_fit(*p, {a}) && a.type == canonical_answer(*p, a, declared_of(*p, a));
        }
        if (plain) return p.get();
    }
    return nullptr;
}
const Program* program_find(uint64_t key, uint64_t variant) {
    std::lock_guard lk(shader_mu);
    auto it = programs.find(key);
    if (it == programs.end()) return nullptr;
    for (auto& p : it->second)
        if (p->variant == variant && p->ready.load(std::memory_order_acquire) && !p->failed) return p.get();
    return nullptr;
}

void shader_stats(int64_t* translated, int64_t* failed, int64_t* not_translated) {
    static int64_t hits_logged;
    if (st_cache_hits.load() >= hits_logged + 500) logf("vk: %lld programs from the program cache", (long long)(hits_logged = st_cache_hits.load()));
    *translated = st_translated, *failed = st_failed;
    // (each failure is in one of the four counts: the three that are no network left out, each only ever growing, so their
    // sum read now is never below the one read before)
    if (not_translated) *not_translated = st_not_translated + st_mesh_not_translated + st_stage_failed;
}
/// (longshot) After the preparation's "N failed" (vk_draw.cpp prepare_run): how many programs each "not translated" line stands
/// for, whenever it stood for any. Those lines stop at kFailNamed programs each; these add up to N, so no failure goes uncounted.
/// where: where those lines are, as a reader at the default level sees it (the networks' are trace lines, hidden there)
void shader_fail_lines() {
    const auto line = [](const char* what, int64_t n, const char* where) {
        if (n > kFailNamed)
            logf("vk: not translated%s: %lld programs (the first %lld named %s)", what, (long long)n, (long long)kFailNamed, where);
        else if (n)
            logf("vk: not translated%s: %lld program%s (named %s)", what, (long long)n, n == 1 ? "" : "s", where);
    };
    line(", a network left out on this card", st_left_out.load(), "at trace level");
    line("", st_not_translated.load(), "above");
    line(", mesh", st_mesh_not_translated.load(), "above");
    line(", a seed stage that does not parse", st_stage_failed.load(), "above");
}
double shader_translate_ms() {
    return st_translate_ns.load() / 1e6;
}
double shader_translate_wait_ms() {
    return st_translate_wait_ns.load() / 1e6;
}

void program_released(const nvn_prog* p) {
    if (!p) return;
    std::lock_guard lk(shader_mu);
    code_heads.erase(p->serial);
    const auto it = codes.find(p->serial);
    if (it == codes.end()) return;
    bool held;
    {   // (kept: the code the draws before the release made, for those after it)
        std::lock_guard kl(kept_mu);
        const auto k = kept.find(p->serial);
        held = k != kept.end();
        if (k != kept.end() && k->second.lowered.empty()) k->second.lowered = it->second;
    }
    if (held) cs_layout_forget(p->serial);   // (its compute layout from here on: that code's control section, kept_control)
    codes.erase(it);
}
ProgramKept program_keep(const nvn_prog* p) {
    ProgramKept r;
    if (!p || !host->nvn_program_bound(p->serial)) return r;
    {
        std::lock_guard lk(kept_mu);
        if (kept.count(p->serial)) return r;   // (released again: the first release's bytes)
    }
    Kept k;
    for (uint32_t i = 0; i < p->nstage && i < 6; i++) {
        StageBytes b;
        if (!read_stage_bytes(p->sd[i], b, host->nvn_gpu_snapshot)) {   // (no code for it: never a live read of it)
            r.unread++;
            continue;
        }
        k.size += b.control.size() + b.area.size(), k.bytes.push_back(std::move(b));
    }
    r.bytes = k.size;
    std::lock_guard lk(kept_mu);
    r.kept = kept.try_emplace(p->serial, std::move(k)).second;
    r.now = kept.size();
    return r;
}
int kept_control(uint64_t serial, uint16_t stage, uint8_t* ctl) {
    std::lock_guard lk(kept_mu);
    const auto it = kept.find(serial);
    if (it == kept.end()) return -1;
    for (const SharedCode& c : it->second.lowered)   // (the code the dispatches run, the draws' before the release or the kept bytes')
        if (c && c->stage == stage) return std::memcpy(ctl, c->control.data(), kControlSize), 1;
    for (const StageBytes& b : it->second.bytes) {
        uint16_t st = 0;
        std::memcpy(&st, b.control.data() + 0x56, 2);
        if (st == stage) return std::memcpy(ctl, b.control.data(), kControlSize), 1;
    }
    return 0;
}
KeptDropped program_kept_drop(bool (*bound)(uint64_t serial)) {
    KeptDropped d;
    const auto owned = [bound](uint64_t s) { return host->nvn_program_bound(s) == 2 || bound(s); };
    {
        std::lock_guard lk(kept_mu);
        d.now = kept.size();
        if (std::none_of(kept.begin(), kept.end(), [&](const auto& kv) { return !owned(kv.first); })) return d;
    }
    // (codes, then kept: the code lowered by serial goes with the bytes. shader_mu is held through whole translations: a present
    // does not wait for one, a later present lets them go)
    std::unique_lock lk(shader_mu, std::try_to_lock);
    if (!lk.owns_lock()) return d;
    std::lock_guard kl(kept_mu);
    for (auto it = kept.begin(); it != kept.end();) {
        if (owned(it->first)) {
            ++it;
            continue;
        }
        d.programs++, d.bytes += it->second.size;
        codes.erase(it->first);
        code_heads.erase(it->first);
        it = kept.erase(it);
    }
    d.now = kept.size();
    return d;
}

// ---- (longshot) A guest program as the game makes it (nvnProgramSetShaders), before any draw: vk_programs.cpp. Its stages are
// read from the game's memory and hashed as a draw's are (code_key), but not lowered: only what names the program (the stages'
// code keys) and what its key is made of (graphics_key, mesh_key: the headers). Kept by the program's serial, under a lock of
// their own: the game's thread calls this, and shader_mu is held through whole translations ----
namespace {
std::mutex created_mu;
std::unordered_map<uint64_t, std::vector<Code>> created_codes;
Code parse_code_head(const uint8_t* ctl, const std::vector<uint8_t>& area, uint64_t key) {
    Code c;
    uint32_t len;
    uint16_t st;
    std::memcpy(&len, ctl + 0x38, 4);
    std::memcpy(&st, ctl + 0x56, 2);
    c.key = key;
    c.stage = st;
    if (st == 1) c.words = program_hooks::Words::of(area.data(), area.size()), c.has_words = true;   // (as parse_code)
    const bool graphics = st != 5;
    if (graphics) std::memcpy(c.sph, area.data(), std::min<size_t>(sizeof c.sph, area.size()));
    c.header_only = graphics && len <= kAmpereHeader + 16;
    c.ok = true;
    return c;
}
Code read_code_head(const nvn_stage_data& sd) {
    uint8_t ctl[kControlSize];
    uint32_t end = 0;
    if (!sd.control || !sd.data || !host->gpu_read(sd.control, ctl, sizeof ctl) || !control_end(ctl, &end)) return {};
    std::vector<uint8_t> area(end);
    if (!host->gpu_read(sd.data, area.data(), end)) return {};
    return parse_code_head(ctl, area, code_key(ctl, area.data(), end));
}
bool created_code_heads(uint64_t serial, std::vector<SharedCode>& v) {
    std::lock_guard lk(created_mu);
    const auto it = created_codes.find(serial);
    if (it == created_codes.end() || it->second.empty()) return false;
    v.reserve(it->second.size());
    for (const Code& c : it->second) v.push_back(std::make_shared<const Code>(c));
    return true;
}
struct CreatedStages {
    const Code *vs = nullptr, *fs = nullptr, *task = nullptr, *mesh = nullptr, *prim = nullptr, *compute = nullptr;
};
CreatedStages created_stages(const std::vector<Code>& cs) {
    CreatedStages o;
    for (const Code& c : cs) {
        if (c.header_only) o.prim = &c;
        else if (c.stage == 0) o.vs = &c;
        else if (c.stage == 1) o.fs = &c;
        else if (c.stage == 5) o.compute = &c;
        else if (c.stage == 6) o.task = &c;
        else if (c.stage == 7) o.mesh = &c;
    }
    return o;
}
} // namespace

CreatedProgram program_created_read(const nvn_prog& prog) {
    CreatedProgram out;
    std::vector<Code> cs;
    for (uint32_t i = 0; i < prog.nstage && i < 6; i++) {
        Code c = read_code_head(prog.sd[i]);
        if (c.ok) cs.push_back(std::move(c));
    }
    const CreatedStages st = created_stages(cs);
    out.stages = (int)cs.size();
    if (st.compute) {
        out.compute = true, out.codes[0] = st.compute->key;
    } else if (st.mesh) {
        out.mesh = true, out.codes[0] = st.mesh->key, out.codes[1] = st.fs ? st.fs->key : 0;
        out.codes[2] = st.task ? st.task->key : 0, out.codes[3] = st.prim ? st.prim->key : 0;
    } else if (st.vs) {
        out.codes[0] = st.vs->key, out.codes[1] = st.fs ? st.fs->key : 0;
    } else {
        return out;
    }
    out.ok = true;
    std::lock_guard lk(created_mu);
    created_codes[prog.serial] = std::move(cs);
    return out;
}
uint64_t program_created_key(uint64_t serial, const uint32_t vattr[16], const uint8_t color_types[8]) {
    std::lock_guard lk(created_mu);
    const auto it = created_codes.find(serial);
    if (it == created_codes.end()) return 0;
    const CreatedStages st = created_stages(it->second);
    if (st.compute) return st.compute->key;
    if (st.mesh) return mesh_key(st.task, *st.mesh, st.fs, st.prim, color_types);
    if (!st.vs) return 0;
    const auto curve = curve_for(st.fs);
    return graphics_key(*st.vs, st.fs, vattr, color_types, curve.get());
}
void program_created_forget(uint64_t serial) {
    std::lock_guard lk(created_mu);
    created_codes.erase(serial);
}
// (longshot) When longshot_left_out_*.bin has no record for a kept network (e.g. a program cache seeded from the shader store
// into a fresh game folder), check a compute cooperative-matrix program once on cache load against Wmma16Fits and remember it
// if it runs in software. Checking on load keeps program_software_known() off shader_mu and allocation-free on repeat polls.
void program_note_loaded(const Program& p) {
    if (!dev.coopmat_ready.load(std::memory_order_acquire)) return;
    if (!Shader::Backend::SPIRV::mma_wmma16 || Shader::Backend::SPIRV::mma_software) return;
    if (p.failed || !p.compute || p.stages.empty()) return;
    const Shader::Info& info = p.stages[0].info;
    if (!info.uses_cooperative_matrix) return;
    {
        std::lock_guard<std::mutex> lk(left_out_mu);
        left_out_load();
        if (left_out_keys.count(~p.key) != 0 || !wmma16_fit_checked.insert(p.key).second) return;
    }
    Shader::IR::Program ir{};
    ir.stage = Shader::Stage::Compute;
    ir.workgroup_size = p.workgroup;
    ir.shared_memory_size = p.shared_memory;
    ir.info.uses_int8 = info.uses_int8;
    ir.info.uses_int16 = info.uses_int16;
    const uint64_t threads = uint64_t(p.workgroup[0]) * p.workgroup[1] * p.workgroup[2];
    if (!Shader::Backend::SPIRV::Wmma16Fits(profile_pinned(threads), ir)) software_remember(p.key);
}
int64_t shader_translated() {
    return st_translated.load();
}

} // namespace mkwvk
