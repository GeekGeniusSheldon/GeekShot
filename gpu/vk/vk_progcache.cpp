// (longshot) The program cache: longshot_programs.bin (and its .idx) beside the game, what translation made, kept between runs; its
// reads for play, the precompile, the prediction and the prepare; and the sizes of the prepare's worker pools.
//
// Not part of the translator stamp (builder/crates/build-compile/src/generated/shader_stamp.rs: vk_shader.cpp, vk_bank.cpp, vk_state.h and the recompiler's
// folders): a change here keeps every player's translated programs. What the cache is good for is program_cache_stamp: the
// translator's stamp (translator_stamp, vk_shader.cpp), kProgramCacheFormat below and, on MoltenVK, the pipeline key's fan word
// (fan_key.h kStampWord). A change to what a record holds or how it is laid out (put_head/get_head, put_info/get_info,
// program_cache_save/program_cache_read, the file and index heads) must raise
// kProgramCacheFormat: a cache of the old format is then not read, and the next start prepares again. That includes the types
// written as they lie in memory: Program::Answer, the questions, Stage::c1 and the head's words (vk_shader.h, which the translator
// stamp does not cover); the static_asserts beside kProgramCacheFormat stop a build whose layout of those changed, so that it is
// raised. (Shader::Info, also written as it lies, is the recompiler's: its folders are in the translator stamp.) longshot_prepared.bin
// is stamped with program_cache_stamp too, so it goes with it. The pipeline side is judged apart: the driver's pipeline cache, the
// .built record, the module identifiers and the prediction's keys and sample by pipelines_stamp_ok (this translator under any
// format up to this one: a format change leaves the SPIR-V, the program keys and their variants as they were), and the driver's
// pipeline cache, across a translator change too, within its bound (pcache_stamp.h). The pipeline notes have a stamp of their own
// (vk_draw.cpp notes_stamp): they hold what the game asked, and a note whose key this translator makes otherwise is passed over
// (note_key_holds). So no format bump drops the pipeline side
#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <dlfcn.h>
#else
#include <fcntl.h>   // (_O_RDONLY: open_shared)
#endif
#include <io.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "zstd.h"

#include "shader_recompiler/shader_info.h"
#include "longshot_env.h"
#include "fallback_loaded.h"
#include "start_steps.h"
#include "fallback_size_policy.h"
#include "fallback_lanes.h"
#include "spirv_lengths.h"
#include "private_memory.h"
#include "vk_paths.h"
#include "spirv_pack.h"
#include "vk_internal.h"
#include "vk_progcache.h"
#include "prepare_workers.h"
#include "threaded_rendering.h"   // (longshot: usable_cores counts by threaded::cores_of)
#include "vk_programs.h"
#include "fan_key.h"   // (FanKey: the stamp's word on MoltenVK)
#include "vk_rt.h"   // (gi_patch_fragment)
#include "thread_stack.h"   // (thread_stack::thread: the loaders' threads, a big stack on macOS)
#include "vk_temporal.h"   // (longshot, #1449: temporal_meshcap_program / temporal_meshcap_translated, the mesh capture's code)

namespace mkwvk {

/// (longshot) The cache's own format: raise it with any change to what a record holds or how the file or its index is laid out.
/// 2: a stage's SPIR-V may be a reference into the shader store (spirv_pack.h), and the file's head names the store
/// 3: the reference keeps the words' hash too, which a read of them checks
/// 4: the references name places in the compressed store (spirv.zpack): a cache naming a spirv.pack starts over
/// 5: a record's answers may hold texel buffer codecs (Program::Answer with desc | Program::kTexelAnswer, vk_shader.cpp texel_entries)
/// 6: a record's head holds Program::presence_words (NullShader: the presence bits its stages read, Profile::emulate_null_descriptors)
constexpr uint32_t kProgramCacheFormat = 6;
/// The format this device's cache is written and read in: kProgramCacheFormat on MoltenVK, where formats 5 and 6 add what only it
/// fills (texel codecs' answers, presence_words); 4 elsewhere, so every other GPU keeps its cache's format and records as they were
uint32_t program_cache_format() {
    return dev.driver_id == VK_DRIVER_ID_MOLTENVK ? kProgramCacheFormat : 4u;
}
// (what a record holds as it lies in memory, as format 1 has it: a build that changes one stops here. Raise kProgramCacheFormat, then
// change these to the new layout)
static_assert(sizeof(Program::Answer) == 6 && offsetof(Program::Answer, stage) == 0 && offsetof(Program::Answer, desc) == 2 &&
              offsetof(Program::Answer, type) == 4 && offsetof(Program::Answer, image) == 5 &&
              std::is_trivially_copyable_v<Program::Answer>, "Program::Answer's layout is in the program cache's records");
static_assert(std::is_same_v<decltype(Program::answers), std::vector<Program::Answer>>, "the answers are written whole");
static_assert(std::is_same_v<decltype(Program::questions), std::vector<uint8_t>>, "the questions are written as bytes");
static_assert(std::is_same_v<decltype(Stage::c1), std::vector<uint8_t>>, "Stage::c1 is written as bytes");
static_assert(std::is_same_v<decltype(Stage::nvn_stage), int> && sizeof(Stage::vk_stage) == 4, "a stage's two words");
static_assert(std::is_same_v<decltype(Program::workgroup), std::array<uint32_t, 3>> &&
              std::is_same_v<decltype(Program::shared_memory), uint32_t> &&
              std::is_same_v<decltype(Program::fallback_vertices_per_workgroup), uint32_t> &&
              std::is_same_v<decltype(Program::fallback_record_words), uint32_t> &&
              std::is_same_v<decltype(Program::fallback_payload_words), uint32_t> &&
              std::is_same_v<decltype(Program::fallback_task_threads), uint32_t> &&
              std::is_same_v<decltype(Program::presence_words), uint16_t>, "the record head's words (put_head)");

/// The program cache's stamp for this translator had its format been `format`
uint64_t program_cache_stamp_of(uint32_t format) {
    uint64_t h = translator_stamp();
    for (size_t i = 0; i < sizeof format; i++) h = (h ^ ((const uint8_t*)&format)[i]) * 1099511628211ull;
    // (longshot, FanKey: fan_key.h) and on MoltenVK the pipeline key that keeps fans apart ("fank"): the pipeline notes, the
    // predicted keys and the prepare record of before it keyed fans with their class, and a note made by a fan handed its fan
    // pipeline to the class's lists and strips. Only there, as the Apple words: every other GPU keeps its caches
    if (dev.driver_id == VK_DRIVER_ID_MOLTENVK) {
        const uint32_t fans = fan_key::kStampWord;
        for (size_t i = 0; i < sizeof fans; i++) h = (h ^ ((const uint8_t*)&fans)[i]) * 1099511628211ull;
    }
    return h;
}

uint64_t program_cache_stamp() {
    static const uint64_t stamp = program_cache_stamp_of(program_cache_format());
    return stamp;
}

/// Whether a file of the pipeline side stamped `stamp` was made for this translator, by this program cache format or an earlier
/// one. A format change is about how longshot_programs.bin lays out its records, not about the SPIR-V: the pipelines the driver
/// keeps, the notes of which ones play made, the module identifiers and the prediction's keys are all as good as before.
/// (#1809 raised the format from 1 to 3 and nightly-622's first start dropped them all with the program file: the preparation
/// built every pipeline again with nothing in the driver's cache, hours on AMD, though every one of them was still there)
bool pipelines_stamp_ok(uint64_t stamp) {
    if (stamp == program_cache_stamp()) return true;
    static const std::array<uint64_t, kProgramCacheFormat> earlier = [] {   // (made once, as program_cache_stamp is)
        std::array<uint64_t, kProgramCacheFormat> s{};
        for (uint32_t format = 1; format < kProgramCacheFormat; format++) s[format] = program_cache_stamp_of(format);
        return s;
    }();
    for (uint32_t format = 1; format < program_cache_format(); format++)
        if (stamp == earlier[format]) return true;
    return false;
}

// ---- (longshot) The program cache, longshot_programs.bin beside the executable: what translation made, by the key of the
// stages' code and inputs. A program met for the first time stopped the frame for its translation, 9 s of it each run,
// the long stutters when walking somewhere (replay workers in jobs_wait for up to 150 ms). The pipelines themselves were
// already kept (longshot_vk_pipelines.bin). Written as made; good for this translator (LONGSHOT_SHADER_STAMP) and these switches only
// (a file made by another starts again). RX_VK_NO_PROGRAM_CACHE=1: off ----
std::mutex disk_mu;
// (read as wanted: with every program of the game in it the file is gigabytes, and it was read into memory whole)
FILE* disk_in = nullptr;
std::string disk_path;   // (longshot_programs.bin: the precompile opens it once a thread)
std::unordered_map<uint64_t, std::vector<DiskRecord>> disk_records;
// (longshot) the records program_cache_load and program_cache_load_some took out of disk_records as they read them in: still in the
// file, and still kept programs to the prediction (program_cache_each). Without them a first start's prediction saw none of the
// programs the state list's notes name, which its own preparation had just read in: "predicted 0 pipelines" on every new build
std::unordered_map<uint64_t, std::vector<DiskRecord>> disk_taken;
FILE* disk_out = nullptr;
bool disk_write_failed = false;   // (under disk_mu: leave a failed tail for disk_init to remove on the next start)
// (the records' heads, in the file's order, in longshot_programs.idx beside it: see disk_init)
FILE* disk_idx = nullptr;
bool disk_listing = false;
bool disk_on = false;
bool disk_zstd = false;   // (longshot) RX_VK_PROGRAM_CACHE_ZSTD=1: records compressed with zstd, longshot_programs.zst.bin
// (longshot) The shader store (spirv_pack.h): each stage's SPIR-V kept once for all the player's game folders, the record naming
// its place. A stage's code in a record is [u64 words][the words], as format 1 had it, or [u64 words | kStoreWords][i64 place]
// [u64 hash a][u64 hash b] for words in the store (spirv_pack::hash_words: the store gives only those words for it). The file's head names the store its records name (its second word, 0: none), and a file of another
// store starts over (a store made again, the variable naming another, or no record of where the file's store is), except a
// file whose record (longshot_shader_store_ref.txt) names its store and that store is out of reach this run: kept as it is, this
// run uses a separate writable cache (disk_init). Not with RX_VK_PROGRAM_CACHE_ZSTD, whose records are compressed whole
// (never destroyed, as the other globals here: its files closed at a DLL's detach after ExitProcess could wait on a stream lock
// a compile thread ended holding)
spirv_pack::Store* store = new spirv_pack::Store;
bool store_on = false;
constexpr uint64_t kStoreWords = 1ull << 63;
/// (on a stage's or a program's code_at: the words are at this place in the store, not in longshot_programs.bin)
constexpr int64_t kInStore = 1ll << 62;
std::atomic<int64_t> st_cache_hits{0};
constexpr uint32_t kDiskMagic = 0x31505348;
constexpr uint32_t kDiskMagicZstd = 0x32505348;   // ("HSP2": a 20-byte record head, key, stored size, kind)
constexpr uint32_t kIdxMagic = 0x58495048;   // ("HPIX", then a version and the cache's stamp; 20 bytes a record: key, size, kind)
constexpr uint32_t kIdxVersion = 1;
constexpr size_t kIdxEntry = 20;
// (the index's kind word is the record's first flags word: bits 0-3 are compute/mesh/fallback/fallback_task)
constexpr uint32_t kCompressedKind = 16;   // (a zstd record: 8-byte unpacked size, then the frame)
constexpr size_t kZstdHead = 20;           // (the zstd cache's record head: key, stored size, kind; the old cache's is 16)

void idx_put(std::vector<uint8_t>& o, uint64_t key, uint64_t size, uint32_t kind) {
    uint8_t e[kIdxEntry];
    std::memcpy(e, &key, 8), std::memcpy(e + 8, &size, 8), std::memcpy(e + 16, &kind, 4);
    o.insert(o.end(), e, e + kIdxEntry);
}
/// (disk_mu held, or at the start) the index made again whole, for these records in the file's order, and left open to add to
void idx_write(const std::string& path, uint64_t stamp, const std::vector<std::pair<uint64_t, DiskRecord>>& order) {
    if (disk_idx) fclose(disk_idx), disk_idx = nullptr;
    std::vector<uint8_t> o;
    o.reserve(16 + order.size() * kIdxEntry);
    const uint32_t h[2] = {kIdxMagic, kIdxVersion};
    o.insert(o.end(), (const uint8_t*)h, (const uint8_t*)h + 8);
    o.insert(o.end(), (const uint8_t*)&stamp, (const uint8_t*)&stamp + 8);
    for (const auto& [key, d] : order) idx_put(o, key, d.size, d.kind);
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    const bool ok = fwrite(o.data(), 1, o.size(), f) == o.size() && fflush(f) == 0;
    fclose(f);
    if (ok) disk_idx = fopen(path.c_str(), "ab");
    else remove(path.c_str());   // (a short one would only be read as far as it goes, but the next start makes it again anyway)
}


// (longshot) The per-user copy of a prepared program cache, beside the shader store whose SPIR-V its records name: what the
// last preparation of this translator made (program_cache_publish), the start of a game folder that has none of its own
// (disk_init), so that a new folder, or a new build of an unchanged translator, translates nothing again. Named under the
// store's names of format 1 (spirv.pack.*, spirv.idx.*; not yet the launcher's names for the files of now) so that the launcher's Free up space and its count of the store take them
// with it (LongshotLauncher ShaderCaches.StoreFiles), and a store made again leaves no copy naming its old blobs: a copy of
// another store is dropped by disk_init's own check of the file's head anyway. A copy is written beside its place and put
// there whole (rename): a Longshot reading the old one keeps it, and the folder's own file is never shared between two
// Longshots (its lock below)
std::string seed_path(bool idx, uint64_t stamp) {
    char name[64];
    snprintf(name, sizeof name, "%s.programs-%016llx", idx ? "spirv.idx" : "spirv.pack", (unsigned long long)stamp);
    return (std::filesystem::path(store->folder()) / name).string();
}
/// path opened to read, another program free to rename a file over it meanwhile (Windows: FILE_SHARE_DELETE, so a Longshot
/// publishing a new copy under the store's lock is not refused while this one copies the old one out): nullptr when it can't be
FILE* open_shared(const std::string& path) {
#ifdef _WIN32
    const HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    const int fd = _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(h);
        return nullptr;
    }
    FILE* f = _fdopen(fd, "rb");
    if (!f) _close(fd);
    return f;
#else
    return fopen(path.c_str(), "rb");
#endif
}
/// The name a copy is written under before it is renamed to its place: this process's own, so two Longshots copying at once
/// never write one file; the store's prune takes such a name only once it is an hour old (spirv_pack::prune_program_copies)
std::string fresh_name(const std::string& to) { return to + ".new-" + std::to_string((unsigned long)GetCurrentProcessId()); }
/// Everything `from` holds, from its start, written to fresh: true when all of it was
bool copy_out(FILE* from, const std::string& fresh) {
    FILE* to = fopen(fresh.c_str(), "wb");
    if (!to) return false;
    std::vector<char> buf(1 << 20);
    bool ok = _fseeki64(from, 0, SEEK_SET) == 0;
    for (size_t n; ok && (n = fread(buf.data(), 1, buf.size(), from)) > 0;) ok = fwrite(buf.data(), 1, n, to) == n;
    ok = ok && !ferror(from);
    ok = fclose(to) == 0 && ok;
    if (!ok) remove(fresh.c_str());
    return ok;
}
/// fresh renamed to `to` (over it): true when it was; else fresh removed
bool put_in_place(const std::string& fresh, const std::string& to) {
    std::error_code ec, ignored;
    std::filesystem::rename(fresh, to, ec);
    if (ec) std::filesystem::remove(fresh, ignored);
    return !ec;
}
/// Whether the file at path is a program cache of this stamp, by its head
bool cache_of_stamp(const std::string& path, uint32_t magic, uint64_t stamp) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint32_t head[2]{};
    uint64_t kept = 0;
    const bool same = fread(head, 4, 2, f) == 2 && fread(&kept, 8, 1, f) == 1 && head[0] == magic && kept == stamp;
    fclose(f);
    return same;
}
/// The store the cache at path names in its head (its second word) when the head is of this stamp: 0 for none, or another stamp
uint32_t cache_store_of(const std::string& path, uint32_t magic, uint64_t stamp) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return 0;
    uint32_t head[2]{};
    uint64_t kept = 0;
    const bool same = fread(head, 4, 2, f) == 2 && fread(&kept, 8, 1, f) == 1 && head[0] == magic && kept == stamp;
    fclose(f);
    return same ? head[1] : 0;
}

