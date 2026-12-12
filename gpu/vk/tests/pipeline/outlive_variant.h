// (pipelines_outlive_cache_format: one build's cuts and start, included in a namespace that gives its kProgramCacheFormat and
// translator_stamp. No include guard: once a variant)
#include "cut/outlive_progcache.inc"
#include "cut/outlive_notes.inc"
#include "cut/outlive_open.inc"

inline int run_role(const std::string& role) {
    const std::string pcache = cache_path("longshot_vk_pipelines.bin");
    if (role == "write" || role == "write-legacy") {   // (write-legacy: the notes' head as before their own stamp)
        pcache_drop_stale();
        write_bytes(pcache, 3000);
        if (role == "write") notes_open_locked(nullptr);
        else {
            note_file = std::fopen(pipe_notes_path().c_str(), "wb");
            const uint64_t h[2] = {program_cache_stamp(), sizeof(PipeNote)};
            std::fwrite(h, 8, 2, note_file);
            note_file_packed = false;
        }
        for (uint64_t k = 1; k <= 3; k++) add_note(note_file, PipeNote{0x100 + k, {}});
        std::fclose(note_file);
        return 0;
    }
    if (role == "read-only") {   // (a start that reads the notes and opens none for play)
        pcache_drop_stale();
        return pipe_notes_read().size() == 3 ? 0 : 1;
    }
    if (role == "noted-again") {   // (a key noted again after its old note was passed over: the later note is read)
        pcache_drop_stale();
        PipeNote again{0x102, {}};
        again.rest[0] = 7;
        FILE* f = std::fopen(pipe_notes_path().c_str(), "ab");
        add_note(f, again);
        std::fclose(f);
        const auto notes = pipe_notes_read();
        return notes.size() == 3 && notes[1]->key == 0x102 && notes[1]->rest[0] == 7 ? 0 : 1;
    }
    const bool dropped = pcache_drop_stale();
    notes_open_locked(nullptr);
    if (!noted.empty() && !note_file_packed) return 3;   // (the open left whole records)
    std::fclose(note_file);
    const long notes_bytes = size_of(pipe_notes_path());
    size_t records = 0;
    if (FILE* f = std::fopen(pipe_notes_path().c_str(), "rb")) {
        uint64_t h[2];
        bool packed = false;
        int64_t end = 0;
        if (std::fread(h, 8, 2, f) == 2 && note_pack::head_ok(h[1], sizeof(PipeNote), packed)) records = (size_t)(notes_bytes - 16) / sizeof(PipeNote);
        if (packed) note_pack::walk(f, sizeof(PipeNote), records, end);
        std::fclose(f);
    }
    std::printf("pipeline cache %s (%ld bytes), %zu notes kept, notes file %ld bytes\n", dropped ? "dropped" : "kept", size_of(pcache),
                noted.size(), notes_bytes);
    const bool pcache_kept = !dropped && size_of(pcache) == 3000, pcache_gone = dropped && size_of(pcache) < 0;
    const bool notes_kept = noted.size() == 3 && records == 3, notes_gone = noted.empty() && notes_bytes == 16;
    if (role == "keep") return pcache_kept && notes_kept ? 0 : 1;
    if (role == "drop") return pcache_gone && notes_gone ? 0 : 1;
    if (role == "keep-pcache") return pcache_kept && notes_gone ? 0 : 1;
    if (role == "keep-notes") return pcache_gone && notes_kept ? 0 : 1;
    return 2;
}
