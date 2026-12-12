// The start reports the drivers' own shader caches as the environment chooses them (driver_cache_env.h, run in
// driver_cache_env): a Steam Deck start from Steam compiled for 20 minutes what a start from a shell found in 2 s, and the
// log read "0 MB (no folder found)" beside a full cache (it looked for Mesa's mesa_shader_cache_db alone). In their scope:
// vk_draw.cpp counts through driver_cache_env.h, bounded; the start logs the environment and compares it with the
// records; the precompile, the warm pass and the prediction record theirs. The include and the docs are in wiring.toml.
#include "check.h"
#include "source_text.h"

TEST_CASE("the count, the log, the fingerprint and the builds' records go through driver_cache_env.h") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string count = src_block(draw, "uint64_t driver_cache_bytes(std::string* where, bool* partial) {");
    CHECK_MESSAGE(src_has(count, "driver_cache_env::folders("), "driver_cache_bytes does not count the folders driver_cache_env.h names");
    CHECK_MESSAGE((src_has(count, "kMaxEntries") && src_has(count, "deadline")), "driver_cache_bytes walks the folders without a bound on files or time");
    const std::string log = src_block(draw, "void driver_cache_log(const char* when) {");
    for (const char* what : {"driver_cache_env::describe(", "driver_cache_env::compare(", "predicted_keys_path()"})
        CHECK_MESSAGE(src_has(log, what), "driver_cache_log does not use ", what);
    CHECK_MESSAGE((!src_has(log, "docs/") && !src_has(log, "minutes")), "driver_cache_log's words point at a docs file or promise minutes");
    const std::string fp = src_block(draw, "driver_cache_env::Fingerprint driver_fingerprint(");
    CHECK_MESSAGE((src_has(fp, "radv_vrs_capable()") && src_has(fp, "filesystem::exists")),
                  "the fingerprint does not ask whether RADV can force VRS here and whether the file is there");
    CHECK_MESSAGE(src_has(src_block(draw, "bool radv_vrs_capable() {"), "VK_DRIVER_ID_MESA_RADV"), "radv_vrs_capable does not ask for RADV");
    for (const char* fn : {"void precompile_run(void (*progress)(size_t done, size_t total)) {",
                           "void precompile_warm(void (*progress)(size_t done, size_t total)) {",
                           "void predict_run(void (*progress)(size_t done, size_t total)) {"})
        CHECK_MESSAGE(src_has(src_block(draw, fn), "driver_env_note()"), fn, " does not record the environment it built in (driver_env_note)");
}