// (longshot) The shader store a folder's cache was written with: <cache folder>/longshot_shader_store_ref.txt, one line, the
// store's id (8 hex digits), a space and its folder (absolute). Since #2629 / #2632 longshot-builder prepares in a store of
// its own (<its cache>/shader-store) and names it to the games it starts (LONGSHOT_SHADER_STORE). A game started by itself
// (from its folder, a developer's tools, a test harness) has no variable and opens the player's default store
// (spirv_pack::default_dir), where the cache's programs are not: the cache started over, every prepared program of the build
// lost. So every start that opens a store writes it here, and a start with no variable opens the folder written here first
// (disk_init). The id says which store the record is of: one of another store than the cache's head names (a write of it
// that failed after the cache moved to another store) says nothing about where the cache's is. Written through a file of
// this process's own and a rename, and only when it changes
std::string store_record_path() { return cache_path("longshot_shader_store_ref.txt"); }
/// The record's line, without its line end; "" for none (no record, an empty one, or more than one line)
std::string store_record_line() {
    std::string s;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(std::filesystem::path(store_record_path()), ec)) return s;   // (a pipe: never read)
    if (FILE* f = fopen(store_record_path().c_str(), "rb")) {
        char buf[4096];
        const size_t n = fread(buf, 1, sizeof buf, f);
        fclose(f);
        if (n < sizeof buf) s.assign(buf, n);
    }
    if (!s.empty() && s.back() == '\n') s.pop_back();   // (one line end, as write_store_record writes it; a CR before it too)
    if (!s.empty() && s.back() == '\r') s.pop_back();
    return s.find_first_of("\r\n") == std::string::npos ? s : std::string();
}
struct StoreRecord {
    uint32_t id = 0;
    std::string folder;   // ("": no record, or not one of this form)
};
StoreRecord store_record() {
    StoreRecord r;
    const std::string s = store_record_line();
    if (s.size() < 10 || s[8] != ' ') return r;
#ifndef _WIN32
    if (s.back() == '\\') return r;   // (Store::open would take that backslash for its separator: never written so)
#endif
    for (const char ch : s)   // (a control character, a NUL or a DEL among them, is no part of a folder this writes)
        if ((unsigned char)ch < 0x20 || (unsigned char)ch == 0x7f) return r;
    uint32_t id = 0;
    for (int i = 0; i < 8; i++) {
        const char c = s[i];
        const int v = c >= '0' && c <= '9'   ? c - '0'
                      : c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                             : -1;
        if (v < 0) return r;
        id = id << 4 | (uint32_t)v;
    }
    if (!id) return r;
    try {   // (only an absolute folder, as write_store_record writes it: a relative one would be read against any folder)
        if (!std::filesystem::path(s.substr(9)).is_absolute()) return r;
    } catch (const std::exception&) {
        return r;
    }
    r.id = id, r.folder = s.substr(9);
    return r;
}
/// A store's folder without the separator Store::open puts at its end (a drive's root keeps it: "D:" alone is relative)
std::string record_form(std::string folder) {
#ifdef _WIN32
    if (folder.rfind("\\\\?\\", 0) == 0) return folder;   // (an extended path \\?\...: kept as it is, its separator too)
    while (folder.size() > 1 && (folder.back() == '/' || folder.back() == '\\') && !(folder.size() == 3 && folder[1] == ':'))
        folder.pop_back();
#else
    while (folder.size() > 1 && folder.back() == '/') folder.pop_back();   // (a backslash is a letter of the name here)
#endif
    return folder;
}
/// A store's folder as the record keeps it: absolute, and on Linux weakly canonical (the links of the part that is there
/// followed, its . and .. gone: a spelling through a folder removed later would not resolve at the next start, and a folder
/// deleted since keeps the form it was written in; not on Windows, where the system's answer is an extended \\?\ path).
/// "" when it has none: a folder the file system's names can't hold, a drive-relative D:x,
/// or (Linux) a name ending in a backslash, which Store::open takes for its separator, so its files are not in the folder
/// the name says (looked at before any link is followed)
std::string recorded_form(const std::string& folder) {
    try {
        const std::string given = record_form(folder);
#ifndef _WIN32
        if (!given.empty() && given.back() == '\\') return std::string();
#endif
        std::error_code ec;
        std::filesystem::path p = std::filesystem::absolute(std::filesystem::path(given), ec);
        if (ec || !p.is_absolute()) return std::string();
#ifndef _WIN32
        std::error_code real;
        if (const std::filesystem::path c = std::filesystem::weakly_canonical(p, real); !real) p = c;
        else p = p.lexically_normal();
#endif
        const std::string where = record_form(p.string());
#ifndef _WIN32
        if (!where.empty() && where.back() == '\\') return std::string();
#endif
        return where;
    } catch (const std::exception&) {
        return std::string();
    }
}
/// Whether two folders in the record's form are one name: on Windows as its file systems mostly compare names, without
/// case (a LOCALAPPDATA spelled in another case is the same folder), elsewhere byte for byte
bool same_recorded_name(const std::string& a, const std::string& b) {
#ifdef _WIN32
    if (a.empty() || b.empty() || a.size() > 32767 || b.size() > 32767) return a == b;
    std::wstring wa(a.size(), L'\0'), wb(b.size(), L'\0');   // (one wide character a byte at most)
    // (the game's strings are UTF-8; one that is not, a name of another code page, is compared byte for byte: two invalid
    // names would both turn into U+FFFD and look alike)
    const int na =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, a.data(), (int)a.size(), wa.data(), (int)wa.size());
    const int nb =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, b.data(), (int)b.size(), wb.data(), (int)wb.size());
    if (na <= 0 || nb <= 0) return a == b;
    return CompareStringOrdinal(wa.data(), na, wb.data(), nb, TRUE) == CSTR_EQUAL;
#else
    return a == b;
#endif
}
void write_store_record(uint32_t id, const std::string& where) {
    char head[16];
    snprintf(head, sizeof head, "%08x ", (unsigned)id);
    const std::string line = head + where;
    // (no longer than store_record_line reads: a record cut there would be taken as none)
    if (!id || where.empty() || line.size() + 1 >= 4096 || store_record_line() == line) return;
    for (const char ch : line)   // (what store_record refuses: a control character, a tab or a DEL among them; no record)
        if ((unsigned char)ch < 0x20 || (unsigned char)ch == 0x7f) return;
    const std::string to = store_record_path(), fresh = fresh_name(to);
    FILE* f = fopen(fresh.c_str(), "wb");
    if (!f) return;
    const bool ok = fwrite(line.data(), 1, line.size(), f) == line.size() && fputc('\n', f) != EOF;
    if (fclose(f) != 0 || !ok) {
        remove(fresh.c_str());
        return;
    }
    put_in_place(fresh, to);
}
/// Where the store the record names is, this start: open (in `store`), gone (another store is there now: it was made
/// again), or not known (its pack not there or not readable: a drive not mounted, a folder moved or deleted, a file held)
enum class RecordedStore { opened, gone, default_store, unknown };
RecordedStore open_recorded(const StoreRecord& rec, spirv_pack::Store& candidate) {
    try {
        namespace fs = std::filesystem;
        const fs::path dir(rec.folder);
        // (what is at p: 1 there, 0 not there, -1 not known (no access, a drive not ready). A path not found is no error,
        // though some libraries set the code for it)
        const auto at = [](const fs::path& p, fs::file_type want) {
            std::error_code ec;
            const fs::file_status st = fs::status(p, ec);
            if (st.type() == fs::file_type::not_found) return 0;
            return ec ? -1 : st.type() == want ? 1 : 0;
        };
        const int pack = at(dir / "spirv.zpack", fs::file_type::regular);
        if (pack < 0) return RecordedStore::unknown;
        // (no pack there: not known, whatever else is there. A folder deleted, a volume not mounted over its mount point
        // (which may hold an older store's lock), a store moved: the cache is kept for the start that reaches it again, or
        // one that names a store. Not made again there either: a store made there would only be another one)
        if (!pack) return RecordedStore::unknown;
        // (nor without its index: Store::open would make the store again over its pack, which main, not looking there,
        // leaves as it is)
        if (at(dir / "spirv.zidx", fs::file_type::regular) <= 0) return RecordedStore::unknown;
        // (the two heads read first, as the store keeps them (its magic, its version, its id): another store's pack there is
        // one made again, so the cache's is gone; a head that is not whole, of another version, or an index of another id
        // than its pack, is a store Store::open would make again over the pack: not opened, not known)
        const auto head_id = [](const fs::path& p, uint32_t magic) -> int64_t {
            FILE* f = open_shared(p.string());   // (Windows: a Longshot replacing the file meanwhile is not refused)
            if (!f) return -1;
            uint32_t h[4]{};
            const bool whole = fread(h, 4, 4, f) == 4;
            fclose(f);
            return whole && h[0] == magic && h[1] == spirv_pack::kVersion && h[2] ? (int64_t)h[2] : -1;   // (id 0: none)
        };
        const int64_t pack_id = head_id(dir / "spirv.zpack", spirv_pack::kPackMagic);
        const int64_t idx_id = head_id(dir / "spirv.zidx", spirv_pack::kIdxMagic);
        if (pack_id < 0 || idx_id < 0 || pack_id != idx_id) return RecordedStore::unknown;
        if (pack_id != rec.id) return RecordedStore::gone;   // (made again since: the cache's SPIR-V is not in it)
        return candidate.open_existing(rec.folder, rec.id) ? RecordedStore::opened : RecordedStore::unknown;
    } catch (const std::exception&) {
        return RecordedStore::unknown;
    }
}

struct RecordedProbe {
    RecordedStore status = RecordedStore::unknown;
    std::unique_ptr<spirv_pack::Store> opened;
    std::string path;
};

RecordedProbe probe_recorded(const StoreRecord& rec, const std::string& def) {
    RecordedProbe result;
    try {
        const std::string def_form = recorded_form(def);
        const std::string rec_form = recorded_form(rec.folder);
        std::error_code ec, ec2;
        const bool same_name =
            !def_form.empty() &&
            (def_form == rec.folder || def_form == rec_form ||
             ((same_recorded_name(def_form, rec.folder) || same_recorded_name(def_form, rec_form)) &&
              !std::filesystem::exists(std::filesystem::path(rec.folder), ec2) && !ec2));
        if (!def.empty() && (same_name || (std::filesystem::equivalent(std::filesystem::path(rec.folder),
                                                                      std::filesystem::path(def), ec) && !ec))) {
            result.status = RecordedStore::default_store;
        } else {
            auto candidate = std::make_unique<spirv_pack::Store>();
            result.status = open_recorded(rec, *candidate);
            if (result.status == RecordedStore::opened) {
                result.opened = std::move(candidate);
                result.path = rec_form;
            }
        }
    } catch (const std::exception&) {
    }
    return result;
}

// All filesystem operations on a path read from the cache run away from startup. A hard-mounted
// filesystem may never reply. The worker owns its result and cannot publish it after we time out.
RecordedProbe probe_recorded_with_deadline(const StoreRecord& rec, const std::string& def) {
    try {
#ifdef _WIN32
        HMODULE module = nullptr;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCSTR>(&probe_recorded), &module))
            return {};
#else
        // Keep the renderer's code mapped even if a host unloads it while the worker still waits.
        Dl_info info{};
        if (dladdr(reinterpret_cast<const void*>(&probe_recorded), &info) && info.dli_fname) {
            if (void* module = dlopen(info.dli_fname, RTLD_NOLOAD | RTLD_NODELETE | RTLD_LAZY))
                dlclose(module);
        }
#endif
        std::promise<RecordedProbe> result;
        auto ready = result.get_future();
        thread_stack::thread([rec, def, result = std::move(result)]() mutable {
            result.set_value(probe_recorded(rec, def));
        }).detach();
        if (ready.wait_for(std::chrono::milliseconds(750)) == std::future_status::ready) return ready.get();
    } catch (const std::exception&) {
    }
    return {};
}

