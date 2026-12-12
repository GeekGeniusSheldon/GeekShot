// The Insert menu's Bug report, the game's part (vk_bug_report.cpp, compiled whole with stand-ins for the renderer's
// picture and the builder's MkwVkHost.builder_bug_report): only the version, GPU and driver, settings changed and the
// picture go to the builder; a late picture is removed; one report at a time; the builder's refusal is what the menu
// shows. Then the wiring: the row, the press, the picture asked of shot_ask, the map line, the issue form's fields.
#include "gpu/vk/vk_bug_report.h"
#include "check.h"
#include "source_text.h"
#include <filesystem>
#include <regex>
#include "std_all.h"
using namespace mkwvk::bug_report;
static std::vector<std::string> said;
static void say(const char* line) { said.push_back(line); }
static std::thread painter;
static std::string asked_path;
static bool ask(const char* path, uint64_t ticket) {   // (vk_replay.cpp's part: the PNG of a later present, on a thread)
    asked_path = path;
    painter = std::thread([p = std::string(path), ticket] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (FILE* f = std::fopen(p.c_str(), "wb")) std::fputs("\x89PNG\r\n\x1a\nstand-in", f), std::fclose(f);
        picture_written(ticket, true);
    });
    return true;
}
static std::string late_path;
static uint64_t late_ticket;
static bool ask_late(const char* path, uint64_t ticket) { late_path = path, late_ticket = ticket; return true; }
static std::string sent_version, sent_gpu, sent_options, sent_picture;
static int answer = 1;
static int send(const char* version, const char* gpu, const char* options, const void* picture, size_t size, char* dir, size_t cap) {
    sent_version = version, sent_gpu = gpu, sent_options = options;
    sent_picture = picture ? std::string((const char*)picture, size) : std::string();
    std::snprintf(dir, cap, "%s", answer == 1 ? "bug-reports/2026-11-29_22-41-05" : "the folder could not be made");
    return answer;
}
static std::atomic<bool> held{true};
static bool ask_held(const char*, uint64_t) {   // (no frame comes: the report goes without a picture)
    while (held.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return false;
}
static bool gone(const std::string& p) { FILE* f = std::fopen(p.c_str(), "rb"); if (f) std::fclose(f); return !f; }

TEST_CASE("the game sends its version, GPU, settings changed and picture; the builder writes the report") {
    TempDir tmp;   // (the picture's temp folder: none left in it after)
    ScopedEnv t1("TMPDIR", tmp.path.string().c_str()), t2("TEMP", tmp.path.string().c_str()), t3("TMP", tmp.path.string().c_str());
    Inputs in;
    in.version = "v3.1.0";
    in.gpu = "NVIDIA GeForce RTX 4090, NVIDIA 580.95.05";
    in.options = "Upscaler: NVIDIA DLSS (default: Game's)\n";
    in.log = say;
    in.send = send;
    in.picture_wait_ms = 30000;   // (a picture ends the wait as soon as it is written)
    in.ask_picture = ask;
    CHECK(write(in) == "bug-reports/2026-11-29_22-41-05");
    if (painter.joinable()) painter.join();
    CHECK((sent_version == "v3.1.0" && sent_gpu == in.gpu && sent_options == in.options));
    CHECK(sent_picture == std::string("\x89PNG\r\n\x1a\nstand-in"));
    CHECK(gone(asked_path));   // (the picture's file removed once its bytes went)
    CHECK(asked_path.find("longshot-bug-report-") != std::string::npos);

    in.picture_wait_ms = 300;
    in.ask_picture = ask_late;
    CHECK((!write(in).empty() && sent_picture.empty()));   // (no frame in time: sent without a picture)
    if (FILE* f = std::fopen(late_path.c_str(), "wb")) std::fputs("late", f), std::fclose(f);
    picture_written(late_ticket, true);
    CHECK(gone(late_path));   // (and the late one removed)

    answer = 0;
    in.ask_picture = nullptr;
    CHECK(write(in).empty());
    answer = 1;
    in.send = nullptr;   // (no builder: the menu says why)
    CHECK(write(in).empty());

    in.send = send;
    in.ask_picture = ask_held;
    CHECK(start(in));
    CHECK(state() == kSaving);
    CHECK(!start(in));   // (one at a time)
    held = false;
    for (int i = 0; i < 3000 && state() == kSaving; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK((state() == kSaved && shown() == "bug-reports/2026-11-29_22-41-05"));
    answer = 0;
    CHECK(start(in));
    for (int i = 0; i < 3000 && state() == kSaving; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK((state() == kFailed && shown() == "the folder could not be made"));
    const auto logged = [](const char* line) { return std::any_of(said.begin(), said.end(), [&](const std::string& s) { return s.find(line) != std::string::npos; }); };
    CHECK_MESSAGE(logged("menu: bug report written to bug-reports/2026-11-29_22-41-05, with its picture"), "the written report's line");
    CHECK_MESSAGE(logged("menu: bug report not written: the game was not started by Longshot"), "no builder's line");
    for (const auto& e : std::filesystem::directory_iterator(tmp.path))
        CHECK_MESSAGE(e.path().filename().string().rfind("longshot-bug-report-", 0) != 0, "a picture left in the temp folder");
    CHECK_MESSAGE(std::regex_search(system_text(), std::regex(R"(.+\(\d+ threads\))")), "the system text: ", system_text());
}

namespace {
std::string until(const std::string& text, const std::string& end) { return text.substr(0, text.find(end)); }
std::vector<std::string> all(const std::string& text, const std::string& pattern) {
    std::vector<std::string> out;
    const std::regex r(pattern);
    for (auto it = std::sregex_iterator(text.begin(), text.end(), r); it != std::sregex_iterator(); ++it) out.push_back((*it)[1].str());
    return out;
}
}  // namespace

TEST_CASE("the Bug report's wiring: the press, the picture, the map line, the switches and the issue form") {
    const std::string menu = [] {
        std::string s;
        for (const char* f : {"settings/settings.cpp", "settings/caps.cpp", "settings/actions.cpp", "settings/tick.cpp",
                              "settings/bug_report.cpp", "vk_stats.cpp", "vk_startup.cpp", "vk_drs.cpp", "vk_auto.cpp"})
            s += read_repo_file(std::string("gpu/vk/") + f) + "\n";
        return s;
    }();
    const std::string save = until(menu.substr(src_at(menu, "void bug_report_save() {")), "\n}\n");
    // (the changed settings are the game's, every mod's: longshot-game menu.rs changed_text)
    for (const char* call : {"device_report_text()", "host->game_settings_changed(changed, sizeof changed);",
                             "in.send = host->builder_bug_report;", "bug_report::start("})
        CHECK_MESSAGE(src_has(save, call), "bug_report_save does not call ", call);
    CHECK_MESSAGE((!src_has(save, "fill_here") && !src_has(save, "game_dir")), "the game gathers what the builder does (this PC, the logs)");
    const std::string picture = until(menu.substr(src_at(menu, "bool bug_report_picture(const char* path, uint64_t ticket) {")), "\n}\n");
    CHECK_MESSAGE((src_has(save, "in.ask_picture = bug_report_picture;") && src_has(picture, "shot_ask_next(path,") &&
                   src_has(picture, "bug_report::picture_written(")),
                  "the report's picture is not asked of shot_ask_next");
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp");
    const std::string next = replay.substr(src_at(replay, "int shot_ask_next("));
    CHECK_MESSAGE(src_has(until(next, "\n"), "return shot_ask(path, -1, done, ctx);"), "shot_ask_next does not ask for the next present");
    const std::string request = src_block(replay, "int shot_ask(const char* path,");
    const std::string enqueue = src_block(replay, "int shot_ask_of(const char* path,");
    CHECK_MESSAGE((src_has(request, "return shot_ask_of(path, after, done, ctx, false);") && src_has(enqueue, "ShotPairDone pair_done = nullptr") &&
                   src_has(enqueue, "shot_asks.push_back({path, after, done, ctx, full, pair_done});")),
                  "the bug report must continue to request an ordinary clean shot");
    const std::string record = src_block(replay, "void shot_ask_record(");
    const std::string pair = src_block(record, "if (a.pair_done) {");
    std::string rest = record;
    rest.erase(rest.find(pair), pair.size());
    CHECK_MESSAGE((src_has(record, "blit_crop(cmd, src, sw, sh, crop, ask_image,") && !src_has(replay, "ReportShot") &&
                   src_at(record, "vkCmdCopyImageToBuffer(cmd, ask_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ask_buf,") < record.find(pair) &&
                   src_has(pair, "record_test_capture(cmd, ask_image, ask_view, w, h)") && !src_has(rest, "record_test_capture")),
                  "the clean image must be copied before any HUD, and only a paired request may draw the HUD");
    // (the switches the report lists are the names longshot_env.txt takes: the builder's env_line's prefixes)
    std::smatch m;
    const std::string line_rs = read_repo_file("builder/crates/build-core/src/env_line.rs");
    REQUIRE(std::regex_search(line_rs, m, std::regex(R"(let ours = \[([^\]]*)\])")));
    const auto allowed = all(m[1].str(), R"rx("([A-Z]+_)")rx");
    const std::string report = read_repo_file("builder/crates/build-driver/src/bug_report.rs");
    REQUIRE(std::regex_search(report, m, std::regex(R"(const PREFIXES: \[&str; \d+\] = \[([^\]]*)\])")));
    CHECK_MESSAGE(all(m[1].str(), R"rx("([A-Z]+_)")rx") == allowed, "the report lists switches by other prefixes than longshot_env.txt takes");
    // (every field the link fills is one of the game problem form's, by the name Forgejo reads: field:<id>)
    const std::string form = read_repo_file(".forgejo/ISSUE_TEMPLATE/1-game-problem.yml");
    CHECK_MESSAGE(!std::filesystem::exists(repo_path(".github/ISSUE_TEMPLATE")), "the GitHub issue forms are back beside Forgejo's");
    for (const char* label : {"Longshot version", "Where in the game", "Graphics card and driver version", "CPU, RAM and operating system",
                              "Changes from the defaults", "longshot_log.txt", "Screenshots or video"})
        CHECK_MESSAGE(src_has(form, std::string("label: ") + label + "\n"), "the issue form has no field ", label);
    auto filled = all(report, R"(&field:([a-z]+)=)");
    std::sort(filled.begin(), filled.end());
    CHECK(filled == std::vector<std::string>{"gpu", "settings", "system", "version", "where"});
    CHECK_MESSAGE(!std::regex_search(report, std::regex(R"rx([{}"]&[a-z]+=)rx")) , "the link has a part Forgejo does not fill a field from");
    for (const auto& field : filled) CHECK_MESSAGE(src_has(form, "id: " + field + "\n"), "the issue form has no field id ", field);
    const std::string game = read_repo_file("gpu/vk/vk_bug_report.cpp");
    for (const char* gone : {"copy_log", "fill_here", "bug-reports", "longshot_redact", "environ"})
        CHECK_MESSAGE(!src_has(game, gone), "the game still does the builder's part: ", gone);
}
