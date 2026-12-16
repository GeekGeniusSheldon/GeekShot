// The prediction's wiring (vk_draw.cpp predict_run, vk_shader/vk_progcache program_cache_*, vk_main.cpp): an unfinished
// prediction runs again at the next start, the prediction sees the programs read in already ("predicted 0 pipelines from 1261
// notes"), and the start after a preparation asks the driver for a sample of what it built.
#include "check.h"
#include "source_text.h"

static const std::string& draw() { static const std::string t = read_repo_file("gpu/vk/vk_draw.cpp"); return t; }
static const std::string& main_cpp() { static const std::string t = read_repo_file("gpu/vk/vk_main.cpp"); return t; }

TEST_CASE("an unfinished prediction runs again; a close is not counted as a crash") {
    const std::string run = src_block(draw(), "void predict_run(void (*progress)(size_t done, size_t total)) {");
    CHECK(src_at(run, "crash_markers::begin(predict_pending_path(), began + 1, began);") < src_at(run, "predict_pipelines("));
    CHECK(src_has(run, "if (!prepare_stopped()) crash_markers::end(predict_pending_path());"));
    CHECK(src_has(src_block(main_cpp(), "void mkwvk_close_asked(void) {"), "crash_markers::close();"));
    const std::string started = src_block(main_cpp(), "bool started_up() {");
    CHECK(src_count(started, "predict_pending()") >= 2);   // (the Builder's run and the console start)
    const size_t screen = src_at(main_cpp(), "void prepare_with_screen() {");
    CHECK(src_has(main_cpp().substr(screen, src_at(main_cpp(), "bool started_up() {") - screen), "predict_pending()"));
}

TEST_CASE("the prediction sees the programs read in already") {
    const std::string src = read_repo_file("gpu/vk/vk_shader.cpp") + "\n" + read_repo_file("gpu/vk/vk_progcache.cpp");
    for (const char* fn : {"void program_cache_load(uint64_t key,", "size_t program_cache_load_some("}) {
        const std::string body = src_block(src, fn);
        CHECK_MESSAGE((src_has(body, "disk_records.erase(") && src_has(body, "disk_taken[")), fn);
    }
    CHECK(src_has(src_block(src, "void program_cache_each("), "disk_taken"));
}

TEST_CASE("the next start asks the driver for a sample of the predicted pipelines") {
    const std::string predict = src_block(draw(), "void predict_run(void (*progress)(size_t done, size_t total)) {");
    const size_t at = src_at(predict, "predicted_sample_write(pre->predicted)");
    const std::string before = predict.substr(at - 80, 80);
    CHECK((src_has(before, "!prepare_stopped()") && src_has(before, "!gone_on")));
    const std::string write = src_block(draw(), "void predicted_sample_write(const std::vector<std::unique_ptr<PipeNote>>& predicted) {");
    CHECK((src_has(write, "predicted_this_run = true") && src_has(write, "program_cache_stamp()")));
    const std::string check = src_block(draw(), "void predicted_check() {");
    for (const char* need : {"predicted_this_run", "if (!dev.vk13.pipelineCreationCacheControl) return;", "if (env_on(\"LONGSHOT_PREPARE_ONLY\")) return;",
                             "pipelines_stamp_ok(head[0])", "thread_stack::thread(", "THREAD_PRIORITY_IDLE", "vkCreatePipelineCache",
                             "driver_cache_only = true", "&cold)", "program_cache_borrow("})
        CHECK_MESSAGE(src_has(check, need), need);
    CHECK(src_has(src_block(draw(), "VkPipeline build_graphics(const Program& p, const NvnState& s, const Targets& at, VkPrimitiveTopology topo, int part, bool* cold) {"),
                  "? pcache : driver_ask_cache"));
    CHECK(src_has(src_block(draw(), "void precompile_run(void (*progress)(size_t done, size_t total)) {"), "predicted_check();"));
    CHECK(src_has(src_block(main_cpp(), "bool started_up() {"), "driver_cache_log(\"at the start\")"));
    CHECK(src_has(predict, "driver_cache_log(\"after the prediction\")"));
}
