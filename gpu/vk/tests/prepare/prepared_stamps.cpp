// The prepare keeps two stamps (vk_draw.cpp PreparedFor, prepared_read/write, prepare_check, cut): what the shaders were translated
// for, and the driver's part (warm_libraries), made from the program cache: a player who switched libraries on, or updated the
// driver, got "0 new, 0 stage libraries"; and the seed's hash, size and time: a seed grown apart from the translator is prepared
// again (4221050d added 19 compute programs), hashed only when its size or time is not the recorded one.
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "check.h"
#include "source_text.h"
#include <chrono>
#include <cstring>
#include "cut/prepared_for.inc"

TEST_CASE("the prepared file's two stamps") {
    TempDir tmp;
    const std::string dir = tmp.path.string(), path = dir + "/longshot_prepared.bin", seed = dir + "/longshot_shaders.bin";
    const auto put = [&](const std::string& to, const void* d, size_t n) {
        FILE* f = fopen(to.c_str(), "wb");
        fwrite(d, 1, n, f);
        fclose(f);
    };
    const auto size_of = [&] { return (long)std::filesystem::file_size(path); };
    PreparedFor p;
    CHECK_MESSAGE(!(prepared_read(path, &p) != 0 || p.warmed), "no file: wanted no record");
    const uint64_t five[5] = {0x1122334455667788ull, 2, 3, 4, 5};   // (a record of before the sixth word)
    put(path, five, 40);
    CHECK_MESSAGE(!(prepared_read(path, &p) != 2 || p.stamp != five[0] || !p.timed || p.warmed), "a record of five words: wanted it whole, and warmed for nothing");
    put(path, five, 8);   // (and one of before the seed was in it)
    CHECK_MESSAGE(!(prepared_read(path, &p) != 1 || p.stamp != five[0] || p.warmed), "the stamp alone: wanted warmed for nothing");
    uint8_t cut[44];
    std::memcpy(cut, five, 40);
    std::memset(cut + 40, 9, 4);
    put(path, cut, 44);
    CHECK_MESSAGE(!(prepared_read(path, &p) != 2 || p.warmed), "a sixth word cut short: wanted warmed for nothing");
    PreparedFor w;
    w.stamp = 0xAAAA, w.seed_hash = 7, w.seed_size = 8, w.seed_time = 9, w.warmed = 0xBBBB;
    prepared_write(path, w);
    uint64_t first = 0;
    FILE* f = fopen(path.c_str(), "rb");
    CHECK_MESSAGE(!(fread(&first, 8, 1, f) != 1 || first != 0xAAAA || size_of() != 48), "the file: wanted 48 bytes, the translator's stamp first");
    fclose(f);
    CHECK_MESSAGE(!(prepared_read(path, &p) != 2 || p.stamp != 0xAAAA || p.seed_hash != 7 || p.seed_size != 8 || p.seed_time != 9 || p.warmed != 0xBBBB), "written and read: wanted every word back");

    const std::string bytes(70000, 's');
    put(seed, bytes.data(), bytes.size());
    const auto hour_ago = std::filesystem::file_time_type::clock::now() - std::chrono::hours(1);
    std::filesystem::last_write_time(seed, hour_ago);
    PreparedFor now;
    double ms = 0;
    std::filesystem::remove(path);
    CHECK_MESSAGE(!(prepare_check(path, seed, 5, &now, &ms) != PrepareWhy::First || now.warmed), "first start: wanted nothing warmed");
    now.warmed = 0xCCCC;
    prepared_write(path, now);
    PreparedFor next;
    CHECK_MESSAGE(!(prepare_check(path, seed, 5, &next, &ms) != PrepareWhy::None || next.warmed != 0xCCCC), "the next start: wanted the warmed stamp handed on");
    put(seed, bytes.data(), bytes.size());
    std::filesystem::last_write_time(seed, hour_ago + std::chrono::seconds(30));
    CHECK_MESSAGE(!(prepare_check(path, seed, 5, &next, &ms) != PrepareWhy::None || ms == 0), "rewritten as it was: wanted it hashed, no prepare");
    CHECK_MESSAGE(!(prepared_read(path, &p) != 2 || p.warmed != 0xCCCC || p.seed_time != next.seed_time), "rewritten as it was: the record written again lost the warmed stamp, or was not written");
    CHECK_MESSAGE(!(prepare_check(path, seed, 6, &next, &ms) != PrepareWhy::Translator || next.warmed), "another translator: wanted nothing warmed");
    const std::string grown = bytes + "more";
    put(seed, grown.data(), grown.size());
    std::filesystem::last_write_time(seed, hour_ago + std::chrono::seconds(60));
    CHECK_MESSAGE(!(prepare_check(path, seed, 5, &next, &ms) != PrepareWhy::Seed || next.warmed != 0xCCCC), "a grown seed: wanted a prepare, and the warmed stamp handed on");
}

