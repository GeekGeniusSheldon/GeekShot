// The pipeline notes file and the state list are opened by the precompile, before play, with the notes it just read: opened at
// the first new pipeline in play they cost 142 ms (a seek a note) and 8-18 ms (the list hashed) on the replaying thread.
#include "check.h"
#include "source_text.h"

TEST_CASE("the notes and the state list are opened before play, their records read in order") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string note = src_block(draw, "bool pipeline_note(uint64_t key");
    CHECK((src_has(note, "if (!note_file) notes_open_locked(nullptr);") && !src_has(note, "_fseeki64")));
    const std::string open = src_block(draw, "void notes_open_locked(const std::vector<std::unique_ptr<PipeNote>>* known)");
    for (const char* want : {"for (const auto& n : *known) noted.insert(n->key);", "_fseeki64(f, 16, SEEK_SET)",
                             "while (fread(rec.get(), sizeof(PipeNote), 1, f) == 1) noted.insert(rec->key);",
                             "note_file = fopen(path.c_str(), same ? \"ab\" : \"wb\");"})
        CHECK_MESSAGE(src_has(open, want), want);
    CHECK(!src_has(open, "at += sizeof(PipeNote)"));   // (no seek a record)
    const std::string record = src_block(draw, "void state_record(const Program& p, const NvnState& s, const Targets& at, VkPrimitiveTopology topo, const uint8_t color_types[8]) {");
    CHECK((src_has(record, "if (!state_file) state_open_locked();") && !src_has(record, "state_list_read")));
    const std::string state_open = src_block(draw, "void state_open_locked()");
    CHECK(src_has(state_open, "while (fread(&r, sizeof r, 1, f) == 1) state_seen.insert(state_hash(r))"));
    CHECK(src_has(state_open, "state_list_path(\"longshot_pipeline_states_v1.bin\")"));
    const std::string run = src_block(draw, "void precompile_run(void (*progress)(size_t done, size_t total))");
    const size_t read = src_at(run, "std::vector<std::unique_ptr<PipeNote>> notes = pipe_notes_read();"),
                 notes = src_at(run, "if (!note_file) notes_open_locked(&notes);"), states = src_at(run, "if (!state_file) state_open_locked();"),
                 load = src_at(run, "program_cache_load_some(");
    CHECK((read < notes && notes < load && states < load && notes < states));
    CHECK(src_has(run.substr(read, notes - read), "if (!env_on(\"RX_VK_NO_PROGRAM_CACHE\"))"));
    CHECK(src_has(run.substr(read, notes - read), "std::lock_guard lk(note_mu);"));
    CHECK(src_has(run.substr(notes, states - notes), "if (!env_on(\"RX_VK_NO_STATE_LIST\"))"));
    CHECK(src_has(run.substr(notes, states - notes), "std::lock_guard lk(state_mu);"));
}
