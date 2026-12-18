// The driver's pipeline cache and the pipeline notes outlive a change of the program cache's format (kProgramCacheFormat;
// #1809 raised it and nightly-622 dropped every player's pipeline cache): kept by a later format of the same translator,
// carried for another (pcache_stamp.h). Four builds (vk_draw.cpp, vk_progcache.cpp, cut) in namespaces, each start a child run.
#include "gpu/vk/fan_key.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "source_text.h"
#include "gpu/vk/pcache_stamp.h"
#include "gpu/vk/note_pack.h"
#include <array>
#include "std_all.h"
#ifndef _WIN32
#define _fseeki64 fseeko
#define _ftelli64 ftello
#endif
static std::string cache_path(const char* name) { return std::string(getenv("OUTLIVE_DIR")) + "/" + name; }
static std::string pipe_notes_path() { return cache_path("longshot_pipelines.bin"); }
static void logf(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::vprintf(fmt, a);
    va_end(a);
    std::printf("\n");
}
static void cut_part_record(const std::string&, size_t, size_t) {}
struct NvnState { uint8_t s[100]{}; };
struct PipeNote { uint64_t key = 0; uint8_t rest[120]{}; };
static bool note_sane(PipeNote&) { return true; }
static std::unordered_set<uint64_t> noted;
static FILE* note_file = nullptr;
static bool note_file_packed = true;
static std::mutex note_mu;
static void add_note(FILE* f, const PipeNote& n) {
    if (note_file_packed) note_pack::write_record(f, (const uint8_t*)&n, sizeof n);
    else std::fwrite(&n, sizeof n, 1, f);
}
static long size_of(const std::string& p) {
    std::error_code e;
    const auto n = std::filesystem::file_size(p, e);
    return e ? -1 : (long)n;
}
static void write_bytes(const std::string& p, size_t n) { const std::string b(n, 'p'); write_file(p, b.data(), b.size()); }

namespace now {
#include "cut/outlive_format.inc"
;
}
static_assert(now::kProgramCacheFormat >= 2, "the check needs an earlier format to start from");
// (program_cache_stamp's MoltenVK word, FanKey: another driver here)
constexpr uint32_t VK_DRIVER_ID_MOLTENVK = 14;
static const struct { uint32_t driver_id = 0; } dev;
#define LS_VARIANT(ns, translator, format)                       \
    namespace ns {                                               \
    static uint64_t translator_stamp() { return translator; }    \
    constexpr uint32_t kProgramCacheFormat = format;             \
    static uint32_t program_cache_format() { return format; }    \
    }
LS_VARIANT(v_old, 0x1111, 1)
LS_VARIANT(v_older, 0x1111, now::kProgramCacheFormat - 1)
LS_VARIANT(v_new, 0x1111, now::kProgramCacheFormat)
LS_VARIANT(v_other, 0x2222, now::kProgramCacheFormat)
namespace v_old {
#include "outlive_variant.h"
}
namespace v_older {
#include "outlive_variant.h"
}
namespace v_new {
#include "outlive_variant.h"
}
namespace v_other {
#include "outlive_variant.h"
}

namespace keycheck {   // (note_key_check: a note whose state now makes another key is passed over, and its key freed once)
typedef int VkPrimitiveTopology;
struct Program {
    uint64_t key = 0, variant = 0;
    struct { uint64_t hash = 0; } seg;
};
struct NvnState {};
struct Targets {
    uint32_t n = 0, samples = 0, depth_format = 0, color_format[8]{};
    void* depth = nullptr;
};
struct PipeNote {
    uint64_t key = 0, prog = 0, variant = 0;
    NvnState s;
    uint32_t topo = 0, n = 0, samples = 0, depth_format = 0, color_format[8]{};
    bool has_depth = false;
};
static uint64_t g_key;
static Targets note_targets(const PipeNote&) { return {}; }
static uint64_t pipeline_key(const Program&, const NvnState&, const Targets&, VkPrimitiveTopology) { return g_key; }
static std::atomic<size_t> notes_key_moved{0};
static std::mutex note_mu;
static std::unordered_set<uint64_t> noted, notes_key_left;
static void logf(const char*, ...) {}
static bool env_on(const char*) { return false; }
static void state_record(const Program&, const NvnState&, const Targets&, VkPrimitiveTopology, const uint8_t*) {}
static bool note_file, notes_write_failed, append_ok;
static int appends;
static void notes_open_locked(std::nullptr_t) {}   // (an unavailable file stays unavailable)
static std::string pipe_notes_path() { return {}; }
namespace note_pack {
static bool append(bool, const std::string&, const uint8_t*, size_t, bool) {
    appends++;
    return append_ok;
}
}  // namespace note_pack
#include "cut/outlive_note_key.inc"
}

static int run_case(const std::string& c) {   // ("<variant>:<role>")
    const size_t at = c.find(':');
    const std::string v = c.substr(0, at), role = c.substr(at + 1);
    return v == "old" ? v_old::run_role(role) : v == "older" ? v_older::run_role(role) : v == "new" ? v_new::run_role(role)
                                                                                                    : v_other::run_role(role);
}

