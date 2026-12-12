// The renderer's built-in shaders from disk (gpu/vk/vk_builtin_spv.cpp, built in): with RX_VK_SHADER_DIR set,
// <folder>/<name>.spv when it is SPIR-V, the compiled-in words otherwise; unset, the compiled-in words with no file looked
// for. The switch is read once: a process a case. And every compiled-in array in gpu/vk goes through the lookup, and the
// switch cannot come from the shared longshot_env.txt.
#include "self_run.h"
#include "source_text.h"

#include "std_all.h"
#include <filesystem>
#include <regex>
#include <sstream>
#include "gpu/vk/vk_builtin_spv.h"

namespace mkwvk {
void logf(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::printf("log: ");
    std::vprintf(fmt, a);
    std::printf("\n");
    va_end(a);
}
}  // namespace mkwvk
const uint32_t CLEAR_VERT_SPV[] = {0x07230203u, 0x00010000u, 0u, 1u, 0u, 0xc0ffeeu};

static int run_case(const char*) {
    const mkwvk::BuiltinSpv a = BUILTIN_SPV(CLEAR_VERT_SPV), b = BUILTIN_SPV(CLEAR_VERT_SPV);
    std::printf("from %s, %zu bytes, word 5 %x, kept %d\n", a.code == CLEAR_VERT_SPV ? "compiled-in" : "file", a.size,
                (unsigned)(a.size >= 24 ? a.code[5] : 0), a.code == b.code && a.size == b.size);
    return 0;
}

static void put_words(const std::string& path, std::vector<uint32_t> w, size_t extra = 0) {
    std::string bytes;
    for (uint32_t x : w)
        for (int i = 0; i < 4; i++) bytes += char((x >> (8 * i)) & 0xff);
    bytes.append(extra, '\0');
    write_file(path, bytes.data(), bytes.size());
}

TEST_CASE("a built-in shader from RX_VK_SHADER_DIR when it is SPIR-V, else the compiled-in words") {
    TempDir tmp;
    const std::string shaders = tmp / "my shaders";   // (a space in the folder's name)
    std::filesystem::create_directories(shaders);
    const std::string file = shaders + "/clear_vert.spv";
    struct Case { const char* name; const char* dir; std::vector<uint32_t> words; size_t extra; const char* want; const char* log; };
    const std::string compiled = "from compiled-in, 24 bytes, word 5 c0ffee, kept 1";
    const Case cases[] = {
        {"unset", nullptr, {}, 0, "from compiled-in, 24 bytes, word 5 c0ffee, kept 1", nullptr},
        {"no file", "dir", {}, 0, "from compiled-in, 24 bytes, word 5 c0ffee, kept 1", nullptr},
        {"a SPIR-V file", "dir", {0x07230203, 0x00010300, 0, 1, 0, 0xbeef, 7}, 0, "from file, 28 bytes, word 5 beef, kept 1", "from"},
        {"a file cut short", "dir", {0x07230203, 0x00010300, 0, 1, 0, 0xbeef}, 2, "from compiled-in, 24 bytes, word 5 c0ffee, kept 1",
         "not a whole number"},
        {"not SPIR-V", "dir", {0x03022307, 0x00010300, 0, 1, 0, 0xbeef}, 0, "from compiled-in, 24 bytes, word 5 c0ffee, kept 1", "not SPIR-V"},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        if (!c.words.empty()) put_words(file, c.words, c.extra);
        ScopedEnv dir("RX_VK_SHADER_DIR", c.dir ? shaders.c_str() : nullptr);
        const SelfRun r = run_self("lookup");
        CAPTURE(r.out);
        REQUIRE(r.status == 0);
        std::vector<std::string> lines, logs;
        std::stringstream s(r.out);
        for (std::string l; std::getline(s, l);) {
            lines.push_back(l);
            if (l.rfind("log: ", 0) == 0) logs.push_back(l);
        }
        REQUIRE(!lines.empty());
        CHECK(lines.back() == c.want);
        if (!c.log) {
            CHECK(logs.empty());
        } else {   // (one line: the second lookup is kept, not logged again)
            REQUIRE(logs.size() == 1u);
            CHECK(src_has(logs[0], c.log));
            CHECK(src_has(logs[0], "clear_vert"));
        }
    }
}

TEST_CASE("every compiled-in array of gpu/vk goes through builtin_spv") {
    std::set<std::string> arrays, used;
    const std::regex array_decl("\\b([A-Z0-9_]+_SPV)\\s*\\[\\]");
    for (const char* folder : {"gpu/vk/shaders", "gpu/vk/host_shaders"})
        for (const auto& e : std::filesystem::directory_iterator(repo_path(folder))) {
            const std::string name = e.path().filename().string();
            if (name.size() < 6 || name.substr(name.size() - 6) != "_spv.h") continue;
            const std::string text = read_file(e.path().string());
            for (auto it = std::sregex_iterator(text.begin(), text.end(), array_decl); it != std::sregex_iterator(); ++it)
                arrays.insert((*it)[1]);
        }
    CHECK(arrays.size() >= 40u);
    const std::regex through("\\bBUILTIN_SPV(?:_ARGS)?\\(([A-Z0-9_]+_SPV)\\)"), pass("^\\s*PASS\\(\"[^\"]*\",\\s*([A-Z0-9_]+_SPV),"),
        word("\\b([A-Z0-9_]+_SPV)\\b");
    for (const auto& e : std::filesystem::directory_iterator(repo_path("gpu/vk"))) {
        if (e.path().extension() != ".cpp" || e.path().filename() == "vk_builtin_spv.cpp") continue;   // (the lookup itself)
        std::stringstream lines(read_file(e.path().string()));
        std::set<std::string> bare;
        for (std::string line; std::getline(lines, line);) {
            if (line.rfind("#include ", 0) == 0) continue;
            for (auto it = std::sregex_iterator(line.begin(), line.end(), through); it != std::sregex_iterator(); ++it) used.insert((*it)[1]);
            line = std::regex_replace(line, through, "");
            std::smatch m;
            if (std::regex_search(line, m, pass)) used.insert(m[1]), line = std::regex_replace(line, pass, "");   // (the FSR 3 tables)
            for (auto it = std::sregex_iterator(line.begin(), line.end(), word); it != std::sregex_iterator(); ++it)
                if (arrays.count((*it)[1])) bare.insert((*it)[1]);
        }
        CAPTURE(e.path().filename().string());
        for (const auto& b : bare) CHECK_MESSAGE(false, "used without builtin_spv (RX_VK_SHADER_DIR would not reach it): ", b);
    }
    for (const char* name : {"vk_fsr3.cpp", "vk_fsr3fi.cpp"}) {
        CAPTURE(name);
        const std::string text = read_repo_file(std::string("gpu/vk/") + name);
        CHECK(src_has(text, "#spv}"));
        CHECK(src_has(text, "builtin_spv(info.spv_name, info.spv, info.spv_bytes)"));
        CHECK(!src_has(text, "mi.pCode = info.spv;"));
    }
}

TEST_CASE("RX_VK_SHADER_DIR is not taken from longshot_env.txt, which players pass between them") {
    const std::string own = read_repo_file("builder/crates/build-core/src/env_own.rs");
    const size_t at = src_at(own, "pub const PATH_TAILS");
    REQUIRE(at != std::string::npos);
    CHECK(src_has(own.substr(at, own.find("];", at) - at), "\"_DIR\""));
    CHECK(src_has(read_repo_file("builder/crates/build-core/src/env_line.rs"), "if crate::env_own::names_path(name) {"));
}

LS_SELF_MAIN(run_case)
