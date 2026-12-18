// The recorder's wiring by its source text: every vkCmd* and boundary call goes through vk_work.h's macros (the files that
// do not are the known ones), recordings vk_work.h cannot see come after a B_DIRECT boundary, and the places the fixtures
// cannot run (the slot's own calls, Retired around the pool's destroys, the present's source) keep their shape.
#include "src_rules.h"

#include "std_all.h"
#include <cctype>
#include <filesystem>
#include <regex>

namespace fs = std::filesystem;

static std::string blank(const std::string& t, bool strings) {   // (comments, and string literals if asked, as spaces)
    std::string o = t;
    for (size_t i = 0; i < o.size(); i++) {
        if (o[i] == '/' && i + 1 < o.size() && (o[i + 1] == '/' || o[i + 1] == '*')) {
            const bool line = o[i + 1] == '/';
            const size_t end = line ? o.find('\n', i) : o.find("*/", i + 2);
            const size_t stop = end == std::string::npos ? o.size() : end + (line ? 0 : 2);
            for (size_t j = i; j < stop; j++)
                if (o[j] != '\n') o[j] = ' ';
            i = stop - 1;
        } else if (o[i] == '"' || o[i] == '\'') {
            size_t j = i + 1;
            for (; j < o.size() && o[j] != o[i] && o[j] != '\n'; j++)
                if (o[j] == '\\') j++;
            if (strings && o[i] == '"')
                for (size_t k = i + 1; k < j && k < o.size(); k++) o[k] = ' ';
            i = j;
        }
    }
    return o;
}
static std::string squash(const std::string& t) {
    std::string o;
    for (char c : t)
        if (!std::isspace((unsigned char)c)) o += c;
    return o;
}
static bool word(char c) { return std::isalnum((unsigned char)c) || c == '_'; }
static std::set<std::string> calls(const std::string& code, bool (*pick)(const std::string&)) {   // (identifiers called)
    std::set<std::string> out;
    for (size_t i = 0; i < code.size();) {
        if (!word(code[i]) || (i && word(code[i - 1]))) {
            i++;
            continue;
        }
        size_t j = i;
        while (j < code.size() && word(code[j])) j++;
        size_t k = j;
        while (k < code.size() && std::isspace((unsigned char)code[k])) k++;
        if (k < code.size() && code[k] == '(' && pick(code.substr(i, j - i))) out.insert(code.substr(i, j - i));
        i = j;
    }
    return out;
}
static bool starts(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
static bool is_cmd(const std::string& n) { return starts(n, "vkCmd"); }
static bool is_boundary(const std::string& n) {
    for (const char* p : {"vkBegin", "vkEnd", "vkReset", "vkQueue", "vkWait", "vkDestroy", "vkFree", "vmaDestroy", "vmaFree", "vmaInvalidate"})
        if (starts(n, p)) return true;
    for (const char* e : {"vkDeviceWaitIdle", "vkGetQueryPoolResults", "vkGetQueueCheckpointDataNV", "vkGetDeviceFaultInfoEXT",
                          "vkGetSemaphoreCounterValue", "vkAcquireNextImageKHR"})
        if (n == e) return true;
    return false;
}
static std::vector<std::string> listed(const std::string& text, const char* head, const char* tags) {   // (X(name) of a list macro)
    const size_t at = src_at(text, head), end = text.find("\n\n", at);
    const std::string body = text.substr(at, end - at);
    std::vector<std::string> out;
    for (size_t i = body.find('('); i != std::string::npos; i = body.find('(', i + 1))
        if (i && std::strchr(tags, body[i - 1]) && (i < 2 || !word(body[i - 2]))) out.push_back(body.substr(i + 1, body.find(')', i) - i - 1));
    return out;
}
static std::vector<fs::path> files(const char* dir, std::initializer_list<const char*> exts) {
    std::vector<fs::path> out;
    for (const auto& e : fs::directory_iterator(repo_path(dir)))
        for (const char* x : exts)
            if (e.path().extension() == x) out.push_back(e.path());
    std::sort(out.begin(), out.end());
    return out;
}
static std::string read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

TEST_CASE("vk_work.h routes every packed call and drains before every boundary") {
    const std::string rec = read_repo_file("gpu/vk/vk_recorder.h"), work = blank(read_repo_file("gpu/vk/vk_work.h"), false);
    const std::vector<std::string> packed = listed(rec, "#define RX_REC_CALLS(V, A)", "VA");
    std::map<std::string, std::string> macros, bmacros;   // (name: its body)
    std::istringstream lines(work);
    for (std::string l; std::getline(lines, l);) {
        if (!starts(l, "#define vk") && !starts(l, "#define vma")) continue;
        const size_t open = l.find("(...) ");
        if (open == std::string::npos) continue;
        const std::string n = l.substr(8, open - 8), body = l.substr(l.find_first_not_of(' ', open + 6));
        (is_cmd(n) ? macros : bmacros)[n] = body.substr(0, body.find_last_not_of(" \t") + 1);
    }
    CHECK(packed.size() == std::set<std::string>(packed.begin(), packed.end()).size());
    CHECK(macros.size() == packed.size());
    for (const std::string& f : packed) {
        CAPTURE(f);
        REQUIRE(macros.count(f));
        CHECK(src_has(macros[f], "::mkwvk::rec::rx_" + f + "(__VA_ARGS__)"));
        CHECK(!src_has(macros[f], "::vkx::"));
        const bool generated = std::regex_search(rec, std::regex("\\bV\\(" + f + "\\)"));
        CHECK((generated || (src_has(rec, "RX_REC_PACKER void pk_" + f + "(") &&
                             src_has(rec, "auto& rx_" + f + " = Route<::vkx::" + f + ", pk_" + f + ">::call;"))));
    }
    const std::map<std::string, std::string> timed = {{"vkWaitForFences", "fences"}, {"vkWaitSemaphores", "timeline"},
                                                      {"vkQueueWaitIdle", "idle"}, {"vkDeviceWaitIdle", "idle"}, {"vkGetQueryPoolResults", "queries"}};
    std::vector<std::string> bounds;
    for (const std::string kind : {"K", "M"})
        for (const std::string& f : listed(rec, "#define RX_REC_BOUNDARIES(K, M)", kind.c_str())) {
            bounds.push_back(f);
            CAPTURE(f);
            const std::string q = kind == "K" ? "::vkx::" : "::", mask = f == "vkGetQueryPoolResults" ? ", VK_QUERY_RESULT_WAIT_BIT" : "";
            const std::string call = timed.count(f) ? "::mkwvk::gpu_wait_stats::" + timed.at(f) + "(" + q + f + mask + ", __VA_ARGS__)"
                                                    : q + f + "(__VA_ARGS__)";
            CHECK(bmacros[f] == "(::mkwvk::rec::boundary(::mkwvk::rec::B_" + f + "), " + call + ")");
        }
    CHECK(bmacros.size() == bounds.size());

    // (the files that call vkCmd* or a boundary without vk_work.h, and why that is right)
    const std::set<std::string> unwrapped_ok = {"vk_coopmat.cpp", "vk_headset.cpp", "vk_paint.cpp", "vk_pcie_link.cpp"};
    const std::set<std::string> unbounded_ok = {"vk_coopmat.cpp", "vk_pcie_link.cpp", "vk_main.cpp", "vk_shader.cpp", "vk_progcache.cpp",
                                                "vk_headset.cpp", "vk_paint.cpp"};
    const std::set<std::string> packed_set(packed.begin(), packed.end()), bound_set(bounds.begin(), bounds.end());
    for (const fs::path& p : files("gpu/vk", {".cpp", ".h"})) {
        const std::string name = p.filename().string();
        if (name == "vk_recorder.h" || name == "vk_work.h" || name == "vk_loader.h") continue;
        CAPTURE(name);
        const std::string code = blank(read(p), false), bare = blank(code, true);
        const std::set<std::string> used = calls(bare, is_cmd), bused = calls(bare, is_boundary);
        if (p.extension() == ".h") {   // (a header's calls would be routed or not by its includer: none make any)
            CHECK(used.empty());
            CHECK(bused.empty());
        } else if (src_has(code, "#include \"vk_work.h\"")) {
            for (const std::string& c : used) CHECK_MESSAGE(packed_set.count(c), c, " is not routed through the recorder");
            for (const std::string& c : bused) CHECK_MESSAGE(bound_set.count(c), c, " is not in RX_REC_BOUNDARIES");
            CHECK(code.rfind("#include \"vk_work.h\"") == code.rfind("#include"));   // (its last include)
        } else {
            if (!used.empty()) CHECK_MESSAGE(unwrapped_ok.count(name), "vkCmd* without vk_work.h: ", *used.begin());
            if (!bused.empty()) CHECK_MESSAGE(unbounded_ok.count(name), "a boundary without vk_work.h: ", *bused.begin());
        }
    }
}

TEST_CASE("the ray tracing scene's capture waits for the recorder no more than its begin and end calls do") {
    const std::string scene = blank(read_repo_file("gpu/vk/vk_rt_scene.cpp"), false);
    for (const auto& [marker, call] : {std::pair{"bool scene_xfb_begin(VkCommandBuffer cmd) {", "xfb_capture_begin(cmd, M.xfb,"},
                                       std::pair{"void scene_xfb_end(VkCommandBuffer cmd) {", "xfb_capture_end(cmd);"}}) {
        CAPTURE(marker);
        const std::string body = src_block(scene, marker);
        CHECK(src_has(body, call));
        CHECK_MESSAGE(body.find("boundary(") == std::string::npos, "a wait for the recorder around the scene's capture");
    }
}

static const char* const kDirect = "::mkwvk::rec::boundary(::mkwvk::rec::B_DIRECT);";
static const std::string kUi = R"(\bui\s*::\s*record(?:_to|_capture)?\s*\()";
static const std::string kNgx = R"(\b(?:NGX_(?:VULKAN_\w+_EXT|VK_\w+_DLSSG)|NVSDK_NGX_VULKAN_(?:CreateFeature|EvaluateFeature))\s*\()"
                                R"(|\bd\s*\.\s*(?:create|evaluate)\s*\(\s*d\s*\.\s*model_(?:create|evaluate)\b)";
static const std::string kFfx = R"(\bl\s*\.\s*dispatch\s*\()", kXess = R"(\bl\s*\.\s*execute\s*\()";
static const std::string kRt = R"((?:^|[^\w.>:])(?:as_build|mm_build)\s*\()";
/// recordings by code vk_work.h does not see, each with B_DIRECT as the statement just before (comments do not count)
static int direct_sites(const std::string& file, const std::string& pattern) {
    std::string code = blank(read_repo_file(file), false);
#if LS_MUTANT == 1
    if (const size_t at = code.find(kDirect); at != std::string::npos) code.erase(at, std::strlen(kDirect));
#endif
    int n = 0;
    const std::regex re(pattern);
    for (auto m = std::sregex_iterator(code.begin(), code.end(), re); m != std::sregex_iterator(); ++m, n++) {
        size_t at = (size_t)m->position();
        while (!word(code[at])) at++;
        long cut = -1;
        for (const char c : {';', '{', '}'})
            if (const size_t i = code.rfind(c, at); i != std::string::npos) cut = std::max(cut, (long)i);
        const std::string before = squash(code.substr(0, (size_t)(cut + 1)));
        CHECK_MESSAGE(before.size() >= std::strlen(kDirect), file, ": a recording at ", at);
        if (before.size() >= std::strlen(kDirect))
            CHECK_MESSAGE(before.compare(before.size() - std::strlen(kDirect), std::string::npos, kDirect) == 0, file,
                          ": a direct recording without boundary(B_DIRECT) just before, at ", at);
    }
    return n;
}

TEST_CASE("recordings vk_work.h cannot see come after a B_DIRECT boundary, and each is known") {
    int ui = 0;
    for (const char* f : {"gpu/vk/settings/settings.cpp", "gpu/vk/settings/caps.cpp", "gpu/vk/settings/actions.cpp",
                          "gpu/vk/settings/tick.cpp", "gpu/vk/settings/bug_report.cpp", "gpu/vk/vk_stats.cpp", "gpu/vk/vk_startup.cpp",
                          "gpu/vk/vk_drs.cpp", "gpu/vk/vk_auto.cpp"})
        ui += direct_sites(f, kUi);
    CHECK(ui > 0);   // (the painter's: vk_paint.cpp's calls are direct)
    CHECK(direct_sites("gpu/vk/vk_dlss.cpp", kNgx) > 0);
    CHECK(direct_sites("gpu/vk/vk_fsr4.cpp", kFfx) > 0);
    CHECK(direct_sites("gpu/vk/vk_xess.cpp", kXess) > 0);
    CHECK(direct_sites("gpu/vk/vk_rt_scene.cpp", kRt) > 0);
    // (a note_work() written by hand marks commands vk_work.h did not see: each follows a recording this check knows)
    const std::regex opaque(kUi + "|" + kNgx + "|" + kFfx + "|" + kXess + "|" + kRt + R"(|\bnr_(?:create|evaluate)_feature\s*\()");
    for (const fs::path& p : files("gpu/vk", {".cpp"})) {
        std::string code = blank(read(p), false);
#if LS_MUTANT == 2
        if (p.filename() == "vk_draw.cpp") code += "\nvoid f() { some_sdk_record(cmd); note_work(); }\n";
#endif
        for (const char* n : {"note_work", "note_other_work"})
            for (size_t at = code.find(n); at != std::string::npos; at = code.find(n, at + 1)) {
                const auto back = [&](size_t i) {
                    while (i && std::isspace((unsigned char)code[i - 1])) i--;
                    return i;
                };
                size_t from = at;   // (with its ::mkwvk:: if it has one)
                if (const size_t i = back(at); i >= 2 && !code.compare(i - 2, 2, "::"))
                    if (const size_t j = back(i - 2); j >= 5 && !code.compare(j - 5, 5, "mkwvk"))
                        if (const size_t k = back(j - 5); k >= 2 && !code.compare(k - 2, 2, "::")) from = k - 2;
                if (from && (word(code[from - 1]) || code[from - 1] == ':')) continue;
                if (squash(code.substr(at + std::strlen(n), 8)).rfind("();", 0) != 0) continue;
                const std::string window = code.substr(from > 600 ? from - 600 : 0, std::min<size_t>(from, 600));
                CHECK_MESSAGE(std::regex_search(window, opaque), p.filename().string(), ": note_work() after a recording this check does not know");
            }
    }
}
