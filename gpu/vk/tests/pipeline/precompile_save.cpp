// When the precompile writes the pipeline cache before the title (precompile_save.h), and what the log says a save did: a Steam
// Deck start compiled 32,438 noted pipelines for 20 minutes, grew the cache 4.3 MB (under the 64 MB in-play threshold) and
// wrote nothing. And vk_draw.cpp's wiring: the save inside the start-up screen's saving state, its outcome logged.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/precompile_save.h"
#include <cstring>

TEST_CASE("the save's rules") {
    using namespace precompile_save;
    CHECK_MESSAGE((after_s(nullptr) == 30 && after_s("") == 30), "unset: 30 s");
    CHECK_MESSAGE((after_s("0") == 0 && after_s("90") == 90), "a number of seconds");
    CHECK_MESSAGE((after_s("x") == 30 && after_s("10s") == 30 && after_s("-5") == 30), "not a whole number: the default");
    CHECK_MESSAGE(after_s("999999") == 86400, "a day at most");

    CHECK_MESSAGE(unchanged(true, 500, 500), "the size the file was last read or written at: nothing new");
    CHECK_MESSAGE(!unchanged(true, 501, 500), "a cache that took in more than its file holds");
    CHECK_MESSAGE(!unchanged(false, 500, 500), "a size the driver did not give");
    CHECK_MESSAGE(!unchanged(true, 0, 0), "an empty cache and no file");
    Outcome saved;
    saved.what = Outcome::kWritten;
    CHECK_MESSAGE(in_file(saved), "a save that wrote it");
    saved.what = Outcome::kSame;
    CHECK_MESSAGE(in_file(saved), "a save that found nothing new");
    for (const auto what : {Outcome::kNotRun, Outcome::kOff, Outcome::kNoCache, Outcome::kFetchFailed, Outcome::kWriteFailed, Outcome::kError}) {
        saved.what = what;
        CHECK_MESSAGE(!in_file(saved), "a save that did not get it there");
    }

    CHECK_MESSAGE(due(1222, 30, false, false, false), "a start that compiled for 20 minutes writes it");
    CHECK_MESSAGE(!due(2, 30, false, false, false), "a start that found its pipelines does not");
    CHECK_MESSAGE(due(30, 30, false, false, false), "at the time itself");
    CHECK_MESSAGE(!due(1222, 0, false, false, false), "0: never");
    CHECK_MESSAGE(!due(1222, 30, true, false, false), "not with pipelines left in the driver (gone on)");
    CHECK_MESSAGE(!due(1222, 30, false, true, false), "not after the window was closed in it");
    CHECK_MESSAGE(!due(1222, 30, false, false, true), "not in the preparation's process, which writes it anyway");

    Outcome o;
    CHECK_MESSAGE(said(o).find("did not run") != std::string::npos, "nothing ran");
    o.what = Outcome::kWritten, o.bytes = 449ull << 20;
    CHECK_MESSAGE(said(o) == "written, 449.0 MB", "written, with its size");
    o.what = Outcome::kSame;
    CHECK_MESSAGE(said(o).find("nothing new") != std::string::npos, "nothing new");
    o.what = Outcome::kOff;
    CHECK_MESSAGE(said(o).find("RX_VK_PCACHE_LOAD=0") != std::string::npos, "off, and why");
    o.what = Outcome::kWriteFailed, o.detail = "cache/longshot_vk_pipelines.bin";
    CHECK_MESSAGE(said(o).find("cache/longshot_vk_pipelines.bin could not be written") != std::string::npos, "the file named");
    o.what = Outcome::kError, o.detail = "disk full";
    CHECK_MESSAGE(said(o).find("disk full") != std::string::npos, "the error's words");
    for (Outcome::What w : {Outcome::kNoCache, Outcome::kFetchFailed})
    {
        o.what = w;
        CHECK_MESSAGE(said(o).rfind("not written: ", 0) == 0, "the others say not written, and why");
    }

}

static bool in_order(const std::string& text, std::initializer_list<const char*> parts) {
    size_t at = 0;
    for (const char* p : parts) {
        at = text.find(p, at);
        if (at == std::string::npos) return false;
        at += std::strlen(p);
    }
    return true;
}

TEST_CASE("precompile_run and precompile_warm save inside the saving state and say what the save did") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string run = src_block(draw, "void precompile_run(void (*progress)(size_t done, size_t total)) {");
    CHECK(src_has(run, "getenv(\"RX_VK_PRECOMPILE_SAVE_S\")"));
    CHECK(in_order(run, {"precompile_save::due(", "prepare_saving_now.store(true", "pipeline_cache_save(true)", "prepare_saving_now.store(false",
                         "precompile_save::said(pcache_save_outcome)"}));
    CHECK(in_order(run, {"pipeline_cache_save(true)", "saved = precompile_save::in_file(pcache_save_outcome)",
                         "(saved || pcache_in_file())) precompile_built_whole();"}));
    CHECK(!src_has(run, "kDefaultS"));
    CHECK(src_has(src_block(draw, "static bool pcache_in_file() {"), "precompile_save::unchanged(sized, n, pcache_saved_size"));
    CHECK(in_order(src_block(draw, "void precompile_warm(void (*progress)(size_t done, size_t total)) {"),
                   {"prepare_saving_now.store(true", "pipeline_cache_save(true)", "prepare_saving_now.store(false",
                    "precompile_save::said(pcache_save_outcome)"}));
    const std::string save = src_block(draw, "void pipeline_cache_save(bool force) {");
    for (const char* kind : {"kNoCache", "kOff", "kFetchFailed", "kSame", "kWritten", "kWriteFailed", "kError"})
        CHECK_MESSAGE(src_has(save, std::string("Outcome::") + kind), kind);
}