TEST_CASE("the pipeline side outlives a format change, and another translator's is carried") {
    struct Case { const char* what; const char* writer; std::vector<const char*> readers; uint64_t base; };
    const Case cases[] = {
        {"format 1 -> now, the same translator: kept", "old:write", {"new:keep"}, 0},
        {"format now-1 -> now: kept", "older:write", {"new:keep"}, 0},
        {"the same build again: kept", "new:write", {"new:keep"}, 0},
        {"another translator: the pipeline cache carried, the notes kept", "new:write", {"other:keep"}, 0},
        {"another translator and format 1: carried (no base yet), the notes kept", "old:write", {"other:keep"}, 0},
        {"another translator, the cache past half as large again of its base: dropped, the notes kept", "new:write", {"other:keep-notes"}, 1000},
        {"notes stamped as before, read by their translator, then another: kept by both", "new:write-legacy", {"new:keep", "other:keep"}, 0},
        {"notes stamped as before, only read, then another: kept by both", "new:write-legacy", {"new:read-only", "other:keep"}, 0},
        {"a key noted again after its old note was passed over: the later note is read", "new:write", {"new:noted-again"}, 0},
        {"notes stamped as before by another translator: dropped once, the pipeline cache carried", "new:write-legacy", {"other:keep-pcache"}, 0},
    };
    for (const Case& c : cases) {
        CAPTURE(c.what);
        TempDir dir;
        ScopedEnv env("OUTLIVE_DIR", dir.path.string().c_str());
        REQUIRE(run_self(c.writer).status == 0);
        if (c.base) {
            const std::string stamp = read_file(dir / "longshot_vk_pipelines.stamp");
            std::string b(8, '\0');
            for (int i = 0; i < 8; i++) b[i] = (char)(c.base >> (8 * i));
            b += stamp + std::string(16, '\0');
            write_file(dir / "longshot_vk_pipelines.base", b.data(), b.size());
        }
        for (const char* reader : c.readers) {
            const SelfRun r = run_self(reader);
            CHECK_MESSAGE(r.status == 0, reader, ": ", r.out);
        }
        // (the same translator under another format: taken as it is by pipelines_stamp_ok, not carried: no base made for it)
        const std::string w = c.writer;
        if ((w == "old:write" || w == "older:write") && std::string(c.readers[0]).rfind("new:", 0) == 0)
            CHECK_FALSE(std::filesystem::exists(dir / "longshot_vk_pipelines.base"));
    }
}

namespace keycheck {
TEST_CASE("note_key_check passes over a note whose key moved") {
    Program p;
    PipeNote n;
    n.key = g_key = 7;
    CHECK((note_key_check(p, n) && notes_key_moved == 0));
    g_key = 8;
    CHECK((!note_key_check(p, n) && notes_key_moved == 1));
    noted = {7, 9};
    CHECK(!note_new_locked(9));
    CHECK((note_new_locked(7) && !note_new_locked(7)));
    CHECK((note_new_locked(11) && !note_new_locked(11)));
}

TEST_CASE("pipeline_note confirms a saved or duplicate key, never an unavailable or failed write") {
    noted.clear();
    notes_key_left.clear();
    notes_write_failed = note_file = false;
    append_ok = true;
    appends = 0;
    bool recorded = true;
    const auto note = [&](uint64_t key) { return pipeline_note(key, {}, {}, {}, 0, nullptr, &recorded); };
    CHECK_FALSE(note(1));
    CHECK((!recorded && noted.empty() && appends == 0));

    note_file = true;
    CHECK(note(1));
    CHECK((recorded && appends == 1));
    recorded = false;
    CHECK_FALSE(note(1));
    CHECK((recorded && appends == 1));

    note_file = false;
    CHECK_FALSE(note(1));   // (a remembered key alone cannot confirm coverage without the file)
    CHECK((!recorded && appends == 1));
    note_file = true;
    append_ok = false;
    recorded = true;
    CHECK_FALSE(note(2));
    CHECK((!recorded && !noted.count(2) && notes_write_failed && appends == 2));
    recorded = true;
    CHECK_FALSE(note(1));   // (even a duplicate cannot confirm coverage after a write failure)
    CHECK((!recorded && appends == 2));
}
}  // namespace keycheck

TEST_CASE("the pipeline side's readers judge their heads by pipelines_stamp_ok") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::pair<const char*, const char*> readers[] = {
        {"std::vector<std::unique_ptr<PipeNote>> pipe_notes_read()", "notes_stamp_ok(head[0])"},
        {"std::vector<NoteRef> pipe_notes_refs(bool* whole)", "notes_stamp_ok(head[0])"},
        {"bool precompile_covers_notes()", "pipelines_stamp_ok(rec[0])"},
        {"bool predicted_keys_read(std::vector<uint64_t>& keys)", "pipelines_stamp_ok(head[0])"},
        {"void predicted_check()", "pipelines_stamp_ok(head[0])"}};
    for (const auto& [fn, need] : readers) {
        const std::string body = src_block(draw, fn);
        CHECK_MESSAGE((src_has(body, need) && !src_has(body, "== program_cache_stamp()") && !src_has(body, "!= program_cache_stamp()")), fn);
    }
}

LS_SELF_MAIN(run_case)