static std::string dir, rec, seed;
static void put(const std::string& path, const std::string& bytes) { write_file(path, bytes.data(), bytes.size()); }
static const auto base = std::filesystem::file_time_type::clock::now() - std::chrono::hours(1);
static int tick = 0;
static void stamp_time(std::filesystem::file_time_type t) {
    std::error_code ec;
    std::filesystem::last_write_time(seed, t, ec);
    CHECK_MESSAGE(!ec, "could not set the write time");
}
static void later() { stamp_time(base + std::chrono::seconds(10 * ++tick)); }
static PrepareWhy start(uint64_t stamp, double* hash_ms = nullptr) {
    PreparedFor now;
    double ms = 0;
    const PrepareWhy why = prepare_check(rec, seed, stamp, &now, &ms);
    if (why != PrepareWhy::None) prepared_write(rec, now);
    if (hash_ms) *hash_ms = ms;
    return why;
}
static void want(const char* what, PrepareWhy got, PrepareWhy wanted) { CHECK_MESSAGE((int)got == (int)wanted, what); }
static void old_record(uint64_t stamp) {   // (from before the seed was in it: the translator's stamp alone, 8 bytes)
    FILE* f = fopen(rec.c_str(), "wb");
    fwrite(&stamp, 8, 1, f);
    fclose(f);
}
TEST_CASE("the shaders are prepared again for a new seed or translator, not for the same ones") {
    TempDir tmp;
    dir = tmp.path.string(), rec = dir + "/longshot_prepared.bin", seed = dir + "/longshot_shaders.bin";
    std::string bytes(3 * (1 << 20) + 77, '\0');   // (more than one read, and bytes over the last 32)
    for (size_t i = 0; i < bytes.size(); i++) bytes[i] = (char)(i * 2654435761u >> 13);
    put(seed, bytes);
    later();
#ifdef _WIN32
    FILETIME before, after;
    GetSystemTimeAsFileTime(&before);
    const int64_t clock = file_clock_now();
    GetSystemTimeAsFileTime(&after);
    const auto ticks = [](FILETIME t) {
        ULARGE_INTEGER n; n.LowPart = t.dwLowDateTime; n.HighPart = t.dwHighDateTime;
        return n.QuadPart;
    };
    CHECK_MESSAGE(!(clock < 0 || (uint64_t)clock < ticks(before) || (uint64_t)clock > ticks(after)), "current clock is not in FILETIME ticks");
    HANDLE file = CreateFileA(seed.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    FILETIME written;
    uint64_t size;
    int64_t time;
    CHECK_MESSAGE(!(file == INVALID_HANDLE_VALUE || !GetFileTime(file, nullptr, nullptr, &written) ||
        !seed_file_id(seed, &size, &time) || time < 0 || (uint64_t)time != ticks(written)), "seed time is not in FILETIME ticks");
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
#endif
    double ms = 0;
    want("first start", start(1), PrepareWhy::First);
    want("same seed, same translator", start(1, &ms), PrepareWhy::None);
    CHECK_MESSAGE(!(ms != 0), "same seed: hashed again");
    want("changed translator", start(2), PrepareWhy::Translator);
    want("then the same again", start(2), PrepareWhy::None);
    later();
    want("rewritten as it was", start(2, &ms), PrepareWhy::None);
    CHECK_MESSAGE(!(ms == 0), "rewritten as it was: not hashed");
    want("rewritten, the next start", start(2, &ms), PrepareWhy::None);
    CHECK_MESSAGE(!(ms != 0), "rewritten, the next start: hashed again");
    put(seed, bytes + std::string(4096, 'x'));
    later();
    want("grown seed", start(2), PrepareWhy::Seed);
    want("grown seed, the next start", start(2), PrepareWhy::None);
    std::string changed = bytes + std::string(4096, 'x');
    changed[changed.size() / 2] ^= 1;
    put(seed, changed);
    later();
    want("one byte changed", start(2), PrepareWhy::Seed);
    changed[changed.size() - 3] ^= 1;
    put(seed, changed);
    later();
    want("a tail byte changed", start(2), PrepareWhy::Seed);
    {
        PreparedFor four;
        double unused;
        prepare_check(rec, seed, 2, &four, &unused);
        const uint64_t r[4] = {four.stamp, four.seed_hash, four.seed_size, (uint64_t)four.seed_time};
        FILE* f = fopen(rec.c_str(), "wb");
        fwrite(r, 8, 4, f);
        fclose(f);
    }
    want("four-word record", start(2, &ms), PrepareWhy::None);
    CHECK_MESSAGE(!(ms == 0), "four-word record: the shortcut was taken");
    want("four-word record, the next start", start(2, &ms), PrepareWhy::None);
    CHECK_MESSAGE(!(ms != 0), "four-word record, the next start: hashed again");
    old_record(2);
    want("old record, same translator", start(2), PrepareWhy::Seed);
    want("old record, then", start(2), PrepareWhy::None);
    old_record(2);
    want("old record, changed translator", start(3), PrepareWhy::Translator);
    const auto now = std::filesystem::file_time_type::clock::now();
    put(seed, bytes);
    stamp_time(now);
    want("written just now", start(3), PrepareWhy::Seed);
    want("written just now, the next start", start(3, &ms), PrepareWhy::None);
    CHECK_MESSAGE(!(ms == 0), "written just now: the shortcut was taken");
    std::string close = bytes;
    close[12345] ^= 1;
    put(seed, close);
    stamp_time(now);
    want("rewritten in the same tick", start(3), PrepareWhy::Seed);
    later();
    want("written well before", start(3, &ms), PrepareWhy::None);
    CHECK_MESSAGE(!(ms == 0), "written well before: not hashed");
    want("written well before, the next start", start(3, &ms), PrepareWhy::None);
    CHECK_MESSAGE(!(ms != 0), "written well before, the next start: hashed again");
    stamp_time(std::filesystem::file_time_type::clock::now() - std::chrono::seconds(5));
    want("five seconds old", start(3, &ms), PrepareWhy::None);
    want("five seconds old, the next start", start(3, &ms), PrepareWhy::None);
    CHECK_MESSAGE(!(ms != 0), "five seconds old: hashed again");
#ifdef _WIN32
    {
        PreparedFor had;
        prepare_check(rec, seed, 3, &had, &ms);
        const uint64_t old[5] = {had.stamp, had.seed_hash, had.seed_size,
                                (uint64_t)had.seed_time * 100, (uint64_t)file_clock_now() * 100};
        FILE* f = fopen(rec.c_str(), "wb");
        fwrite(old, 8, 5, f);
        fclose(f);
    }
    want("legacy Windows record", start(3, &ms), PrepareWhy::None);
    CHECK_MESSAGE(!(ms == 0), "legacy Windows record: not rehashed");
    want("legacy Windows record, the next start", start(3, &ms), PrepareWhy::None);
    CHECK_MESSAGE(!(ms != 0), "legacy Windows record: hashed twice");
#endif
    std::filesystem::remove(seed);
    want("no seed, same translator", start(3), PrepareWhy::None);
    want("no seed, changed translator", start(4), PrepareWhy::Translator);
}

TEST_CASE("the driver's part is made from the program cache, alone when it alone is stale") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string shader = read_repo_file("gpu/vk/vk_shader.cpp") + "\n" + read_repo_file("gpu/vk/vk_progcache.cpp");
    const std::string prepare = src_block(draw, "bool prepare_run(");
    CHECK(!src_has(prepare, "build_graphics("));   // (no library built in the translation's loop)
    CHECK(src_count(prepare, "warm_libraries(progress)") == 2);
    const std::string alone = prepare.substr(0, src_at(prepare, "seed_open();\n    if (!programs)"));
    CHECK((src_has(alone, "warm_libraries(progress)") && src_has(alone, "if (prepared_for.warmed == warmed || background) return false;")));
    for (size_t at = 0, k = 0; k < 2; k++) {   // (stopped in the libraries: not written down as warmed)
        at = src_at(prepare, "if (!warm_libraries(progress)) {", at) + 1;
        CHECK(src_at(prepare, "return false;", at) < src_at(prepare, "prepared_for.warmed = warmed;\n", at));
    }
    CHECK((src_count(prepare, "prepared_for.warmed = warmed;\n") == 2 && src_count(prepare, "prepared_for.warmed = 0;\n") == 1));
    const size_t cleared = src_at(prepare, "prepared_for.warmed = 0;\n");
    CHECK(src_at(prepare, "prepared_write(path, prepared_for);", cleared) < src_at(prepare, "if (!warm_libraries(progress)) {", cleared));
    const std::string stamp = src_block(draw, "uint64_t warmed_stamp(");
    for (const char* part : {"program_cache_stamp()", "pipelineCacheUUID", "driverVersion", "libraries", "kWarmRecipe"}) CHECK_MESSAGE(src_has(stamp, part), part);
    const std::string warm = src_block(draw, "bool warm_libraries(");
    for (const char* call : {"program_cache_keys(", "program_cache_borrow(", "pipe_notes_read()", "ub_thread_off();", "prepare_stopped()"})
        CHECK_MESSAGE(src_has(warm, call), call);
    CHECK(!src_has(warm, "program_cache_each("));   // (which reads every record)
    const std::string keys = src_block(shader, "std::vector<uint64_t> program_cache_keys(");
    CHECK((!src_has(keys, "fread(") && src_has(keys, "disk_records") && src_has(keys, "shader_mu")));
    const std::string env = src_block(shader, "uint64_t translator_stamp(");
    CHECK((!src_has(env, "\"RX_VK_GP\"") && src_has(env, "\"RX_VK_GP_\"")));   // (RX_VK_GPL out of the translator's stamp)
    for (const char* need : {"prepare_check(path, seed_path(), program_cache_stamp()", "prepared_write(path, prepared_for)", "why == PrepareWhy::Seed"})
        CHECK_MESSAGE(src_has(prepare, need), need);
    CHECK(!src_has(prepare, "fwrite(&stamp, 8, 1"));   // (not the translator's stamp alone)
}
