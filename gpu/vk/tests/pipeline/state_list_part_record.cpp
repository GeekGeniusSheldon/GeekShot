// A state list or the pipeline notes ending in part of a record (a crash or a full disk while one was written): the open
// (vk_draw.cpp state_open_locked, notes_open_locked, cut) cuts it back, so records play adds are read back.
#include "check.h"
#include "std_all.h"
#include <filesystem>
#include <type_traits>
#include "note_pack.h"
#ifndef _WIN32
#define _fseeki64 fseeko
#endif
static int logged;
static void logf(const char*, ...) { logged++; }
static std::string dir;
std::string state_list_path(const char* name) { return dir + name; }
std::vector<uint64_t> computes_read() { return {}; }
struct PipeNote { uint64_t key; uint8_t rest[200]; };   // (a stand-in of the same kind: a key first, a fixed size)
static uint64_t program_cache_stamp() { return 0x1234; }
static bool pipelines_stamp_ok(uint64_t stamp) { return stamp == 0x1234; }
static uint64_t notes_stamp() { return 0x1234; }
static bool notes_stamp_ok(uint64_t stamp) { return stamp == 0x1234; }
static void notes_restamp(const std::string&, uint64_t) {}
static std::string pipe_notes_path() { return dir + "notes.bin"; }
std::unordered_set<uint64_t> noted;
FILE* note_file = nullptr;
bool note_file_packed = true;
static void notes_pack_locked() {}   // (these cases are of a file that stays whole records)
#include "cut/part_record_recs.inc"
};
static uint64_t state_hash(const StateRec2& r) { return r.code[0]; }
FILE* state_file = nullptr;
std::unordered_set<uint64_t> state_seen;
#include "cut/part_record_open.inc"

static uint64_t size_of(const std::string& p) { return (uint64_t)std::filesystem::file_size(p); }

static void state_case(size_t tail) {
    CAPTURE(tail);
    const std::string path = dir + "longshot_pipeline_states.bin";
    {
        FILE* f = std::fopen(path.c_str(), "wb");
        const uint32_t size = sizeof(StateRec2);
        std::fwrite(kStateMagic2, 8, 1, f), std::fwrite(&size, 4, 1, f);
        StateRec2 r{};
        r.code[0] = 1;
        std::fwrite(&r, sizeof r, 1, f);
        if (tail) {
            r.code[0] = 99;
            std::fwrite(&r, tail, 1, f);   // (part of the next one)
        }
        std::fclose(f);
    }
    state_seen.clear();
    const int before = logged;
    state_open_locked();
    CHECK(logged - before == (tail ? 1 : 0));   // (a cut is logged)
    CHECK(state_file != nullptr);
    StateRec2 r{};
    r.code[0] = 2;   // (a new pipeline met in play, as state_record writes it)
    std::fwrite(&r, sizeof r, 1, state_file);
    std::fclose(state_file), state_file = nullptr;
    CHECK(size_of(path) == 12 + 2 * sizeof(StateRec2));
    FILE* f = std::fopen(path.c_str(), "rb");
    std::fseek(f, 12, SEEK_SET);
    std::vector<uint64_t> keys;
    while (std::fread(&r, sizeof r, 1, f) == 1) keys.push_back(r.code[0]);
    std::fclose(f);
    CHECK(keys == std::vector<uint64_t>{1, 2});
}

static void notes_case(size_t tail, bool known) {
    CAPTURE(tail);
    CAPTURE(known);
    const std::string path = pipe_notes_path();
    {
        FILE* f = std::fopen(path.c_str(), "wb");
        const uint64_t head[2] = {program_cache_stamp(), sizeof(PipeNote)};
        std::fwrite(head, 8, 2, f);
        PipeNote n{};
        n.key = 1;
        std::fwrite(&n, sizeof n, 1, f);
        if (tail) {
            n.key = 99;
            std::fwrite(&n, tail, 1, f);
        }
        std::fclose(f);
    }
    noted.clear();
    std::vector<std::unique_ptr<PipeNote>> read;
    read.push_back(std::make_unique<PipeNote>());
    read.back()->key = 1;
    const int before = logged;
    notes_open_locked(known ? &read : nullptr);
    CHECK(logged - before == (tail ? 1 : 0));
    CHECK((note_file != nullptr && noted.count(1)));
    PipeNote n{};
    n.key = 2;
    std::fwrite(&n, sizeof n, 1, note_file);
    std::fclose(note_file), note_file = nullptr;
    CHECK(size_of(path) == 16 + 2 * sizeof(PipeNote));
    FILE* f = std::fopen(path.c_str(), "rb");
    std::fseek(f, 16, SEEK_SET);
    std::vector<uint64_t> keys;
    while (std::fread(&n, sizeof n, 1, f) == 1) keys.push_back(n.key);
    std::fclose(f);
    CHECK(keys == std::vector<uint64_t>{1, 2});
}

TEST_CASE("the state list and the notes are cut back to their last whole record before play adds to them") {
    TempDir tmp;
    dir = tmp.path.string() + "/";
    for (size_t tail : {(size_t)0, (size_t)1, sizeof(StateRec2) - 1}) state_case(tail);
    for (bool known : {false, true})
        for (size_t tail : {(size_t)0, (size_t)1, sizeof(PipeNote) - 1}) notes_case(tail, known);
}