void disk_init() {
    static std::once_flag once;
    std::call_once(once, [] {
        if (env_on("RX_VK_NO_PROGRAM_CACHE")) return;
        // (longshot) RX_VK_PROGRAM_CACHE_ZSTD=1: each record compressed with zstd, in a file of its own so that a build
        // without this switch never reads it. SPIR-V compresses about 7.7x at zstd's level 3.
        disk_zstd = env_on("RX_VK_PROGRAM_CACHE_ZSTD");
        std::string path = cache_path(disk_zstd ? "longshot_programs.zst.bin" : "longshot_programs.bin");   // (vk_paths.h)
        // (one Longshot at a time on a cache: a second one, started while the first wrote, took the record being written for one
        // cut short and cut the file there, under the first, whose list of records then named bytes written over since. A lock on
        // a file beside the cache, cache/longshot_programs.bin.lock, held until the process ends, when the system lets it go.
        // On Windows too: a named mutex there was the session's (Local\), so a Longshot of another user or session, or a
        // second spelling of one folder (a share, a junction), took the same cache under the first)
#ifdef _WIN32
        HANDLE held = INVALID_HANDLE_VALUE;
#else
        int held = -1;
#endif
        const auto take_lock = [&] {
#ifdef _WIN32
            // (no FILE_SHARE_DELETE: the lock's file can't be deleted or renamed away while held, which would let a second
            // Longshot make a new one and lock that. A lock file that can't be opened at all counts as free, as on Linux)
            held = CreateFileA((path + ".lock").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            OVERLAPPED ov{};
            const bool taken = held != INVALID_HANDLE_VALUE &&
                               !LockFileEx(held, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov);
            if (taken) CloseHandle(held);
#else
            held = open((path + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0644);
            const bool taken = held >= 0 && flock(held, LOCK_EX | LOCK_NB) != 0;
#endif
            if (taken) {
                logf("vk: program cache %s: another Longshot is using it: this one runs without it", path.c_str());
                return false;
            }
            return true;
        };
        if (!take_lock()) return;
        // Return the primary cache's lock before switching to a separate fallback.
        // (unlocked first: the system lets a closed handle's lock go when it gets to it, so a start right after could still
        // find it held)
        const auto let_lock_go = [&] {
#ifdef _WIN32
            if (held != INVALID_HANDLE_VALUE) {
                OVERLAPPED ov{};
                UnlockFileEx(held, 0, 1, 0, &ov);
                CloseHandle(held), held = INVALID_HANDLE_VALUE;
            }
#else
            if (held >= 0) flock(held, LOCK_UN), close(held), held = -1;
#endif
        };
        const uint64_t stamp = program_cache_stamp();
        const size_t head_size = disk_zstd ? kZstdHead : 16;   // (the zstd cache's head has the record's kind too)
        const uint32_t magic = disk_zstd ? kDiskMagicZstd : kDiskMagic;
        // (the shader store: one for every game folder of the player; none for the compressed cache. LONGSHOT_SHADER_STORE
        // names it (0: none). Without it: the store the cache's record names (longshot_shader_store_ref.txt), when the record is
        // of the store the cache's head names (or the head names none) and that store is there; else the player's default.
        // A recorded folder with no store in it now is not made again there)
        const char* named = std::getenv("LONGSHOT_SHADER_STORE");
        const bool store_named = named && *named;
        const StoreRecord rec = store_named || disk_zstd ? StoreRecord{} : store_record();
        const uint32_t wanted = cache_store_of(path, magic, stamp);
        // (taken only for a cache of this translator whose head names the record's store: a record of another store (one
        // whose write failed after the cache moved on) is taken as none; and with no such cache there is nothing to keep,
        // so the store is chosen as before the record existed: the default, with its copy of a prepared cache)
        const bool rec_ok = !rec.folder.empty() && wanted && rec.id == wanted;
        const std::string default_store = spirv_pack::default_dir();
        RecordedProbe probe;
        if (rec_ok) probe = probe_recorded_with_deadline(rec, default_store);
        const bool fallback = rec_ok && probe.status == RecordedStore::unknown;
        if (fallback) {
            logf("vk: program cache %s: the recorded shader store (%08x, %s) is out of reach; using a separate cache",
                 path.c_str(), rec.id, rec.folder.c_str());
            let_lock_go();
            path = cache_path("longshot_programs.fallback.bin");
            if (!take_lock()) return;
        }
        // Do the disk work during shader preparation, outside ordinary Play startup.
        constexpr uint64_t gib = 1ull << 30;
        if (probe.opened) {
            delete store;
            store = probe.opened.release();
            store_on = true;
        } else if (!disk_zstd) {
            store_on = env_on("LONGSHOT_PREPARE_ONLY") ? store->open(default_store, 8 * gib, 6 * gib)
                                                     : store->open(default_store);
        }
        const uint32_t store_id = store_on ? store->id() : 0;
        uint32_t file_store = 0;   // (the store the file's records name: 0 none)
        // (longshot_programs.idx: the records' heads, 20 bytes each, in the file's order. The records follow one another in the
        // file, so finding them was a read of each one's head, 22000 of them over the 4 GB: seconds at every start, each a read
        // somewhere else on the disk (and on a compressed file system a block of 128 KB unpacked for those 20 bytes). The index
        // is taken when its stamp is the cache's, its sizes fit in the file and the last record's head in the file is the one
        // it names; the records past it (written by a build without the index, or after a run that ended between the two
        // writes) are read as before. Anything else: all of them read as before, and the index written again)
        const std::string idx_path = fallback ? cache_path("longshot_programs.fallback.idx")
                                              : path.substr(0, path.size() - 4) + ".idx";
        // (a folder with no program cache of this translator: the store's copy, when a preparation left one. Under the store's
        // lock, as program_cache_publish writes it: the copy and its index both of one preparation, never one of another
        // Longshot's that replaced them between the two)
        // (only the opens under the lock: the copy, hundreds of MB, is made from the files opened there, outside it, so
        // another Longshot's start or publish does not wait for it; what it reads is still the pair that was there together)
        if (store_on && !cache_of_stamp(path, magic, stamp)) {
            FILE *seed = nullptr, *seed_idx = nullptr;
            store->with_lock([&] {
                if (!cache_of_stamp(seed_path(false, stamp), magic, stamp)) return;
                seed = open_shared(seed_path(false, stamp));
                if (seed) seed_idx = open_shared(seed_path(true, stamp));
            });
            if (seed) {
                _fseeki64(seed, 0, SEEK_END);
                const long long size = _ftelli64(seed);
                const std::string fresh = fresh_name(path), fresh_idx = fresh_name(idx_path);
                if (copy_out(seed, fresh) && put_in_place(fresh, path)) {
                    // (then read without one)
                    if (!seed_idx || !copy_out(seed_idx, fresh_idx) || !put_in_place(fresh_idx, idx_path)) remove(idx_path.c_str());
                    logf("vk: program cache %s: begun from the shader store's copy, %lld KB (what a preparation of this "
                         "translator made, in another game folder or before)", path.c_str(), size > 0 ? size >> 10 : 0);
                }
                fclose(seed);
            }
            if (seed_idx) fclose(seed_idx);
        }
        std::vector<std::pair<uint64_t, DiskRecord>> order;   // (every record, in the file's order: for the index)
        bool idx_whole = false;   // (the index named every record, and nothing more)
        int64_t good = 0, whole = 0;
        if (FILE* f = fopen(path.c_str(), "rb")) {
            _fseeki64(f, 0, SEEK_END);
            whole = _ftelli64(f);
            _fseeki64(f, 0, SEEK_SET);
            uint32_t head[2]{};
            uint64_t kept = 0;
            const bool read_head = whole >= 16 && fread(head, 4, 2, f) == 2 && fread(&kept, 8, 1, f) == 1 && head[0] == magic && kept == stamp;
            // Keep records whose store could not be opened; an explicit "=0" still selects the inline format.
            if (read_head && head[1] && !store_on && !disk_zstd && !default_store.empty() && !fallback) {
                fclose(f);
                logf("vk: program cache %s: the shader store it names (%08x) did not open: this run without the cache, kept for "
                     "the next", path.c_str(), head[1]);
                return;
            }
            // (records naming a store that is gone, or another: their SPIR-V is not there to read. The whole file starts over,
            // as for another stamp, rather than leave out each program it names)
            if (read_head && head[1] && head[1] != store_id)
                logf("vk: program cache %s: its programs are in another shader store (%08x, this one %08x): prepared again", path.c_str(),
                     head[1], store_id);
            if (read_head && (!head[1] || head[1] == store_id)) {
                good = 16;
                file_store = head[1];
                size_t idx_n = 0;
                bool idx_short = false;   // (it named records the file does not have whole)
                if (FILE* x = fopen(idx_path.c_str(), "rb")) {
                    std::vector<uint8_t> idx;
                    _fseeki64(x, 0, SEEK_END);
                    const int64_t n = _ftelli64(x);
                    _fseeki64(x, 0, SEEK_SET);
                    if (n >= 16) {
                        idx.resize((size_t)n);
                        if (fread(idx.data(), 1, idx.size(), x) != idx.size()) idx.clear();
                    }
                    fclose(x);
                    uint32_t ih[2]{};
                    uint64_t is = 0;
                    if (idx.size() >= 16) std::memcpy(ih, idx.data(), 8), std::memcpy(&is, idx.data() + 8, 8);
                    if (ih[0] == kIdxMagic && ih[1] == kIdxVersion && is == stamp) {
                        const size_t entries = (idx.size() - 16) / kIdxEntry;
                        int64_t at = 16;
                        for (size_t i = 0; i < entries; i++) {
                            const uint8_t* e = idx.data() + 16 + i * kIdxEntry;
                            uint64_t key, size;
                            uint32_t kind;
                            std::memcpy(&key, e, 8), std::memcpy(&size, e + 8, 8), std::memcpy(&kind, e + 16, 4);
                            if (size > (uint64_t)whole || at + (int64_t)head_size + (int64_t)size > whole) {
                                idx_short = true;
                                break;
                            }
                            order.push_back({key, {at + (int64_t)head_size, (size_t)size, kind}});
                            at += (int64_t)head_size + (int64_t)size;
                        }
                        // (the last one's head as the file has it: an index of another file, or of this one before it was cut
                        // or made again, is not taken)
                        bool same = !order.empty();
                        if (same) {
                            const auto& [key, d] = order.back();
                            uint64_t rec[2]{};
                            uint32_t kind = 0;
                            _fseeki64(f, d.at - (int64_t)head_size, SEEK_SET);
                            same = fread(rec, 8, 2, f) == 2 && fread(&kind, 4, 1, f) == 1 && rec[0] == key && rec[1] == d.size &&
                                   kind == d.kind;
                        }
                        if (same) {
                            idx_n = order.size();
                            good = at;
                            idx_whole = !idx_short && idx.size() == 16 + entries * kIdxEntry;
                        } else {
                            order.clear();
                        }
                    }
                }
                size_t scanned = 0;
                while (good + 20 <= whole) {
                    uint64_t rec[2];
                    uint32_t kind = 0;
                    _fseeki64(f, good, SEEK_SET);
                    if (fread(rec, 8, 2, f) != 2 || fread(&kind, 4, 1, f) != 1) break;
                    if (rec[1] > (uint64_t)(whole - (size_t)good - head_size)) break;   // (the run stopped while writing it; unsigned: no size wraps)
                    order.push_back({rec[0], {good + (int64_t)head_size, (size_t)rec[1], kind}});
                    good += (int64_t)head_size + (int64_t)rec[1];
                    scanned++;
                }
                if (scanned) idx_whole = false;
                for (const auto& [key, d] : order) disk_records[key].push_back(d);
                if (idx_n && !idx_whole)
                    logf("vk: program cache index: %zu records from it, %zu more read from the cache", idx_n, scanned);
            }
            fclose(f);
        }
        if (good) {
            if (good != whole) {   // (a record cut short: without it)
                if (FILE* f = fopen(path.c_str(), "r+b")) _chsize_s(_fileno(f), good), fclose(f);
            }
            // (a file of no store, which this run's records may now name: the head says so before the first of them)
            if (!file_store && store_id) {
                FILE* f = fopen(path.c_str(), "r+b");
                // (not written: this run keeps each record's SPIR-V in it)
                if (!f || _fseeki64(f, 4, SEEK_SET) || fwrite(&store_id, 4, 1, f) != 1 || fflush(f)) store_on = false;
                if (f) fclose(f);
            }
            disk_out = fopen(path.c_str(), "ab");
        } else {
            disk_out = fopen(path.c_str(), "wb");
            if (disk_out) {
                const uint32_t h[2] = {magic, store_id};
                fwrite(h, 4, 2, disk_out);
                fwrite(&stamp, 8, 1, disk_out);
                fflush(disk_out);
            }
            order.clear();
        }
        if (disk_out) {
            if (idx_whole) disk_idx = fopen(idx_path.c_str(), "ab");
            else idx_write(idx_path, stamp, order);
        }
        disk_in = disk_out ? fopen(path.c_str(), "rb") : nullptr;
        disk_path = path;
        disk_on = disk_out != nullptr && disk_in != nullptr;
        // (the store this cache's records name from now on, for a later start with no variable)
        if (disk_on && store_on && !fallback)
            write_store_record(store->id(), probe.path.empty() ? recorded_form(store->folder()) : probe.path);
        logf("vk: program cache %s: %zu program keys kept, %lld KB", path.c_str(), disk_records.size(), (long long)(good >> 10));
        if (probe.status == RecordedStore::opened || (probe.status == RecordedStore::default_store && store_on))
            logf("vk: shader store: the one the cache's longshot_shader_store_ref.txt names");
        if (store_on) logf("vk: shader store %s: %zu SPIR-V blobs, for every game folder", store->folder().c_str(), store->blob_count());
        else if (!disk_zstd) logf("vk: shader store: none (%s): each record keeps its SPIR-V", spirv_pack::default_dir().empty() ? "LONGSHOT_SHADER_STORE=0" : "not opened");
    });
}

void put_bytes(std::vector<uint8_t>& o, const void* d, size_t n) {
    o.insert(o.end(), (const uint8_t*)d, (const uint8_t*)d + n);
}
template <class T> void put(std::vector<uint8_t>& o, const T& v) { put_bytes(o, &v, sizeof v); }
template <class V> void put_list(std::vector<uint8_t>& o, const V& v) {
    put(o, (uint64_t)v.size());
    for (const auto& e : v) put(o, e);
}

/// (longshot) A program record's head, what comes before its stages: written and read only here, so that program_cache_read and
/// program_cache_each read the same fields. program_cache_each read only the first ones and took the mesh fallback's five words
/// for the stage count: no kept program reached the prediction (vk_predict.cpp, "predicted 0 pipelines")
void put_head(std::vector<uint8_t>& o, const Program& p) {
    put(o, (uint32_t)((p.compute ? 1 : 0) | (p.mesh ? 2 : 0) | (p.fallback ? 4 : 0) | (p.fallback_task ? 8 : 0)));
    put_list(o, p.answers);
    put_list(o, p.questions);
    put(o, p.workgroup);
    put(o, p.shared_memory);
    put(o, (uint32_t)p.fallback_topology);
    put(o, p.fallback_vertices_per_workgroup);
    put(o, p.fallback_record_words);
    put(o, p.fallback_payload_words);
    put(o, p.fallback_task_threads);
    if (program_cache_format() >= 6) put(o, p.presence_words);   // (format 6)
}
void get_head(Reader& r, Program& p) {
    const uint32_t kind = r.get<uint32_t>();
    p.compute = (kind & 1) != 0, p.mesh = (kind & 2) != 0, p.fallback = (kind & 4) != 0, p.fallback_task = (kind & 8) != 0;
    r.list(p.answers);
    r.list(p.questions);
    p.workgroup = r.get<std::array<uint32_t, 3>>();
    p.shared_memory = r.get<uint32_t>();
    p.fallback_topology = (VkPrimitiveTopology)r.get<uint32_t>();
    p.fallback_vertices_per_workgroup = r.get<uint32_t>();
    p.fallback_record_words = r.get<uint32_t>();
    p.fallback_payload_words = r.get<uint32_t>();
    p.fallback_task_threads = r.get<uint32_t>();
    if (program_cache_format() >= 6) p.presence_words = r.get<uint16_t>();
}

/// Shader::Info is plain data but for these members (the boost containers are heap vectors here, static_vector too);
/// they go on their own, the rest as it lies
void put_info(std::vector<uint8_t>& o, const Shader::Info& i) {
    put_bytes(o, &i, sizeof i);
    put_list(o, i.constant_buffer_descriptors);
    put_list(o, i.storage_buffers_descriptors);
    put_list(o, i.texture_buffer_descriptors);
    put_list(o, i.image_buffer_descriptors);
    put_list(o, i.texture_descriptors);
    put_list(o, i.image_descriptors);
    put(o, (uint64_t)i.legacy_stores_mapping.size());
    for (const auto& kv : i.legacy_stores_mapping) put(o, kv.first), put(o, kv.second);
    put(o, (uint64_t)i.handle_programs.size());
    for (const auto& h : i.handle_programs) put_list(o, h);
}
/// (longshot) every descriptor array within kMaxDescriptorCount: the counts come from longshot_programs.bin, and two of 2^31
/// wrapped the layout's sum to 0 (a push layout with billions of descriptors), and one made the binds loop that often
constexpr uint32_t kMaxDescriptorCount = 4096;
template <class Info> bool descriptor_counts_fit(const Info& i) {
    auto fit = [](const auto& list) {
        for (const auto& d : list)
            if (d.count > kMaxDescriptorCount) return false;
        return true;
    };
    return fit(i.constant_buffer_descriptors) && fit(i.storage_buffers_descriptors) && fit(i.texture_buffer_descriptors) &&
           fit(i.image_buffer_descriptors) && fit(i.texture_descriptors) && fit(i.image_descriptors);
}
void get_info(Reader& r, Shader::Info& i) {
    if (!r.has(sizeof i)) return;   // (left as constructed: the record is bad, and left out)
    alignas(Shader::Info) static thread_local uint8_t fresh[sizeof(Shader::Info)];
    std::memcpy(fresh, (const void*)&i, sizeof i);   // (those members as constructed, here)
    std::memcpy((void*)&i, r.p, sizeof i);
    r.p += sizeof i;
#define KEEP(m) std::memcpy((void*)&i.m, fresh + ((const uint8_t*)&i.m - (const uint8_t*)&i), sizeof i.m)
    KEEP(constant_buffer_descriptors);
    KEEP(storage_buffers_descriptors);
    KEEP(texture_buffer_descriptors);
    KEEP(image_buffer_descriptors);
    KEEP(texture_descriptors);
    KEEP(image_descriptors);
    KEEP(legacy_stores_mapping);
    KEEP(handle_programs);
#undef KEEP
    r.list(i.constant_buffer_descriptors);
    r.list(i.storage_buffers_descriptors);
    r.list(i.texture_buffer_descriptors);
    r.list(i.image_buffer_descriptors);
    r.list(i.texture_descriptors);
    r.list(i.image_descriptors);
    for (uint64_t n = r.count(2 * sizeof(Shader::IR::Attribute)); n && !r.bad; n--) {
        const auto k = r.get<Shader::IR::Attribute>();
        i.legacy_stores_mapping[k] = r.get<Shader::IR::Attribute>();
    }
    i.handle_programs.resize((size_t)r.count(sizeof(uint64_t)));   // (each at least its own count)
    for (auto& h : i.handle_programs) r.list(h);
    if (!descriptor_counts_fit(i)) r.bad = true;   // (left out, and translated again)
}

/// A stage's code at r: its words into spirv, from the record or from the store. *store_at: the words' place in the store
/// with kInStore, or 0 when they are in the record; *hash, given, their hash there. false: not read (a record not whole sets
/// r.bad; a store that has not the words leaves r as it is, the record whole but its program left out and translated again)
bool get_code(Reader& r, std::vector<uint32_t>& spirv, int64_t* store_at, spirv_pack::Hash* hash = nullptr) {
    *store_at = 0;
    if (!r.has(8)) return false;
    uint64_t n;
    std::memcpy(&n, r.p, 8);
    if (!(n & kStoreWords)) {
        r.list(spirv);
        return !r.bad;
    }
    r.p += 8;
    n &= ~kStoreWords;
    const int64_t at = r.get<int64_t>();
    spirv_pack::Hash h;
    h.a = r.get<uint64_t>(), h.b = r.get<uint64_t>();
    if (r.bad || !n || n >= spirv_pack::kMostWords || at <= 0) {
        r.bad = true;
        return false;
    }
    spirv.resize((size_t)n);
    if (!store->read(at, n, h, spirv.data())) {
        static std::atomic<int> logged{0};
        if (logged++ < 20) logf("vk: program cache: the shader store has no SPIR-V at %lld (%llu words)", (long long)at, (unsigned long long)n);
        spirv.clear();
        return false;
    }
    *store_at = at | kInStore;
    if (hash) *hash = h;
    return true;
}
/// code_at's words (a place in longshot_programs.bin, read with in, under mu when given; or one in the store, kInStore, with
/// st's hash of them) into spirv, sized already
bool read_code(FILE* in, std::mutex* mu, int64_t code_at, const Stage& st, std::vector<uint32_t>& spirv) {
    if (code_at & kInStore) return store->read(code_at & ~kInStore, spirv.size(), {st.code_hash_a, st.code_hash_b}, spirv.data());
    if (!in) return false;
    std::unique_lock<std::mutex> lk;
    if (mu) lk = std::unique_lock<std::mutex>(*mu);
    return _fseeki64(in, code_at, SEEK_SET) == 0 && fread(spirv.data(), 4, spirv.size(), in) == spirv.size();
}
/// The bytes of a stage's code the record itself holds: none when they are in the store
uint64_t program_cache_code_in_record(int64_t code_at, uint64_t words) { return (code_at & kInStore) ? 0 : words * 4; }
// (longshot, GiantCompile2: precompile_handoff.h heavy_compile) a module of more than 100,000 words (a giant compile's): its local
// memory's weight, the largest Private or Function array's access chains times its words, noted on the stage with its phis, so for
// every translated program and every one read from the cache, whatever RX_VK_LMEM_LOG. The precompile compiles a heavy one alone.
// macOS only: only the precompile under compiler_service (Metal's compiler service) reads it; elsewhere nothing is scanned
static void note_local_weight(const Program& p, size_t k, const std::vector<uint32_t>& spirv) {
#if defined(__APPLE__)
    if (k >= p.stages.size() || spirv.size() <= 100000) return;
    const private_memory::Sizes w = private_memory::scan(spirv.data(), spirv.size());
    p.stages[k].local_weight = private_memory::local_weight(w.largest_chains, w.largest);
#else
    (void)p, (void)k, (void)spirv;
#endif
}

// (longshot, MetalScratch: private_memory.h) RX_VK_LMEM_LOG=1: what stage k of p asks of memory a thread, noted on the stage for its
// pipelines' first binds and logged once for the module; noted with its phis, so for every translated program and every one read
// from the cache. Unset: nothing scanned
static void note_private_memory(const Program& p, size_t k, const std::vector<uint32_t>& spirv) {
    if (!private_memory::on() || k >= p.stages.size()) return;
    const private_memory::Sizes s = private_memory::scan(spirv.data(), spirv.size());
    const Stage& st = p.stages[k];
    st.private_bytes = (uint32_t)std::min<uint64_t>(s.per_thread(), UINT32_MAX);
    const uint32_t bits = (uint32_t)st.vk_stage;
    for (const std::string& line : private_memory::census().note(private_memory::kind_name(p.compute, p.fallback, bits), p.key, p.variant,
                                                                 k, private_memory::stage_name(bits), s, spirv.size(),
                                                                 private_memory::min_bytes()))
        logf("%s", line.c_str());
}

namespace {
/// A stage of a program translated in this run, where its SPIR-V is in the shader store (the cache keeps what it saves there)
struct SavedCode { int64_t at; uint64_t ha, hb, words; };
std::mutex saved_code_mu;
std::unordered_map<uint64_t, SavedCode> saved_code;   // (by key, variant and stage number)
uint64_t saved_key(uint64_t key, uint64_t variant, uint64_t stage) { return ((key * 0x9e3779b97f4a7c15ull ^ variant) * 0xff51afd7ed558ccdull) ^ (stage + 1); }
}   // namespace

// (longshot) The programs this run read from the cache or kept in it, each by a hash of its key, kind, answers, questions and
// stages' code: program_cache_save keeps none of them again. A preparation translates a state list record whose answers do not
// fit its program into a variant the cache has already (vk_shader.cpp seed_variant_made, which finds the one in memory only
// after the translation kept its own), and put the same ~300 in the file each time
namespace {
std::mutex kept_ids_mu;   // (alone: nothing is taken under it)
std::unordered_set<uint64_t> kept_ids;
uint64_t kept_id_mix(uint64_t h, uint64_t v) { return (h ^ v) * 0x9e3779b97f4a7c15ull ^ (h >> 29); }
uint64_t kept_id_head(const Program& p) {
    uint64_t h = kept_id_mix(p.key, (p.compute ? 1 : 0) | (p.mesh ? 2 : 0) | (p.fallback ? 4 : 0) | (p.fallback_task ? 8 : 0));
    h = kept_id_mix(h, p.answers.size());
    for (const Program::Answer& a : p.answers) h = kept_id_mix(h, (uint64_t)a.stage << 32 | (uint64_t)a.desc << 16 | (uint64_t)a.type << 1 | a.image);
    h = kept_id_mix(h, p.questions.size());
    for (const uint8_t q : p.questions) h = kept_id_mix(h, q);
    return h;
}
uint64_t kept_id_stage(uint64_t h, const Stage& st, const spirv_pack::Hash& code) {
    return kept_id_mix(kept_id_mix(kept_id_mix(h, (uint64_t)st.vk_stage), code.a), code.b);
}
/// Whether id is new to this run
bool kept_id_add(uint64_t id) {
    std::lock_guard lk(kept_ids_mu);
    return kept_ids.insert(id).second;
}
/// A stage's code hash at r, r past the code: the store's hash when its words are in the store, else the words' own (read
/// from the record, never made into a module)
bool code_hash_at(Reader& r, spirv_pack::Hash& h) {
    if (!r.has(8)) return false;
    uint64_t n;
    std::memcpy(&n, r.p, 8);
    if (n & kStoreWords) {
        r.p += 8;
        r.get<int64_t>();
        h.a = r.get<uint64_t>(), h.b = r.get<uint64_t>();
        return !r.bad;
    }
    std::vector<uint32_t> spirv;
    r.list(spirv);
    if (r.bad || spirv.empty()) return false;
    h = spirv_pack::hash_words(spirv.data(), spirv.size());
    return true;
}
/// (longshot) Whether a record, read as far as its stages (r there, by value), is a program of variants again: its key, kind,
/// answers and questions, and every stage's kind and code. Not by the record's bytes: a stage's Info is written as it lay in
/// memory, and no two writes of one program are alike. A variant is looked at only once it is ready (acquired first: a worker
/// may still be translating one), and the record's stages are read, past their c1 and Info, only when some variant matches
/// the rest. (Older preparations kept ~300 programs of the state list again each time: a start that loads every listed program
/// made each copy)
bool record_repeats(Reader r, uint64_t stages, const Program& p, const std::vector<std::unique_ptr<Program>>& variants) {
    static_assert(sizeof(Program::Answer) == 6, "the answers are compared whole: no padding");
    if (variants.empty() || r.bad || !stages || stages > 8) return false;
    std::vector<const Program*> same;
    for (const auto& q : variants) {
        if (!q->ready.load(std::memory_order_acquire) || q->failed) continue;   // (ready first: nothing a worker writes is read before)
        if (q->key != p.key || q->variant != p.variant || q->compute != p.compute || q->mesh != p.mesh || q->fallback != p.fallback ||
            q->fallback_task != p.fallback_task || q->stages.size() != stages || q->questions != p.questions ||
            q->answers.size() != p.answers.size() ||
            (!p.answers.empty() && std::memcmp(q->answers.data(), p.answers.data(), p.answers.size() * sizeof p.answers[0])))
            continue;
        same.push_back(q.get());
    }
    if (same.empty()) return false;
    // (each stage's kind and code hash: a later stage can differ where the key and the first stage do not, as a fragment stage
    // translated against the bound buffers)
    std::vector<std::pair<VkShaderStageFlagBits, spirv_pack::Hash>> code(stages);
    for (auto& [kind, h] : code) {
        r.get<int>();
        kind = r.get<VkShaderStageFlagBits>();
        if (r.bad || !code_hash_at(r, h)) return false;
        std::vector<uint8_t> c1;
        r.list(c1);
        Shader::Info info;
        get_info(r, info);
        if (r.bad) return false;
    }
    for (const Program* q : same) {
        bool all = true;
        for (size_t k = 0; all && k < code.size(); k++) {
            const Stage& st = q->stages[k];
            all = st.vk_stage == code[k].first && st.code_hash_a == code[k].second.a && st.code_hash_b == code[k].second.b;
        }
        if (all) return true;
    }
    return false;
}
std::atomic<int64_t> st_cache_repeats{0};   // (records passed over by record_repeats)
}   // namespace

void program_cache_save(const Program& p, const std::vector<std::vector<uint32_t>>& spirv) {
    // (each stage's phis, for fallback_compute_pipelines, and whether it reads a storage buffer's length, for layout_pushes: the
    // SPIR-V is not kept after this. Before the program is published, so before its layout is made)
    if (spirv.size() == p.stages.size())
        for (size_t k = 0; k < p.stages.size(); k++) {
            p.stages[k].phis = fallback_size::spirv_phis(spirv[k].data(), spirv[k].size());
            p.stages[k].calls = fallback_size::spirv_calls(spirv[k].data(), spirv[k].size());
            p.stages[k].lane_free = fallback_lanes::spirv_lane_free(spirv[k].data(), spirv[k].size());
            if (dev.policy.set_for_lengths) p.stages[k].array_length = spirv_lengths::array_length(spirv[k].data(), spirv[k].size());
            p.stages[k].words = (uint32_t)std::min<size_t>(spirv[k].size(), UINT32_MAX);
            note_private_memory(p, k, spirv[k]);   // (RX_VK_LMEM_LOG)
            note_local_weight(p, k, spirv[k]);
        }
    descriptor_arrays_note(p);   // (its indexed descriptor arrays counted: every translated program passes here, vk_programs.cpp)
    // (it asks itself whether ray tracing is on; and with it off it still keeps a program the motion capture lists,
    // #1449: translated in this run it is not in the file yet, and its capturing vertex stage is made from this SPIR-V)
    rt::scene_program_translated(p, spirv);
    disk_init();
    // (longshot) a segmented variant (Program::seg) is made for one draw's memory layout, with the plain variant's descriptors in
    // pieces: never kept, so the file holds plain variants only. Its phis above are still noted: the fallback's pipelines read them
    if (!disk_on || spirv.size() != p.stages.size() || p.seg.hash != 0) return;
    std::vector<uint8_t> o;
    o.reserve(256 << 10);
    put_head(o, p);
    put(o, (uint64_t)p.stages.size());
    uint64_t id = kept_id_head(p);
    for (size_t k = 0; k < p.stages.size(); k++) {
        const Stage& st = p.stages[k];
        put(o, st.nvn_stage);
        put(o, st.vk_stage);
        // (in the store, once for every game folder; where it can't be written, in the record as before)
        const spirv_pack::Hash h = !spirv[k].empty() ? spirv_pack::hash_words(spirv[k].data(), spirv[k].size()) : spirv_pack::Hash{};
        st.code_hash_a = h.a, st.code_hash_b = h.b;   // (a record of it read later in this run is passed over: record_repeats)
        const int64_t at = store_on && !spirv[k].empty() ? store->put(spirv[k].data(), spirv[k].size(), h) : -1;
        if (at > 0) {   // (where a stage of this run's translation can be read again: program_cache_stage_code)
            std::lock_guard sk(saved_code_mu);
            saved_code[saved_key(p.key, p.variant, (uint64_t)k)] = {at, h.a, h.b, (uint64_t)spirv[k].size()};
        }
        id = kept_id_stage(id, st, h);
        if (at > 0) put(o, (uint64_t)spirv[k].size() | kStoreWords), put(o, at), put(o, h.a), put(o, h.b);
        else put_list(o, spirv[k]);
        put_list(o, st.c1);
        put_info(o, st.info);
    }
    if (!kept_id_add(id)) return;   // (in the cache already: kept_ids)
    const uint32_t flags = *(const uint32_t*)o.data();
    std::vector<uint8_t> compressed;
    bool compressed_ok = false;
    if (disk_zstd && o.size() >= 256) {
        compressed.resize(ZSTD_compressBound(o.size()));
        const size_t n = ZSTD_compress(compressed.data(), compressed.size(), o.data(), o.size(), 3);
        if (!ZSTD_isError(n) && n + 8 < o.size()) {
            compressed.resize(n);
            compressed_ok = true;
        }
    }
    const uint64_t stored = compressed_ok ? 8 + (uint64_t)compressed.size() : (uint64_t)o.size();
    const uint32_t kind = flags | (compressed_ok ? kCompressedKind : 0);
    const size_t head_size = disk_zstd ? kZstdHead : 16;
    const uint64_t head[2] = {p.key, stored};
    std::lock_guard lk(disk_mu);
    if (disk_write_failed) return;
    const bool seek_ok = _fseeki64(disk_out, 0, SEEK_END) == 0;
    const int64_t at = _ftelli64(disk_out);
    bool ok = seek_ok && at >= 0 && fwrite(head, 8, 2, disk_out) == 2;
    if (ok && disk_zstd) ok = fwrite(&kind, 4, 1, disk_out) == 1;
    if (ok && compressed_ok) {
        const uint64_t usize = o.size();
        ok = fwrite(&usize, 8, 1, disk_out) == 1 && fwrite(compressed.data(), 1, compressed.size(), disk_out) == compressed.size();
    } else if (ok) {
        ok = fwrite(o.data(), 1, o.size(), disk_out) == o.size();
    }
    if (fflush(disk_out) != 0) ok = false;
    if (!ok) {
        disk_write_failed = true;
        logf("vk: program cache: record write failed; no more records will be saved this start");
        return;
    }
    if (disk_idx) {   // (after the record: an index ahead of the file would name a record it does not have)
        std::vector<uint8_t> e;
        idx_put(e, p.key, stored, kind);
        const bool idx_ok = fwrite(e.data(), 1, e.size(), disk_idx) == e.size();
        if (fflush(disk_idx) != 0 || !idx_ok) fclose(disk_idx), disk_idx = nullptr;
    }
    // (the precompile's: nothing holds them but the file, and the game starts on them at once)
    if (disk_listing) disk_records[p.key].push_back({at + (int64_t)head_size, (size_t)stored, kind});
}

bool program_cache_stage_code(const Program& prog, size_t stage, std::vector<uint32_t>& spirv) {
    if (stage >= prog.stages.size()) return false;
    const Stage& st = prog.stages[stage];
    if (st.code_words && st.code_at) {   // (a program read from the cache: its stage's place in the file or the store)
        spirv.resize((size_t)st.code_words);
        if (st.code_at & kInStore) return read_code(nullptr, nullptr, st.code_at, st, spirv);
        FILE* in = !disk_path.empty() ? fopen(disk_path.c_str(), "rb") : nullptr;
        const bool ok = in && _fseeki64(in, st.code_at, SEEK_SET) == 0 && fread(spirv.data(), 4, spirv.size(), in) == spirv.size();
        if (in) fclose(in);
        return ok;
    }
    SavedCode saved{};
    {
        std::lock_guard sk(saved_code_mu);
        const auto it = saved_code.find(saved_key(prog.key, prog.variant, (uint64_t)stage));
        if (it == saved_code.end()) return false;
        saved = it->second;
    }
    Stage where;   // (read_code takes the hash of the words from the stage)
    where.code_hash_a = saved.ha, where.code_hash_b = saved.hb;
    spirv.resize((size_t)saved.words);
    return read_code(nullptr, nullptr, saved.at | kInStore, where, spirv);
}

bool program_cache_payload(const uint8_t* stored, size_t stored_size, uint32_t kind, std::vector<uint8_t>& plain,
                           const uint8_t** payload, size_t* payload_size) {
    *payload = stored;
    *payload_size = stored_size;
    if (!(kind & kCompressedKind)) return true;
    if (stored_size < 8) return false;
    uint64_t usize;
    std::memcpy(&usize, stored, 8);
    if (usize < 4 || usize > (1ull << 31)) return false;
    plain.resize((size_t)usize);
    const size_t n = ZSTD_decompress(plain.data(), plain.size(), stored + 8, stored_size - 8);
    if (ZSTD_isError(n) || n != plain.size()) return false;
    *payload = plain.data();
    *payload_size = plain.size();
    return true;
}

/// The kept variants of key read from the file (in: a handle on it, used under mu when given) and made ready, to variants, each
/// once (record_repeats)
bool driver_faulted_program(uint64_t key);   // (vk_draw.cpp)
thread_local bool program_cache_module_missed = false;
void program_cache_read(FILE* in, std::mutex* mu, uint64_t key, const std::vector<DiskRecord>& recs,
                        std::vector<std::unique_ptr<Program>>& variants) {
    for (const DiskRecord& d : recs) {
        // (the census: the records each thread reads, and those read in play, vk_programs.h)
        struct Counted {
            const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
            ~Counted() {
                const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
                use_counters.loads++, use_counters.load_ns += ns;
                if (programs_in_play.load(std::memory_order_relaxed) && !use_counters.background) census.play_loads++, census.play_load_ns += ns;
            }
        } counted;
        const size_t head_size = disk_zstd ? kZstdHead : 16;
        std::vector<uint8_t> data(head_size + d.size);   // (with its head: the key, size and kind are checked against the file's)
        {
            std::unique_lock<std::mutex> lk;
            if (mu) lk = std::unique_lock<std::mutex>(*mu);
            _fseeki64(in, d.at - (int64_t)head_size, SEEK_SET);
            if (fread(data.data(), 1, data.size(), in) != data.size()) continue;
        }
        uint64_t head[2];
        std::memcpy(head, data.data(), 16);
        uint32_t kind = 0;
        if (disk_zstd) std::memcpy(&kind, data.data() + 16, 4);
        if (head[0] != key || head[1] != d.size || (disk_zstd && kind != d.kind)) {
            static std::atomic<int> logged{0};
            if (logged++ < 20)
                logf("vk: program cache: no record of program %016llx at %lld as the index said: translated again", (unsigned long long)key,
                     (long long)d.at);
            continue;
        }
        std::vector<uint8_t> plain;
        const uint8_t* payload = nullptr;
        size_t payload_size = 0;
        if (!program_cache_payload(data.data() + head_size, d.size, d.kind, plain, &payload, &payload_size)) {
            static std::atomic<int> logged{0};
            if (logged++ < 20)
                logf("vk: program cache: the compressed record of program %016llx at %lld did not unpack: translated again",
                     (unsigned long long)key, (long long)d.at);
            continue;
        }
        Reader r{payload, payload + payload_size};
        auto p = std::make_unique<Program>();
        p->key = key;
        get_head(r, *p);
        p->variant = answers_hash(*p);
        const uint64_t n = r.count(1);
        if (record_repeats(r, n, *p, variants)) {
            if (!st_cache_repeats++)
                logf("vk: program cache: program %016llx is kept more than once: made once, as every other such one (an older "
                     "build's preparations kept ~300 again each time)", (unsigned long long)key);
            continue;
        }
        bool ok = !r.bad && n <= 8;   // (a program has at most a few stages)
        uint64_t id = kept_id_head(*p);
        // (longshot, #1449: a program the mesh capture lists keeps its stages' SPIR-V for its patched copy: a compressed
        // record without the shader store keeps no place to read them again, program_cache_stage_code)
        const bool keep_code = temporal_meshcap_program(key);
        std::vector<std::vector<uint32_t>> kept_code;
        for (uint64_t k = 0; ok && k < n; k++) {
            p->stages.emplace_back();
            Stage& st = p->stages.back();
            st.nvn_stage = r.get<int>();
            st.vk_stage = r.get<VkShaderStageFlagBits>();
            const uint8_t* const code_p = r.p;
            std::vector<uint32_t> spirv;
            int64_t store_at = 0;
            spirv_pack::Hash hash;
            const bool code_ok = get_code(r, spirv, &store_at, &hash);
            if (code_ok && !store_at && !spirv.empty()) hash = spirv_pack::hash_words(spirv.data(), spirv.size());
            st.code_hash_a = hash.a, st.code_hash_b = hash.b;   // (the store's check of the words it reads, and record_repeats')
            id = kept_id_stage(id, st, hash);
            if (code_ok && !spirv.empty() && (store_at || !(d.kind & kCompressedKind))) {
                st.code_at = store_at ? store_at : d.at + (int64_t)(code_p + 8 - payload);
                st.code_words = spirv.size();
                st.record_at = d.at, st.record_size = d.size;
            }
            r.list(st.c1);
            get_info(r, st.info);
            if (r.bad || !code_ok || spirv.empty()) {
                ok = false;
                break;
            }
            if (keep_code) kept_code.push_back(spirv);
            st.module = make_module(spirv, key, nullptr);
            // (not made, memory short: the preparation's warm leaves no marker; not one that faulted the driver, never made)
            if (!st.module && !driver_faulted_program(key)) program_cache_module_missed = true;
            st.phis = fallback_size::spirv_phis(spirv.data(), spirv.size());
            st.calls = fallback_size::spirv_calls(spirv.data(), spirv.size());
            st.lane_free = fallback_lanes::spirv_lane_free(spirv.data(), spirv.size());
            if (dev.policy.set_for_lengths) st.array_length = spirv_lengths::array_length(spirv.data(), spirv.size());
            st.words = (uint32_t)std::min<size_t>(spirv.size(), UINT32_MAX);
            note_private_memory(*p, (size_t)k, spirv);   // (RX_VK_LMEM_LOG)
            note_local_weight(*p, (size_t)k, spirv);
            ok = ok && st.module;
        }
        ok = ok && answers_fit(*p, p->answers);   // (longshot: an answer past the stages or their slots: not this record)
        if (!ok) {
            static std::atomic<int> logged{0};
            // Program owns the stage containers, but their Vulkan handles are not RAII-managed.
            for (Stage& st : p->stages) {
                if (st.module) {
                    vkDestroyShaderModule(dev.device, st.module, nullptr);
                    st.module = VK_NULL_HANDLE;
                }
            }
            if (r.bad && logged++ < 20)
                logf("vk: program cache: the record of program %016llx at %lld (%zu bytes) is not whole: left out, translated again",
                     (unsigned long long)key, (long long)d.at, d.size);
            continue;
        }
        descriptor_arrays_note(*p);   // (and every program read: vk_programs.cpp)
        if (keep_code && kept_code.size() == p->stages.size()) temporal_meshcap_translated(key, p->variant, kept_code);
        program_note_loaded(*p);
        kept_id_add(id);
        p->ready.store(true, std::memory_order_release);
        variants.push_back(std::move(p));
        st_cache_hits++;
    }
}

// ---- (longshot) A compute program's kept variants, read at its first dispatch without their code. A key has up to 64 kept
// variants (the texture answers the prepare tried), and the dispatch runs one: which one is decided from each variant's answers
// and its stage's descriptors (vk_shader.cpp still_valid), not from its SPIR-V. Reading every variant whole and making a module
// of each was half of what a first dispatch cost on the thread replaying (RTX 3090, a tour with no compute program kept ready:
// 148 first dispatches read 865 variants, 111 MB, 541 ms of their 1,048 ms; a 64-variant program 48 to 72 ms). Now each
// variant's head and descriptors are read by position around its SPIR-V, the program is given to the pick as it is, and the
// one the dispatch takes gets its code read and its module made (program_cache_complete). RX_VK_LOAD_ALL_VARIANTS=1: every
// variant whole, as before ----
// (where the code of a program read without it is: kept in the program itself, Program::code_at and code_words, not in a table
// by the program's address, which a program let go and another made at the same address would find a stale entry in)
namespace {
std::mutex light_mu;
}   // namespace
/// A kept record's program without its code. nullptr: not a record to read this way (more than one stage, a head longer than
/// kFront or a tail longer than kTailMost, one that does not read): it is read whole, as before
std::unique_ptr<Program> program_cache_read_light(FILE* in, std::mutex* mu, uint64_t key, const DiskRecord& d) {
    // (the compressed cache, RX_VK_PROGRAM_CACHE_ZSTD: a record is one zstd frame behind a 20-byte head, and nothing in it has
    // a place of its own in the file. Not a record to read this way: the caller reads it whole, program_cache_read unpacks it)
    if (disk_zstd) return nullptr;
    constexpr size_t kFront = 4096, kTailMost = 8u << 20;
    struct Counted {   // (the census, as program_cache_read counts)
        const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        ~Counted() {
            const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
            use_counters.loads++, use_counters.load_ns += ns;
            if (programs_in_play.load(std::memory_order_relaxed) && !use_counters.background) census.play_loads++, census.play_load_ns += ns;
        }
    } counted;
    std::vector<uint8_t> front(16 + std::min(d.size, kFront));
    {
        std::unique_lock<std::mutex> lk;
        if (mu) lk = std::unique_lock<std::mutex>(*mu);
        _fseeki64(in, d.at - 16, SEEK_SET);
        if (fread(front.data(), 1, front.size(), in) != front.size()) return nullptr;
    }
    uint64_t head[2];
    std::memcpy(head, front.data(), 16);
    if (head[0] != key || head[1] != d.size) return nullptr;
    Reader r{front.data() + 16, front.data() + front.size()};
    auto p = std::make_unique<Program>();
    p->key = key;
    get_head(r, *p);
    p->variant = answers_hash(*p);
    if (r.get<uint64_t>() != 1 || r.bad || !p->compute) return nullptr;   // (one stage: a compute program's)
    p->stages.emplace_back();
    Stage& st = p->stages.back();
    st.nvn_stage = r.get<int>();
    st.vk_stage = r.get<VkShaderStageFlagBits>();
    uint64_t words = r.get<uint64_t>();
    // (its SPIR-V in the store: the record has only its place and hash, and the tail follows them)
    const bool in_store = (words & kStoreWords) != 0;
    words &= ~kStoreWords;
    const int64_t store_at = in_store ? r.get<int64_t>() : 0;
    if (in_store) st.code_hash_a = r.get<uint64_t>(), st.code_hash_b = r.get<uint64_t>();
    if (r.bad || (in_store && (store_at <= 0 || words >= spirv_pack::kMostWords))) return nullptr;
    const size_t code_at = (size_t)(r.p - (front.data() + 16));
    if (!words || (!in_store && words > (d.size - code_at) / 4)) return nullptr;
    const size_t tail_at = in_store ? code_at : code_at + (size_t)words * 4;
    if (d.size - tail_at > kTailMost) return nullptr;
    std::vector<uint8_t> tail(d.size - tail_at);
    if (!tail.empty()) {
        std::unique_lock<std::mutex> lk;
        if (mu) lk = std::unique_lock<std::mutex>(*mu);
        _fseeki64(in, d.at + (int64_t)tail_at, SEEK_SET);
        if (fread(tail.data(), 1, tail.size(), in) != tail.size()) return nullptr;
    }
    Reader t{tail.data(), tail.data() + tail.size()};
    t.list(st.c1);
    get_info(t, st.info);
    if (t.bad || !answers_fit(*p, p->answers)) return nullptr;
    p->code_at = in_store ? (store_at | kInStore) : d.at + (int64_t)code_at, p->code_words = words;
    descriptor_arrays_note(*p);
    program_note_loaded(*p);
    p->ready.store(true, std::memory_order_release);
    return p;
}
namespace {
/// (in: a handle on the cache's file, used under mu when given) the code read and the module made. busy: Intel's compiler
/// gate only tried (make_module); while another thread holds it, *busy is set, false comes back and the program is as it was
bool complete_from(Program& p, FILE* in, std::mutex* mu, bool* busy = nullptr) {
    if (!p.code_words) return !p.failed;
    const int64_t code_at = p.code_at;
    const uint64_t words = p.code_words;
    std::vector<uint32_t> spirv((size_t)words);
    p.code_words = 0;
    Stage& st = p.stages[0];
    const bool ok = read_code(in, mu, code_at, st, spirv);   // (from the file, or the shader store)
    if (ok) st.module = make_module(spirv, p.key, busy);
    if (ok && !st.module && busy && *busy) {   // (not made yet, not failed: a worker completes it, behind the gate)
        p.code_at = code_at, p.code_words = words;
        return false;
    }
    if (!ok || !st.module) {
        static std::atomic<int> logged{0};
        if (logged++ < 20)
            logf("vk: program cache: the code of compute program %016llx at %lld did not read or made no module: left out",
                 (unsigned long long)p.key, (long long)code_at);
        p.failed = true;
        return false;
    }
    st.phis = fallback_size::spirv_phis(spirv.data(), spirv.size());
    st.calls = fallback_size::spirv_calls(spirv.data(), spirv.size());
    st.lane_free = fallback_lanes::spirv_lane_free(spirv.data(), spirv.size());
    if (dev.policy.set_for_lengths)   // (a light program's layout may be made already; MoltenVK's set_for_lengths alone reads it)
        st.array_length = spirv_lengths::array_length(spirv.data(), spirv.size());
    st.words = (uint32_t)std::min<size_t>(spirv.size(), UINT32_MAX);
    note_private_memory(p, 0, spirv);   // (RX_VK_LMEM_LOG)
    note_local_weight(p, 0, spirv);
    module_id_learned(p.key, p.variant, st.module);   // (the next run's load makes its pipeline without this read: vk_programs.h)
    return true;
}
}   // namespace
bool program_cache_complete(Program& p) {
    std::lock_guard lk(light_mu);
    return complete_from(p, disk_in, &disk_mu);
}
/// (the dispatch's, on the replay thread) program_cache_complete with Intel's compiler gate only tried: while a worker holds
/// it, *busy is set, false comes back and the program is left as it was, for a worker to complete (vk_draw.cpp dispatch)
bool program_cache_complete_ask(Program& p, bool* busy) {
    *busy = false;
    std::lock_guard lk(light_mu);
    return complete_from(p, disk_in, &disk_mu, busy);
}
/// (the load at a program's create call, vk_programs.cpp) the same for a program no other thread has yet, with the worker's
/// own handle on the file: neither light_mu nor disk_mu is held through its read, which a dispatch on the replay's thread
/// would wait behind
bool program_cache_complete_unshared(Program& p, FILE* in) {
    return complete_from(p, in, nullptr);
}

/// (shader_mu held) the kept variants of key go to its list, ready, once
void program_cache_load(uint64_t key, std::vector<std::unique_ptr<Program>>& variants, bool keep) {
    disk_init();
    if (!disk_on) return;
    // (a load the game's create call queued for this key (vk_programs.cpp) is run or waited for here, and what it read is in the
    // list before the rest is looked for: its records are not read twice, and its program is not translated a second time)
    if (!keep) programs_load_wait(key);
    std::vector<DiskRecord> recs;
    {
        std::lock_guard lk(disk_mu);
        auto it = disk_records.find(key);
        if (keep) {   // (borrowed: still on disk for play)
            // (and the records read in already: a program the state list loaded for its notes still has variants no note names,
            // which the prediction lists (program_cache_each walks disk_taken) and borrows. Their pipelines were never built: of
            // 67,106 predicted, 65,449 made, and nothing said why)
            if (it != disk_records.end()) recs = it->second;
            if (const auto t = disk_taken.find(key); t != disk_taken.end()) recs.insert(recs.end(), t->second.begin(), t->second.end());
            if (recs.empty()) return;
        } else {
            if (it == disk_records.end()) return;
            recs = std::move(it->second);
            disk_records.erase(it);
            disk_taken[key].insert(disk_taken[key].end(), recs.begin(), recs.end());
        }
    }
    PROF_EXACT();   // (from disk: a mesh program's too)
    static const bool whole = env_on("RX_VK_LOAD_ALL_VARIANTS");
    if (keep || whole || recs.empty() || !(recs[0].kind & 1)) {
        program_cache_read(disk_in, &disk_mu, key, recs, variants);
        return;
    }
    // (a compute program at its first pick: each variant without its code, in the file's order as before; one that does not
    // read that way, whole)
#ifndef _WIN32
    // (two small reads a variant, anywhere in a file of gigabytes that is seldom in memory: all asked of the disk first, so
    // that it serves them together and not one after the other. A record's head is its first bytes, its descriptors its last)
    if (disk_in)
        for (const DiskRecord& d : recs) {
#if defined(__APPLE__)
            // Best-effort range reads, not a change to the file's read-ahead policy.
            struct radvisory front{d.at - 16, 4096};
            (void)fcntl(fileno(disk_in), F_RDADVISE, &front);
            if (d.size > 8192) {
                struct radvisory tail{d.at + (int64_t)d.size - 8192, 8192};
                (void)fcntl(fileno(disk_in), F_RDADVISE, &tail);
            }
#else
            posix_fadvise(fileno(disk_in), d.at - 16, 4096, POSIX_FADV_WILLNEED);
            if (d.size > 8192) posix_fadvise(fileno(disk_in), d.at + (int64_t)d.size - 8192, 8192, POSIX_FADV_WILLNEED);
#endif
        }
#endif
    for (const DiskRecord& d : recs) {
        if (std::unique_ptr<Program> p = program_cache_read_light(disk_in, &disk_mu, key, d)) {
            variants.push_back(std::move(p));
            st_cache_hits++;
        } else {
            program_cache_read(disk_in, &disk_mu, key, {d}, variants);
        }
    }
}

// ---- (longshot) The records by position, for the load when the game makes a program (vk_programs.cpp) ----
bool program_cache_has(uint64_t key) {
    disk_init();
    if (!disk_on) return false;
    std::lock_guard lk(disk_mu);
    const auto it = disk_records.find(key);
    return it != disk_records.end() && !it->second.empty();
}
std::vector<DiskRecord> program_cache_records(uint64_t key) {
    disk_init();
    if (!disk_on) return {};
    std::lock_guard lk(disk_mu);
    const auto it = disk_records.find(key);
    return it == disk_records.end() ? std::vector<DiskRecord>{} : it->second;
}
bool program_cache_variant(FILE* in, uint64_t key, const DiskRecord& d, uint64_t* variant) {
    if (disk_zstd) return false;   // (a compressed record's head is not read by its place: the caller takes the record whole)
    // (a record's head: its key and size, the kind word, then the answers, which are what its variant is the hash of)
    constexpr size_t kFront = 1024;
    std::vector<uint8_t> front(16 + std::min(d.size, kFront));
    if (!in || _fseeki64(in, d.at - 16, SEEK_SET) || fread(front.data(), 1, front.size(), in) != front.size()) return false;
    uint64_t head[2];
    std::memcpy(head, front.data(), 16);
    if (head[0] != key || head[1] != d.size) return false;
    Reader r{front.data() + 16, front.data() + front.size()};
    Program p;
    r.get<uint32_t>();
    r.list(p.answers);
    if (r.bad) return false;   // (more answers than the front holds: the caller reads the record whole)
    *variant = answers_hash(p);
    return true;
}
std::vector<DiskRecord> program_cache_take(uint64_t key, const std::vector<DiskRecord>& want) {
    std::vector<DiskRecord> taken;
    std::lock_guard lk(disk_mu);
    const auto it = disk_records.find(key);
    if (it == disk_records.end()) return taken;
    auto& have = it->second;
    for (const DiskRecord& w : want) {
        const auto at = std::find_if(have.begin(), have.end(), [&](const DiskRecord& d) { return d.at == w.at; });
        if (at == have.end()) continue;
        taken.push_back(*at);
        have.erase(at);
    }
    auto& gone = disk_taken[key];
    gone.insert(gone.end(), taken.begin(), taken.end());
    if (have.empty()) disk_records.erase(it);
    return taken;
}
std::unordered_set<uint64_t> program_cache_kept_keys() {
    disk_init();
    std::unordered_set<uint64_t> keys;
    if (!disk_on) return keys;
    std::lock_guard lk(disk_mu);
    for (const auto& kv : disk_records)
        if (!kv.second.empty()) keys.insert(kv.first);
    return keys;
}
std::vector<uint64_t> program_cache_compute_keys() {
    disk_init();
    std::vector<uint64_t> keys;
    if (!disk_on) return keys;
    std::lock_guard lk(disk_mu);
    for (const auto& kv : disk_records)
        if (!kv.second.empty() && (kv.second[0].kind & 1)) keys.push_back(kv.first);
    return keys;
}
// A graphics note can have taken some variants already. Borrowing one key reads both lists.
void program_cache_add_fallback_keys(std::vector<uint64_t>& keys) {
    disk_init();
    if (!disk_on) return;
    std::lock_guard lk(disk_mu);
    std::unordered_set<uint64_t> seen;
    for (const auto* list : {&disk_records, &disk_taken})
        for (const auto& [key, variants] : *list)
            if (!variants.empty() && (variants.front().kind & 4) && seen.insert(key).second) keys.push_back(key);
}
size_t program_cache_fallback_steps() {
    disk_init();
    // (the records program_cache_load_some(..., fallbacks) would take now, then what is in memory: start_steps::create_steps)
    std::unordered_map<uint64_t, std::vector<DiskRecord>> taken;
    if (disk_on) {
        std::lock_guard lk(disk_mu);
        for (const auto& kv : disk_records)
            if (!kv.second.empty() && (kv.second[0].kind & 4)) taken.emplace(kv.first, kv.second);
    }
    std::lock_guard lk(shader_mu);
    return start_steps::create_steps(taken, programs);
}
void program_cache_publish() {
    disk_init();
    if (!disk_on || !store_on || disk_zstd) return;
    std::lock_guard lk(disk_mu);
    fflush(disk_out);
    if (disk_idx) fflush(disk_idx);
    const uint64_t stamp = program_cache_stamp();
    const std::string idx_path = disk_path.substr(0, disk_path.size() - 4) + ".idx";
    // (copied beside their places outside the store's lock (this folder's files are this Longshot's alone: their lock); under
    // it only the two renames, so disk_init opens the copy and its index as one pair, and the prune)
    const std::string fresh = fresh_name(seed_path(false, stamp)), fresh_idx = fresh_name(seed_path(true, stamp));
    bool ok = false;
    FILE *cache = open_shared(disk_path), *index = open_shared(idx_path);
    const bool copied = cache && index && copy_out(cache, fresh) && copy_out(index, fresh_idx);
    if (cache) fclose(cache);
    if (index) fclose(index);
    int pruned = 0;   // (the copies of translators before the last two: removed, as each is hundreds of MB)
    store->with_lock([&] {
        ok = copied && put_in_place(fresh, seed_path(false, stamp)) && put_in_place(fresh_idx, seed_path(true, stamp));
        pruned = spirv_pack::prune_program_copies(store->folder(), stamp, 2);
    });
    if (!ok) remove(fresh.c_str()), remove(fresh_idx.c_str());
    logf("vk: program cache: %s the shader store, for the next game folder (%s)%s", ok ? "copied into" : "not copied into",
         seed_path(false, stamp).c_str(), pruned ? "; older translators' copies removed" : "");
}
std::string program_cache_path() {
    disk_init();
    return disk_on ? disk_path : std::string();
}

/// (the precompile, before the game: vk_draw.cpp) the kept compute programs and those named, ready, each given to fn. The rest of the
/// game's programs stay on disk until a draw asks for one
size_t program_cache_load_some(const std::unordered_set<uint64_t>& wanted, const std::function<void(Program&)>& fn, bool computes,
                               bool fallbacks, const std::function<bool()>& stop) {
    disk_init();
    // (read and made on several threads, each with a handle of its own on the file: one after the other, the few hundred records
    // (about 200 MB) were a second or more of the start before the first pipeline was built, a CPU or the disk at a time)
    std::vector<std::pair<uint64_t, std::vector<DiskRecord>>> work;
    if (disk_on) {
        std::lock_guard lk(disk_mu);
        for (auto it = disk_records.begin(); it != disk_records.end();) {
            // (fallbacks: and every program translated for the mesh fallback (kind 4), not only those play has drawn, whatever the
            // compute list says: their compute pipelines, made in play, took AMD up to 12 s each on first sight, the foliage and the
            // door white until then. Only a GPU without mesh shaders has such programs)
            if (wanted.count(it->first) ||
                (!it->second.empty() && ((computes && (it->second[0].kind & 1)) || (fallbacks && (it->second[0].kind & 4))))) {
                work.push_back({it->first, std::move(it->second)});
                auto& taken = disk_taken[it->first];
                taken.insert(taken.end(), work.back().second.begin(), work.back().second.end());
                it = disk_records.erase(it);
            } else {
                ++it;
            }
        }
    }
    std::vector<std::vector<std::unique_ptr<Program>>> made(work.size());
    const int64_t repeats = st_cache_repeats.load();
    std::atomic<size_t> next{0};
    // (stop: a start the marker took whose loads outgrew the RAM's room, vk_draw.cpp precompile_run. Asked before each record,
    // so that a large cache is not read whole first: the review of #3370)
    std::atomic<bool> stopped{false};
    std::vector<char> read(work.size(), 0);
    const auto worker = [&] {
        FILE* in = fopen(disk_path.c_str(), "rb");
        for (;;) {
            if (stop && (stopped.load(std::memory_order_relaxed) || stop())) {
                stopped.store(true, std::memory_order_relaxed);
                break;
            }
            const size_t i = next++;
            if (i >= work.size()) break;
            read[i] = 1;
            if (in) program_cache_read(in, nullptr, work[i].first, work[i].second, made[i]);
            else program_cache_read(disk_in, &disk_mu, work[i].first, work[i].second, made[i]);
        }
        if (in) fclose(in);
    };
    {
        const unsigned cpus = usable_cpus();
        std::vector<thread_stack::thread> threads;
        for (unsigned i = 1; i < std::min({cpus, 16u, (unsigned)work.size()}); i++) threads.emplace_back(worker);
        worker();
        for (thread_stack::thread& t : threads) t.join();
    }
    if (const int64_t again = st_cache_repeats.load() - repeats)
        logf("vk: programs: %lld records of programs the cache holds more than once passed over", (long long)again);
    // (the records not read when stop said so: back in the list as they were, read when a draw first asks for them)
    if (stopped.load(std::memory_order_relaxed)) {
        size_t left = 0;
        {
            std::lock_guard lk(disk_mu);
            for (size_t i = 0; i < work.size(); i++) {
                if (read[i]) continue;
                auto taken = disk_taken.find(work[i].first);
                if (taken != disk_taken.end()) {
                    taken->second.resize(taken->second.size() - std::min(taken->second.size(), work[i].second.size()));
                    if (taken->second.empty()) disk_taken.erase(taken);
                }
                disk_records[work[i].first] = std::move(work[i].second);
                left++;
            }
        }
        logf("vk: programs: %zu of %zu programs left on disk: read when first drawn (the loads before the title outgrew the RAM's "
             "room)", left, work.size());
    }
    std::lock_guard lk(shader_mu);
    size_t n = 0;
    for (size_t i = 0; i < work.size(); i++) {
        auto& variants = programs[work[i].first];
        for (auto& p : made[i]) variants.push_back(std::move(p));
        for (auto& p : variants) n++, fn(*p);
    }
    // (and the mesh fallback programs in memory already, whose records an earlier read took: the state lists' programs in the
    // start that prepared the shaders. They had no compute pipelines until their first draw, which was left out: fallback_loaded.h)
    if (fallbacks) {
        std::unordered_set<uint64_t> given;
        for (const auto& w : work) given.insert(w.first);
        const size_t loaded = fallback_loaded::each(programs, given, fn);
        if (loaded) logf("vk: %zu mesh fallback programs read in earlier in this start are made ready with the rest", loaded);
        n += loaded;
    }
    return n;
}

/// (longshot) As program_cache_borrow, every variant of key given to fn at once (alive until fn returns): the preparation's compute
/// warm hands them to several threads (vk_draw.cpp prepare_run)
void program_cache_borrow_all(uint64_t key, const std::function<void(std::vector<std::unique_ptr<Program>>&)>& fn) {
    std::vector<std::unique_ptr<Program>> variants;
    program_cache_load(key, variants, true);
    fn(variants);
    for (auto& p : variants) {
        for (Stage& st : p->stages)
            if (st.module) vkDestroyShaderModule(dev.device, st.module, nullptr);
        if (p->layout) vkDestroyPipelineLayout(dev.device, p->layout, nullptr);
        if (p->set_layout) vkDestroyDescriptorSetLayout(dev.device, p->set_layout, nullptr);
    }
}
/// (longshot) Program key's kept variants made for fn, then let go (modules and layouts): the records stay for play
void program_cache_borrow(uint64_t key, const std::function<void(Program&)>& fn) {
    std::vector<std::unique_ptr<Program>> variants;
    program_cache_load(key, variants, true);
    for (auto& p : variants) {
        fn(*p);
        for (Stage& st : p->stages)
            if (st.module) vkDestroyShaderModule(dev.device, st.module, nullptr);
        if (p->layout) vkDestroyPipelineLayout(dev.device, p->layout, nullptr);
        if (p->set_layout) vkDestroyDescriptorSetLayout(dev.device, p->set_layout, nullptr);
    }
}

// (longshot) Which programs' graphics modules program_cache_drop_modules let go, and which of those did not make again: kept
// here and not in Program, by key and variant, with the program let go beside them: one borrowed for the prepare
// (program_cache_borrow) has the same key and variant as the one in play, and its own modules. The programs in play live
// for the session, so an entry does not outlive its program. mu is taken last (after shader_mu and light_mu), and nothing
// is taken under it
namespace module_remake {
struct KeyVariant {
    uint64_t key = 0, variant = 0;
    bool operator==(const KeyVariant& o) const { return key == o.key && variant == o.variant; }
};
struct KeyVariantHash {
    size_t operator()(const KeyVariant& k) const { return (size_t)(k.key ^ (k.variant * 0x9E3779B97F4A7C15ull)); }
};
struct Dropped {
    const Program* program = nullptr;   // (the program whose graphics modules were let go)
    bool failed = false;                // (they did not read or make again: its new pipeline states are left out, not its built ones)
};
std::mutex mu;
std::unordered_set<KeyVariant, KeyVariantHash> built;   // (precompile_run built their noted graphics pipelines)
std::unordered_map<KeyVariant, Dropped, KeyVariantHash> dropped;
std::atomic<bool> any{false};   // (set by program_cache_drop_modules or _drop_loaded: until then nothing here is looked up)
std::atomic<int64_t> remade{0};   // (programs whose modules program_cache_complete_graphics made again)
}   // namespace module_remake

void program_cache_note_built(const Program& p) {
    const module_remake::KeyVariant kv{p.key, p.variant};
    std::lock_guard rk(module_remake::mu);
    module_remake::built.insert(kv);
}

bool program_modules_dropped(const Program& p) {
    if (!module_remake::any.load(std::memory_order_acquire)) return false;
    const module_remake::KeyVariant kv{p.key, p.variant};
    std::lock_guard rk(module_remake::mu);
    const auto it = module_remake::dropped.find(kv);
    return it != module_remake::dropped.end() && it->second.program == &p;
}

bool program_cache_complete_graphics(const Program& prog) {
    if (prog.failed) return false;
    if (!module_remake::any.load(std::memory_order_acquire)) return true;
    const module_remake::KeyVariant kv{prog.key, prog.variant};
    {
        std::lock_guard rk(module_remake::mu);
        const auto it = module_remake::dropped.find(kv);
        if (it == module_remake::dropped.end() || it->second.program != &prog) return true;
        if (it->second.failed) return false;
    }
    const auto skipped = [&](const Stage& st) {   // (a fallback program's compute stages: not in its graphics pipeline)
        return prog.fallback && (st.vk_stage & (VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT));
    };
    const size_t head_size = disk_zstd ? kZstdHead : 16;
    // (read with the worker's own handle on the file, and the modules made before taking light_mu: neither light_mu nor disk_mu is
    // held across the disk reads or vkCreateShaderModule, so a dispatch or pick on the replay thread never waits behind them)
    FILE* own_in = !disk_path.empty() ? fopen(disk_path.c_str(), "rb") : nullptr;
    auto read_at = [&](int64_t pos, void* dst, size_t bytes) -> bool {
        if (own_in) return _fseeki64(own_in, pos, SEEK_SET) == 0 && fread(dst, 1, bytes, own_in) == bytes;
        std::lock_guard dk(disk_mu);
        return disk_in && _fseeki64(disk_in, pos, SEEK_SET) == 0 && fread(dst, 1, bytes, disk_in) == bytes;
    };
    // (each stage's record head is checked before its code is read: a stale place is a failure, not another program's code)
    int64_t checked_at = -1;
    bool ok = true;
    std::vector<VkShaderModule> made(prog.stages.size(), VK_NULL_HANDLE);
    for (size_t i = 0; ok && i < prog.stages.size(); i++) {
        const Stage& st = prog.stages[i];
        if (skipped(st) || !st.code_words) continue;
        if (st.record_at != checked_at) {
            uint64_t head[2]{};
            ok = st.record_size && st.record_at >= (int64_t)head_size &&
                 read_at(st.record_at - (int64_t)head_size, head, 16) && head[0] == prog.key && head[1] == st.record_size;
            checked_at = st.record_at;
        }
        std::vector<uint32_t> spirv((size_t)st.code_words);
        ok = ok && ((st.code_at & kInStore) ? read_code(nullptr, nullptr, st.code_at, st, spirv)   // (the shader store's)
                                            : read_at(st.code_at, spirv.data(), spirv.size() * 4));
        if (ok) made[i] = make_module(spirv, prog.key, nullptr);
        if (!made[i]) {
            ok = false;
            static std::atomic<int> logged{0};
            if (logged++ < 20)
                logf("vk: program cache: the code of program %016llx at %lld did not read or made no module: left out",
                     (unsigned long long)prog.key, (long long)st.code_at);
        }
    }
    if (own_in) fclose(own_in);
    const auto destroy_made = [&] {
        for (VkShaderModule m : made)
            if (m) vkDestroyShaderModule(dev.device, m, nullptr);
    };
    std::lock_guard lk(light_mu);
    std::lock_guard rk(module_remake::mu);
    const auto it = module_remake::dropped.find(kv);
    if (it == module_remake::dropped.end() || it->second.program != &prog) {   // (another worker made them first)
        destroy_made();
        return true;
    }
    if (!ok) {
        destroy_made();
        it->second.failed = true;
        return false;
    }
    Program& p = const_cast<Program&>(prog);
    for (size_t i = 0; i < p.stages.size(); i++) {
        if (!made[i]) continue;
        if (!p.stages[i].module) p.stages[i].module = made[i];
        else vkDestroyShaderModule(dev.device, made[i], nullptr);
    }
    module_remake::dropped.erase(it);
    module_remake::remade.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool drop_loaded_modules_on() {
    static const bool on = env_on_or("RX_VK_DROP_LOADED_MODULES", 1);   // (longshot_env.h: 0/off/false/no keeps them)
    return on;
}

int64_t program_cache_remade() { return module_remake::remade.load(std::memory_order_relaxed); }

size_t program_cache_drop_loaded(Program& p) {
    if (p.compute || p.failed || p.fallback || p.stages.empty()) return 0;
    for (const Stage& st : p.stages)
        if (st.module && (!st.code_words || !st.record_size || !st.code_at)) return 0;   // (not remade from the file: kept)
    const module_remake::KeyVariant kv{p.key, p.variant};
    std::lock_guard rk(module_remake::mu);
    if (const auto it = module_remake::dropped.find(kv); it != module_remake::dropped.end() && it->second.program != &p)
        return 0;   // (one program let go by key and variant: another of the same ones keeps its modules)
    // (before the first module goes: a pipeline build asks the table from here on)
    module_remake::any.store(true, std::memory_order_release);
    size_t n = 0;
    for (Stage& st : p.stages) {
        if (!st.module) continue;
        vkDestroyShaderModule(dev.device, st.module, nullptr);
        st.module = VK_NULL_HANDLE;
        n++;
    }
    if (n) module_remake::dropped[kv] = module_remake::Dropped{&p, false};
    return n;
}

size_t program_cache_drop_modules() {
    std::lock_guard sk(shader_mu);
    std::lock_guard lk(light_mu);
    std::lock_guard rk(module_remake::mu);
    // (before the first module goes: a pipeline build from here on asks the table, and waits on mu until this walk is done)
    module_remake::any.store(true, std::memory_order_release);
    size_t dropped = 0;
    for (auto& kv : programs) {
        for (auto& p : kv.second) {
            if (!p || !p->ready.load(std::memory_order_acquire) || p->failed) continue;
            if (p->compute) {
                if ((p->compute_pipeline != VK_NULL_HANDLE || p->compute_state.load(std::memory_order_acquire) == 2) &&
                    !p->stages.empty() && p->stages[0].module) {
                    vkDestroyShaderModule(dev.device, p->stages[0].module, nullptr);
                    p->stages[0].module = VK_NULL_HANDLE;
                    dropped++;
                }
                continue;
            }
            if (p->fallback && p->compute_state.load(std::memory_order_acquire) == 2) {
                for (Stage& st : p->stages) {
                    if (st.module && st.vk_stage == VK_SHADER_STAGE_COMPUTE_BIT) {
                        vkDestroyShaderModule(dev.device, st.module, nullptr);
                        st.module = VK_NULL_HANDLE;
                        dropped++;
                    }
                }
            }
            // (for an un-noted program or variant, or when no graphics pipeline was built before the title: keep its vertex and
            // fragment modules so its first draw in play builds from memory without a disk read)
            const module_remake::KeyVariant key_variant{p->key, p->variant};
            if (!module_remake::built.count(key_variant)) continue;
            // (one program let go by key and variant: another of the same ones in memory keeps its modules)
            if (const auto it = module_remake::dropped.find(key_variant);
                it != module_remake::dropped.end() && it->second.program != p.get())
                continue;
            bool can_drop = true;
            for (const Stage& st : p->stages) {
                if (!st.module) continue;
                if (p->fallback && (st.vk_stage & (VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT)))
                    continue;
                if (!st.code_words || !st.record_size) { can_drop = false; break; }
            }
            if (!can_drop) continue;
            bool any_gfx = false;
            for (Stage& st : p->stages) {
                if (p->fallback && (st.vk_stage & (VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT)))
                    continue;
                if (st.module) {
                    vkDestroyShaderModule(dev.device, st.module, nullptr);
                    st.module = VK_NULL_HANDLE;
                    dropped++;
                    any_gfx = true;
                }
            }
            if (any_gfx) module_remake::dropped[key_variant] = module_remake::Dropped{p.get(), false};
        }
    }
    return dropped;
}

// ---- (longshot) The state lists' programs let go again once their pipelines are noted (vk_draw.cpp state_list_prepare) ----
// The start that prepares the shaders (a first start, a new translator, an update's lists) reads every program a state list
// names in whole, to note its pipelines, and kept them all for the session, each with its vertex and fragment modules, whose
// SPIR-V the driver keeps in the process's heap. A Steam Machine's first start (16 GB, RADV) read 23,926 of them, 123 KB of
// SPIR-V a program in its cache: malloc held 4,683 MB in use from the title to the end of a 90 minute session, where a later
// start of the same game holds 1,133-1,761 MB, and the process went 4-5 GB into swap. program_cache_drop_modules lets go only
// what precompile_run built, and that start does not run it (RX_VK_LOAD=create: precompile_warm borrows its programs). Their
// records were taken from the list as they were read, too, so the loads at the game's create calls had nothing to read for
// them ("15241 create calls with nothing kept for their stages", a later start 2,404) and their pipelines were made at their
// first draws, with the draws left out: 7,731 new graphics pipelines and 15,577 draws left out in play, a later start 12 and
// 55. Nothing uses those programs between the notes and play, so each is let go here, modules and layouts, and its record
// goes back in the list, in the file's order: the start goes on as a later one does, and the game's create calls load them.
// What stays in memory: a mesh fallback program (its compute pipelines are made before the title: fallback_loaded.h), a
// compute program, one with a pipeline or modules let go already, and a variant made in this start whose record the list
// does not name (its head did not read by position, or the cache is off or compressed).
// gpu/vk/tests/pipeline/state_list_give_back.cpp
namespace {
/// (shader_mu held) Whether p, a program in memory of key, has its record in the list again (or still): then it can be let go
bool give_back_record(uint64_t key, const Program& p, FILE* own_in) {
    if (!p.ready.load(std::memory_order_acquire) || p.failed || p.compute || p.fallback || p.stages.empty() ||
        p.compute_pipeline != VK_NULL_HANDLE || !p.fallback_compute.empty() || program_modules_dropped(p))
        return false;
    size_t read_in = 0;
    for (const Stage& st : p.stages) read_in += st.record_size != 0 && st.record_at == p.stages[0].record_at;
    if (read_in && read_in != p.stages.size()) return false;
    std::lock_guard dk(disk_mu);
    const auto listed = disk_records.find(key);
    if (!read_in) {   // (made in this start, seed_variant_of: its record was listed when it was saved, and is found by its variant)
        if (listed == disk_records.end()) return false;
        FILE* const in = own_in ? own_in : disk_in;
        for (const DiskRecord& d : listed->second) {
            uint64_t variant = 0;
            if (program_cache_variant(in, key, d, &variant) && variant == p.variant) return true;
        }
        return false;
    }
    const int64_t at = p.stages[0].record_at;
    const auto same = [at](const DiskRecord& d) { return d.at == at; };
    if (listed != disk_records.end() && std::any_of(listed->second.begin(), listed->second.end(), same)) return true;
    const auto taken = disk_taken.find(key);
    if (taken == disk_taken.end()) return false;
    const auto d = std::find_if(taken->second.begin(), taken->second.end(), same);
    if (d == taken->second.end()) return false;
    // (in the file's order, as disk_init lists them: a pick takes the first variant that fits what is bound)
    auto& list = disk_records[key];
    list.insert(std::upper_bound(list.begin(), list.end(), *d, [](const DiskRecord& a, const DiskRecord& b) { return a.at < b.at; }), *d);
    taken->second.erase(d);
    if (taken->second.empty()) disk_taken.erase(taken);
    return true;
}
}   // namespace
ProgramsGivenBack program_cache_give_back(const std::unordered_set<uint64_t>& keys) {
    ProgramsGivenBack out;
    disk_init();
    if (!disk_on || disk_zstd) return out;   // (a compressed record is not read by its place: its programs stay as they are)
    FILE* own_in = !disk_path.empty() ? fopen(disk_path.c_str(), "rb") : nullptr;
    std::vector<std::unique_ptr<Program>> gone;
    {
        std::lock_guard sk(shader_mu);
        for (const uint64_t key : keys) {
            const auto it = programs.find(key);
            if (it == programs.end()) continue;
            auto& variants = it->second;
            for (size_t i = 0; i < variants.size();) {
                if (!variants[i] || !give_back_record(key, *variants[i], own_in)) {
                    out.kept++, i++;
                    continue;
                }
                gone.push_back(std::move(variants[i]));
                variants.erase(variants.begin() + (ptrdiff_t)i);
            }
            if (variants.empty()) programs.erase(it);
        }
    }
    if (own_in) fclose(own_in);
    // (outside the locks: tens of thousands of modules, each a free of its SPIR-V in the driver)
    for (const auto& p : gone) {
        out.programs++;
        for (Stage& st : p->stages) {
            if (!st.module) continue;
            vkDestroyShaderModule(dev.device, st.module, nullptr);
            out.modules++, out.code_bytes += st.code_words * 4;
        }
        if (p->layout) vkDestroyPipelineLayout(dev.device, p->layout, nullptr);
        if (p->set_layout) vkDestroyDescriptorSetLayout(dev.device, p->set_layout, nullptr);
    }
    return out;
}

/// (longshot, the prepare's driver part: vk_draw.cpp warm_libraries) the key of every kept graphics and mesh program, whoever made
/// it (the seed, a state list, play), in the file's order, from the list of records alone: program_cache_each reads every record
/// for its list, the whole file (6.7 GB with every program of the game). *loaded: the variants read in already, whose records
/// that list no longer names (see loaded_variants)
std::vector<uint64_t> program_cache_keys(std::vector<Program*>* loaded) {
    disk_init();
    std::vector<std::pair<int64_t, uint64_t>> at;
    if (disk_on) {
        std::lock_guard lk(disk_mu);
        for (const auto& kv : disk_records)
            if (!kv.second.empty() && !(kv.second[0].kind & 1)) at.push_back({kv.second[0].at, kv.first});
    }
    std::sort(at.begin(), at.end());   // (file order: borrowed one after the other, the disk is read forwards)
    std::vector<uint64_t> keys;
    keys.reserve(at.size());
    for (const auto& a : at) keys.push_back(a.second);
    std::lock_guard lk(shader_mu);
    for (const auto& kv : programs)
        for (const auto& p : kv.second)   // (longshot: not a segmented variant, which is no kept program's)
            if (p->ready.load(std::memory_order_acquire) && !p->failed && !p->compute && p->seg.hash == 0) loaded->push_back(p.get());
    return keys;
}

/// (longshot, the prediction: vk_predict.cpp) every kept graphics program variant, read without making its modules. fn is called on
/// several threads at once, in no order
void program_cache_each(const std::function<void(const KeptProgram&)>& fn) {
    disk_init();
    if (!disk_on) return;
    std::vector<std::pair<uint64_t, DiskRecord>> all;
    {
        std::lock_guard lk(disk_mu);
        for (const auto* list : {&disk_records, &disk_taken})
            for (const auto& kv : *list)
                for (const DiskRecord& d : kv.second)
                    if (!(d.kind & 1)) all.push_back({kv.first, d});
    }
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.second.at < b.second.at; });   // (file order)
    // (read on several threads, each with a handle of its own and a run of records at a time, as program_cache_load_some: on one,
    // under disk_mu, every record of the game (5.6 GB) was 7-16 s of the prediction's "deciding", the file in memory already)
    constexpr size_t kRun = 64;
    std::atomic<size_t> next{0};
    const auto worker = [&] {
        FILE* in = fopen(disk_path.c_str(), "rb");
        KeptProgram k;
        std::vector<uint8_t> data;
        for (;;) {
            const size_t first = next.fetch_add(kRun);
            if (first >= all.size()) break;
            for (size_t i = first; i < std::min(first + kRun, all.size()); i++) {
                const auto& [key, d] = all[i];
                data.resize(d.size);
                if (in) {
                    if (_fseeki64(in, d.at, SEEK_SET) || fread(data.data(), 1, d.size, in) != d.size) continue;
                } else {
                    std::lock_guard lk(disk_mu);
                    _fseeki64(disk_in, d.at, SEEK_SET);
                    if (fread(data.data(), 1, d.size, disk_in) != d.size) continue;
                }
                std::vector<uint8_t> plain;
                const uint8_t* payload = nullptr;
                size_t payload_size = 0;
                if (!program_cache_payload(data.data(), data.size(), d.kind, plain, &payload, &payload_size)) continue;
                Reader r{payload, payload + payload_size};
                Program p;
                p.key = key;
                get_head(r, p);   // (the whole head: reading past only part of it took the fallback's fields for the stage count)
                k.key = key, k.variant = answers_hash(p), k.mesh = p.mesh, k.at = d.at;
                const uint64_t n = r.count(1);
                k.stages.resize(n <= 8 ? n : 0);
                for (auto& [stage, spirv] : k.stages) {
                    r.get<int>();
                    stage = r.get<VkShaderStageFlagBits>();
                    int64_t store_at = 0;
                    if (!get_code(r, spirv, &store_at)) r.bad = true;   // (in the record, or the shader store)
                    std::vector<uint8_t> c1;
                    r.list(c1);
                    Shader::Info info;
                    get_info(r, info);
                }
                if (!r.bad && !k.stages.empty()) fn(k);
            }
        }
        if (in) fclose(in);
    };
    const unsigned cpus = usable_cpus();
    std::vector<thread_stack::thread> threads;
    for (unsigned i = 1; i < std::min<size_t>({cpus, 16u, (all.size() + kRun - 1) / kRun}); i++) threads.emplace_back(worker);
    worker();
    for (thread_stack::thread& t : threads) t.join();
}

unsigned usable_cpus() {
    const unsigned all = std::max(1u, std::thread::hardware_concurrency());
    DWORD_PTR proc = 0, sys = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys) || !proc) return all;
    unsigned n = 0;
    for (uint64_t m = (uint64_t)proc; m; m &= m - 1) n++;
    // (a mask covers one processor group, 64 CPUs at most: past that, Windows may run the process on every group)
    return n < 64 ? std::clamp(n, 1u, all) : all;
}
/// (longshot) The physical cores among the logical processors the process may run on: Threaded rendering's Auto count
/// (threaded_rendering.h, whose Auto was measured by cores: on 4 cores the old recorder thread made a third of the frames
/// long, 18 Nov). GetLogicalProcessorInformation's cores, one mask each of its logical processors (on Linux host/posix's,
/// from sysfs core_id and physical_package_id), each counted once when any of its logical processors is in the affinity
/// mask (threaded::cores_of), so a Steam Deck's 4 cores and 8 threads count 4. The affinity mask not read: every core. The
/// cores not read (the call fails, or no core is in the mask): usable_cpus, the logical count, as before. Never more than
/// that
unsigned usable_cores() {
    DWORD_PTR proc = 0, sys = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys) || !proc) proc = ~(DWORD_PTR)0;
    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> info;
    DWORD len = 0;
    if (!GetLogicalProcessorInformation(nullptr, &len) && len) {   // (the size it needs)
        info.resize(len / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION) + 1);
        len = (DWORD)(info.size() * sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
        if (GetLogicalProcessorInformation(info.data(), &len)) info.resize(len / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
        else info.clear();
    }
    std::vector<uint64_t> masks;
    for (const SYSTEM_LOGICAL_PROCESSOR_INFORMATION& e : info)
        if (e.Relationship == RelationProcessorCore) masks.push_back((uint64_t)e.ProcessorMask);
    const unsigned cores = threaded::cores_of(masks.data(), (unsigned)masks.size(), (uint64_t)proc), cpus = usable_cpus();
    return cores ? std::min(cores, cpus) : cpus;
}
unsigned half_cpus() {
    return std::max(1u, std::min(std::max(1u, std::thread::hardware_concurrency()) / 2, usable_cpus()));
}
bool segment_heap() {
#ifdef _WIN32
    return prepare_workers::segment_heap_signature(GetProcessHeap());
#else
    return false;
#endif
}
uint64_t prepare_reserved_mb() {
    const char* e = env_on("LONGSHOT_PREPARE_ONLY") ? getenv("LONGSHOT_PREPARE_MB") : nullptr;
    return e ? strtoull(e, nullptr, 10) : 0;
}
unsigned prepare_cpus() {
    uint64_t avail_mb = 0;
#ifdef _WIN32
    MEMORYSTATUSEX m{sizeof m};
    if (GlobalMemoryStatusEx(&m)) avail_mb = m.ullAvailPhys >> 20;
#endif
    // (macOS: every usable CPU, prepare_workers.h kEveryCpu)
    return prepare_workers::count(half_cpus(), usable_cpus(), avail_mb, segment_heap(), prepare_reserved_mb(), prepare_workers::kEveryCpu);
}

} // namespace mkwvk
