// obj_mutex with HOS_MUTEX_GUEST_ID at each value and with each cache, a fresh process each (the switch is read once),
// and read at the first sync object.
#include "self_run_all.h"

extern "C" int obj_guest_id_main(int argc, char** argv);
static int run_case(const char* args) {
    std::string mode = args, first;
    if (mode.find(' ') != std::string::npos) first = mode.substr(mode.find(' ') + 1), mode.resize(mode.find(' '));
    char* argv[] = {(char*)"obj_guest_id", mode.data(), first.data(), nullptr};
    return obj_guest_id_main(first.empty() ? 2 : 3, argv);
}
LS_SELF_MAIN(run_case)

TEST_CASE("HOS_MUTEX_GUEST_ID at each value, with each cache; and at the first object") {
    const std::pair<const char*, int> values[] = {{nullptr, 2}, {"0", 0}, {"off", 0}, {"no", 0}, {"false", 0}, {"1", 1}, {"2", 2},
                                                  {"3", 2}, {"12", 2}, {"on", 2}};
    std::vector<SelfCase> cases;
    auto add = [&](const char* value, int mode, const char* cache, bool first) {
        const std::string c = cache ? cache : "";
        cases.push_back({std::to_string(mode) + (first ? " first-object" : ""),
                         {"HOS_KEEP_DEAD_OBJECTS", "HOS_SYNC_TABLE_LOCK", value ? std::string("HOS_MUTEX_GUEST_ID=") + value : "HOS_MUTEX_GUEST_ID",
                          cache && c != "none" ? "HOS_OBJ_CACHE=" + c : "HOS_OBJ_CACHE", c == "none" ? "HOS_NO_OBJ_CACHE=1" : "HOS_NO_OBJ_CACHE"}});
    };
    for (auto [value, mode] : values)
        for (const char* cache : {(const char*)nullptr, "0", "sets", "none"}) add(value, mode, cache, false);
    for (auto [value, mode] : {std::pair<const char*, int>{"0", 0}, {"2", 2}})
        for (const char* cache : {(const char*)nullptr, "sets"}) add(value, mode, cache, true);
    const auto runs = run_self_all(cases);
    for (size_t i = 0; i < cases.size(); i++) {
        CAPTURE(cases[i].name);
        CAPTURE(cases[i].env[2]);
        CAPTURE(cases[i].env[3]);
        CAPTURE(cases[i].env[4]);
        CHECK_MESSAGE(runs[i].status == 0, runs[i].out);
    }
}
