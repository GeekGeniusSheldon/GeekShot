// The sync objects' lookup cache, each mode and size in a fresh process (HOS_OBJ_CACHE is read once); and obj_is reads
// an object's identity in one load (the reuse mode sees only atomic loads, so a split read is checked here, on the text).
#include "self_run.h"
#include "source_text.h"
#include <regex>

extern "C" int obj_cache_main(const char* mode);
static int run_case(const char* mode) { return obj_cache_main(mode); }
LS_SELF_MAIN(run_case)

TEST_CASE("each mode with its HOS_OBJ_CACHE") {
    const std::pair<const char*, const char*> runs[] = {{"entries", nullptr}, {"check", nullptr}, {"check", "0"}, {"check", "256"},
        {"check", "sets"}, {"reuse", "sets"}, {"reuse", nullptr}, {"reuse", "0"}, {"reuse", "off"}, {"churn", "sets"}, {"fiber", "sets"}};
    ScopedEnv k("HOS_KEEP_DEAD_OBJECTS", nullptr), l("HOS_SYNC_TABLE_LOCK", nullptr), g("HOS_MUTEX_GUEST_ID", nullptr);
    for (auto [mode, value] : runs) {
        CAPTURE(mode);
        CAPTURE(value ? value : "unset");
        const bool off = value && std::string(value) == "off";
        ScopedEnv size("HOS_OBJ_CACHE", off ? nullptr : value), none("HOS_NO_OBJ_CACHE", off ? "1" : nullptr);
        const SelfRun r = run_self(mode);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

static bool identity_read_once(const std::string& body) {
    const std::string code = std::regex_replace(body, std::regex(R"(/\*[^*]*\*+(?:[^/*][^*]*\*+)*/)"), " ");
    std::vector<std::string> loads;
    const std::regex load(R"(__atomic_load_n\(([^,]+),)");
    for (std::sregex_iterator m(code.begin(), code.end(), load), e; m != e; ++m) loads.push_back((*m)[1]);
    return loads == std::vector<std::string>{"&o->ident"} && !std::regex_search(code, std::regex(R"(o->(key|kind)\b)"));
}

TEST_CASE("obj_is reads the identity in one load; obj() and obj_nockpt take the cache") {
    const std::string src = read_repo_file("host/nn_os_sync.c");
    const std::string head = "static inline int obj_is(Obj *o, uint64_t key, int kind) {";
    CHECK(identity_read_once(src_block(src, head)));
    CHECK(!identity_read_once(head + "\n    return __atomic_load_n(&o->kind, __ATOMIC_ACQUIRE) == kind && o->key == key;\n}"));
    CHECK(src_has(src_block(src, "static Obj *obj(uint64_t key, int kind) {"), "obj_cache_flush()"));
    const std::string nock = src_block(src, "static Obj *obj_nockpt(uint64_t key, int kind) {");
    CHECK((src_has(nock, "obj_lookup_cached(key, kind, mode)") && src_has(nock, "obj_cache_mode_read()")));
    CHECK(src_has(src_block(src, "static __attribute__((noinline, cold)) int obj_cache_mode_first(void) {"), "getenv(\"HOS_OBJ_CACHE\")"));
}
