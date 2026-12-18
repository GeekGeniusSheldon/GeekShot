// Input recordings (issue 1113): the format (movie_format.c), then the glue (movie_glue.c, host/input_movie.c) a process
// a scenario: a recording, its replay against a player who does something else, drifts and their correction, loads,
// the Debug tools, run-time starts, routes, above 60 fps, two reads a frame; and the wiring of its callers.
#include "self_run.h"
#include "src_rules.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

extern "C" int movie_format_main(void);
extern "C" int movie_glue_main(int argc, char** argv);

static int run_case(const char* frames) {
    char exe[] = "glue", arg[16];
    std::snprintf(arg, sizeof arg, "%s", frames);
    char* argv[] = {exe, arg, nullptr};
    return movie_glue_main(2, argv);
}
LS_SELF_MAIN(run_case)

namespace {
using Env = std::map<std::string, std::string>;
using Row = std::vector<std::string>;
struct Out {
    std::map<std::string, std::map<int, Row>> k;   // (READ2's key: frame * 16 + read)
    std::vector<Row> menu;
    std::vector<std::string> logs;
    Row at(const char* kind, int fr) { return k[kind].count(fr) ? k[kind][fr] : Row{"<none>"}; }
    bool log(const std::string& s) const {
        for (const auto& l : logs) if (l.find(s) != std::string::npos) return true;
        return false;
    }
    int logs_with(const std::string& s) const {
        int n = 0;
        for (const auto& l : logs) n += l.find(s) != std::string::npos;
        return n;
    }
};
Row words(const std::string& s) {
    Row r;
    std::stringstream ss(s);
    for (std::string w; ss >> w;) r.push_back(w);
    return r;
}

Out run(const Env& env, int frames = 150) {
    static const char* names[] = {"HOS_INPUT_RECORD", "HOS_INPUT_PLAY", "HOS_INPUT_FROM", "DRIFT", "SCRAMBLE", "FAKE_REALTIME",
        "MENUSCREEN", "TWOREADS", "LINKMID", "EXTRA", "VIEWDRIFT", "HOS_INPUT_SYNC", "HOS_INPUT_SYNC_MAX", "INDRIFT", "MENUREFUSE",
        "EXTRAHOOKS", "SKIPHOOKS", "LOAD", "ACTIONAT", "CLOCKSTEP", "FAKEOPT", "FAKEMAP", "RUNREC", "RUNPLAY", "RUNFOLLOW", "RUNSYNC",
        "NOCLOCK", "FACE", "FACEDRIFT", "HOS_INPUT_VERIFY", "RUNROUTE", "HOS_INPUT_ROUTE", "HOS_INPUT_HERE", "HOS_INPUT_SAVE",
        "BUMP", "RUNRECSTOP", "STICKTO"};
    std::vector<std::unique_ptr<ScopedEnv>> set;
    for (const char* n : names) set.emplace_back(new ScopedEnv(n, env.count(n) ? env.at(n).c_str() : nullptr));
    for (const auto& [n, v] : env) REQUIRE(std::find_if(std::begin(names), std::end(names), [&](const char* x) { return n == x; }) != std::end(names));
    const SelfRun r = run_self(std::to_string(frames));
    REQUIRE_MESSAGE(r.status == 0, r.out);
    Out o;
    std::stringstream ss(r.out);
    for (std::string ln; std::getline(ss, ln);) {
        const size_t sp = ln.find(' ');
        const std::string kind = ln.substr(0, sp), rest = sp == std::string::npos ? "" : ln.substr(sp + 1);
        if (kind == "LOG") { o.logs.push_back(rest); continue; }
        Row v = words(rest);
        if (kind == "MENU") o.menu.push_back(v);
        else if (kind == "READ2") o.k[kind][std::stoi(v[0]) * 16 + std::stoi(v[1])] = Row(v.begin() + 2, v.end());
        else if (!v.empty() && kind.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == std::string::npos)
            o.k[kind][std::stoi(v[0])] = Row(v.begin() + 1, v.end());
    }
    return o;
}

// A recording's line: its keys and their raw values (strings unquoted, numbers and arrays as written).
using Obj = std::map<std::string, std::string>;
Obj parse(const std::string& s) {
    Obj o;
    size_t i = s.find('{') + 1;
    while (i < s.size() && s[i] != '}') {
        if (s[i] == ',' || s[i] == ' ') { i++; continue; }
        const size_t k = s.find('"', i + 1);
        const std::string key = s.substr(i + 1, k - i - 1);
        i = s.find(':', k) + 1;
        while (s[i] == ' ') i++;
        std::string v;
        if (s[i] == '"') {
            for (i++; s[i] != '"'; i++) v += s[i] == '\\' ? s[++i] : s[i];
            i++;
        } else if (s[i] == '[') {
            const size_t e = s.find(']', i);
            v = s.substr(i, e - i + 1), i = e + 1;
        } else {
            const size_t e = s.find_first_of(",}", i);
            v = s.substr(i, e - i), i = e;
        }
        o[key] = v;
    }
    return o;
}
std::vector<std::string> raw_lines(const std::string& path) {
    std::vector<std::string> r;
    std::stringstream ss(read_file(path));
    for (std::string l; std::getline(ss, l);) if (l.find_first_not_of(" \t\r") != std::string::npos) r.push_back(l);
    return r;
}
std::vector<Obj> lines(const std::string& path) {
    std::vector<Obj> r;
    for (const auto& l : raw_lines(path)) r.push_back(parse(l));
    return r;
}
std::vector<Obj> of(const std::vector<Obj>& all, const std::string& cmd) {
    std::vector<Obj> r;
    for (const auto& e : all) if (e.count("cmd") && e.at("cmd") == cmd) r.push_back(e);
    return r;
}
double num(const Obj& e, const char* k) { return e.count(k) ? std::stod(e.at(k)) : -1e300; }
std::string g(double v) { char b[32]; std::snprintf(b, sizeof b, "%g", v); return b; }
std::string val(const Obj& e, const char* k) { return e.count(k) ? e.at(k) : "<none>"; }
}  // namespace

TEST_CASE("the format") { CHECK(movie_format_main() == 0); }

TEST_CASE("the glue, a process a scenario") {
    TempDir tmp;
    const std::string rec = tmp / "run.jsonl";

    SUBCASE("neither switch set: one decision, then no lock and no guest read") {
        Out o = run({});
        CHECK(o.at("COUNTS", 0) == Row{"1", "0"});
        CHECK(o.logs.empty());
        for (auto& [fr, v] : o.k["READ"]) CHECK(v[0] == "0");
    }

    Out o = run({{"HOS_INPUT_RECORD", rec}});
    CHECK(o.log("recording to"));
    CHECK(o.log("recorded 129 frames (129 reads), 129 camera updates and 129 motion reads"));
    const auto all = lines(rec);
    REQUIRE(all.size() > 1);
    const std::vector<std::string> raw = raw_lines(rec);
    const Obj head = all[0];
    CHECK((val(head, "format") == "ls-input-recording/2" && val(head, "fps") == "60" && val(head, "from") == "play" &&
           val(head, "build") == "test-1" && val(head, "step") == "per frame"));
    const std::vector<Obj> events(all.begin() + 1, all.end());
    SUBCASE("a recording from Link's first update") {
        for (const auto& e : events) CHECK((e.count("f") && e.count("cmd")));
        const auto pads = of(events, "pad");
        std::vector<Row> got;
        for (const auto& e : pads) got.push_back({val(e, "f"), val(e, "frames"), val(e, "bits"), val(e, "ly"), val(e, "fl")});
        CHECK(got == std::vector<Row>{{"0", "9", "0x0", "0", "<none>"}, {"9", "10", "0x1", "0", "<none>"}, {"19", "60", "0x0", "32767", "<none>"},
                                      {"79", "10", "0x2", "1234", "<none>"}, {"89", "10", "0x2", "1234", "0x10002"}, {"99", "30", "0x2", "1234", "<none>"}});
        REQUIRE(pads.size() == 6);
        CHECK((val(pads[1], "buttons") == "A" && val(pads[4], "fh") == "1" && val(pads[4], "fc") == "0x0"));
        const auto cams = of(events, "cam");
        std::vector<Obj> turned;
        for (const auto& e : cams) if (e.count("dyaw")) turned.push_back(e);
        REQUIRE(turned.size() == 10);
        CHECK((num(turned[0], "n") == 39 && num(turned[0], "dyaw") == 0.5 && num(turned[0], "dpitch") == -0.25));
        CHECK((num(cams[0], "n") == 0 && num(cams[0], "native") == 0));
        CHECK(std::any_of(cams.begin(), cams.end(), [](const Obj& e) { return num(e, "native") == 1 && num(e, "n") == 9; }));
        const auto motions = of(events, "motion"), gyros = of(events, "gyro");
        REQUIRE(gyros.size() == 10);
        CHECK((motions.size() == 30 && num(gyros[0], "c") == 29 && num(gyros[0], "top") == 103 && num(gyros[9], "live") == 8 &&
               num(gyros[9], "upto") == 30));
        std::vector<Row> menus;
        for (const auto& e : events) if (val(e, "cmd") == "focus" || val(e, "cmd") == "itemkey") menus.push_back({val(e, "f"), val(e, "cmd"), val(e, "key")});
        CHECK(menus == std::vector<Row>{{"59", "focus", "<none>"}, {"60", "itemkey", "Item_Bow"}});
        const auto marks = of(events, "mark");
        CHECK((marks.size() == 61 && num(marks[0], "n") == 0 && val(marks[0], "pos") == "[0,2,-3]"));
        CHECK(of(events, "note").empty());
        const auto views = of(events, "view");
        REQUIRE(views.size() == 129);
        CHECK((num(views[0], "f") == 0 && num(views[0], "n") == 0 && num(views[0], "yaw") == 5.25 && num(views[0], "pitch") == 0));
        CHECK((val(views[0], "w").size() == 112 && val(views[0], "w").starts_with("c2aa000042b20000") && val(views[0], "in").size() == 104));
        CHECK(num(views.back(), "pitch") == 5);
        CHECK(of(events, "frames") == std::vector<Obj>{{{"f", "0"}, {"cmd", "frames"}, {"count", "129"}, {"reads", "1"}, {"read", "0"}}});
    }
    auto want_pad = [](int fr) {
        return Row{30 <= fr && fr < 40 ? "1" : fr >= 100 ? "2" : "0", "0", fr >= 100 ? "1234" : fr >= 40 ? "32767" : "0",
                   110 <= fr && fr < 120 ? "10002" : "0", "0", 110 <= fr && fr < 120 ? "1" : "0"};
    };
    auto want_cam = [](int fr) {
        const bool t = 60 <= fr && fr < 70;
        return Row{std::to_string(fr >= 30), std::to_string(fr % 40 < 35), std::to_string(fr == 45), std::to_string(t),
                   g(t ? 0.5 * (fr - 59) : 0), g(t ? -0.25 : 0)};
    };
    auto want_gyro = [](int fr) {
        return 50 <= fr && fr < 60 ? Row{std::to_string(std::min(8, 3 * (fr - 49))), std::to_string(100 + 3 * (fr - 49)), g((100 + 3 * (fr - 49)) * 0.5)}
                                   : Row{"0", "0", "0"};
    };
    const char* over = "playback over at frame 129 of 129: 0 of 129 updates of Link's apart from the recording; 2 menu choices given, "
                       "0 not met; 0 of 129 camera updates apart from it (its inputs at 0)";

    SUBCASE("a replay against a player who does something else, then the player's") {
        Out p = run({{"HOS_INPUT_PLAY", rec}, {"SCRAMBLE", "1"}}, 170);
        for (int fr = 0; fr < 170; fr++) {
            CAPTURE(fr);
            const Row r = p.at("READ", fr);
            CHECK(r[0] == (fr > 20 && fr < 150 ? "1" : "0"));
            if (fr > 20 && fr < 150) {
                CHECK(Row(r.begin() + 1, r.end()) == want_pad(fr));
                CHECK(p.at("GYRO", fr) == want_gyro(fr));
                CHECK(p.at("CAM", fr) == want_cam(fr));
            } else if (fr >= 150) {
                CHECK(Row(r.begin() + 1, r.end()) == Row{"8000", "0", "-32767", "0", "5555", "0"});
            }
        }
        CHECK(p.menu == std::vector<Row>{{"80", "1", "def"}, {"81", "2", "0", "Item_Bow"}});
        CHECK(p.log(std::string(over) + "; 0 frames had another count of reads"));
        CHECK(!p.log("left the recording"));
    }
    SUBCASE("one more camera update, motion read and Link update in a frame, none in another: the rest the recording's") {
        Out p = run({{"HOS_INPUT_PLAY", rec}, {"SCRAMBLE", "1"}, {"EXTRAHOOKS", "50"}, {"SKIPHOOKS", "75"}}, 170);
        for (int fr = 21; fr < 150; fr++) {
            if (fr == 50 || fr == 75) continue;
            CAPTURE(fr);
            CHECK(p.at("CAM", fr) == want_cam(fr));
            CHECK(p.at("GYRO", fr) == want_gyro(fr));
        }
        CHECK(p.log(over));
    }
    SUBCASE("a replay recorded too writes the recording's lines again, and its result") {
        const std::string again = tmp / "again.jsonl";
        Out p = run({{"HOS_INPUT_PLAY", rec}, {"HOS_INPUT_RECORD", again}, {"SCRAMBLE", "1"}}, 170);
        CHECK(p.log("the replay is recorded too"));
        std::vector<std::string> mine;
        std::vector<Obj> result;
        for (const auto& l : raw_lines(again)) (parse(l)["cmd"] == "result" ? (void)result.push_back(parse(l)) : mine.push_back(l));
        REQUIRE(!mine.empty());
        CHECK(parse(mine[0])["from"] == "play");
        CHECK(std::vector<std::string>(mine.begin() + 1, mine.end()) == std::vector<std::string>(raw.begin() + 1, raw.end()));
        REQUIRE(result.size() == 1);
        CHECK((num(result[0], "link_apart") == 0 && num(result[0], "diverged") == 0 && val(result[0], "ended") == "over" &&
               num(result[0], "link_checked") == 129));
    }
    SUBCASE("a replay recorded to the file it plays is refused, the recording kept") {
        const std::string source = read_file(rec), hard = tmp / "hard.jsonl";
        std::filesystem::create_hard_link(rec, hard);
        for (const std::string& name : {rec, (std::filesystem::path(rec).parent_path() / "." / "run.jsonl").string(), hard}) {
            CAPTURE(name);
            Out p = run({{"HOS_INPUT_PLAY", rec}, {"HOS_INPUT_RECORD", name}, {"SCRAMBLE", "1"}}, 100);
            CHECK(read_file(rec) == source);
            CHECK((p.log("names the recording HOS_INPUT_PLAY plays") && !p.log("the replay is recorded too")));
            for (int fr = 21; fr < 100; fr++) CHECK(p.at("READ", fr)[0] == "1");
            CHECK(p.log("playback stopped at frame 78 of 129"));
        }
    }
    SUBCASE("menu choices the game did not take are not met") {
        CHECK(run({{"HOS_INPUT_PLAY", rec}, {"SCRAMBLE", "1"}, {"MENUREFUSE", "1"}}, 170).log("0 menu choices given, 2 not met"));
    }
    SUBCASE("a drift found at its update, the camera's too") {
        Out p = run({{"HOS_INPUT_PLAY", rec}, {"DRIFT", "90"}, {"MENUSCREEN", "111"}, {"VIEWDRIFT", "100"}, {"INDRIFT", "110"}, {"HOS_INPUT_SYNC", "0"}});
        CHECK(p.k["SNAP"].empty());
        CHECK(p.logs_with("left the recording at Link's") == 1);
        CHECK(p.log("left the recording at Link's update 69 (frame 69)"));
        CHECK(p.logs_with("0.5000 m apart") >= 1);
        CHECK(p.log("playback stopped at frame 128 of 129: 60 of 129 updates of Link's apart from the recording; 0 menu choices given, 2 not met"));
        CHECK(p.logs_with("camera left the recording") == 1);
        CHECK(p.log("its update 79 (frame 79): yaw 26 pitch 5, the recording's 25 5"));
        CHECK(p.log("50 of 129 camera updates apart from it (its inputs at 40)"));
        CHECK(p.log("camera inputs left the recording at its update 89 (frame 89)"));
    }
    SUBCASE("HOS_INPUT_SYNC puts the camera and Link back by default, every fourth update at 4") {
        Out p = run({{"HOS_INPUT_PLAY", rec}, {"DRIFT", "90"}, {"VIEWDRIFT", "100"}, {"INDRIFT", "110"}});
        CHECK(p.k["SNAP"] == std::map<int, Row>{{90, {"13"}}});
        for (int fr = 21; fr < 150; fr++) {
            char in[16];
            std::snprintf(in, sizeof in, "%x", 0x40000000 + fr);
            CHECK(p.at("VIEW", fr) == Row{g(0.25 * fr), in});
        }
        CHECK(p.log("playback stopped at frame 128 of 129: 1 of 129 updates of Link's apart"));
        CHECK(p.log("put back the camera's inputs at 40 updates, the camera at 50 and Link at 1 (the largest 0.5000 m"));
        CHECK(!p.log("diverged"));
        CHECK(run({{"HOS_INPUT_PLAY", rec}, {"DRIFT", "90"}, {"HOS_INPUT_SYNC", "4"}}).k["SNAP"] == std::map<int, Row>{{93, {"13.75"}}});
    }
    SUBCASE("Verify turns Link back to the recording's facing, nothing with HOS_INPUT_SYNC=0") {
        const std::string faced = tmp / "faced.jsonl";
        run({{"HOS_INPUT_RECORD", faced}, {"FACE", "1"}});
        Out p = run({{"HOS_INPUT_PLAY", faced}, {"FACE", "1"}, {"FACEDRIFT", "90"}});
        auto& turns = p.k["TURN"];
        REQUIRE(!turns.empty());
        CHECK((turns.begin()->first == 90 && turns[90].at(1) == "0" && std::stod(turns[90][0]) == std::stod(p.at("SNAP", 90)[0])));
        for (auto& [fr, v] : p.k["SNAP"]) CHECK(turns.count(fr));
        CHECK(run({{"HOS_INPUT_PLAY", faced}, {"FACE", "1"}, {"FACEDRIFT", "90"}, {"HOS_INPUT_SYNC", "0"}}).k["TURN"].empty());
    }
    SUBCASE("past HOS_INPUT_SYNC_MAX: diverged, said once, nothing put back after it") {
        Out p = run({{"HOS_INPUT_PLAY", rec}, {"DRIFT", "90"}, {"VIEWDRIFT", "100"}, {"HOS_INPUT_SYNC_MAX", "0.1"}});
        CHECK(p.k["SNAP"].empty());
        CHECK(p.logs_with("diverged at frame") == 1);
        CHECK(p.log("diverged at frame 69: Link 0.500 m from the recording, past HOS_INPUT_SYNC_MAX (0.10 m)"));
        CHECK(p.log("; diverged"));
        bool off = false;
        for (int fr = 100; fr < 150; fr++) off |= p.at("VIEW", fr)[0] != g(0.25 * fr);
        CHECK(off);
    }
    SUBCASE("Debug tools actions at their frame, the player's not taken; the settings the recording's while it plays") {
        const std::string acts = tmp / "acts.jsonl", again = tmp / "acts-again.jsonl";
        run({{"HOS_INPUT_RECORD", acts}, {"ACTIONAT", "50"}, {"FAKEOPT", "33:1@60"}});
        const auto l = lines(acts);
        CHECK(of(l, "action") == std::vector<Obj>{{{"f", "29"}, {"cmd", "action"}, {"a", "1005"}}});
        auto opts = [](const std::vector<Obj>& v) {
            std::vector<Row> r;
            for (const auto& e : of(v, "option")) r.push_back({val(e, "f"), val(e, "id"), val(e, "v")});
            return r;
        };
        CHECK(opts(l) == std::vector<Row>{{"0", "32", "0"}, {"0", "33", "0"}, {"0", "35", "0"}, {"0", "36", "0"}, {"0", "55", "0"}, {"39", "33", "1"}});
        Out p = run({{"HOS_INPUT_PLAY", acts}, {"SCRAMBLE", "1"}, {"ACTIONAT", "50"}}, 170);
        CHECK(p.k["ACTION"] == std::map<int, Row>{{50, {"1005", "0"}}, {53, {"0", "1"}}});
        CHECK(p.log("1 of 1 actions given (0 not); 1 live actions not taken"));
        CHECK(p.at("OPT", 59) == Row{"0"});
        for (int fr = 60; fr < 150; fr++) CHECK(p.at("OPT", fr) == Row{"1"});
        CHECK(p.at("OPT", 160) == Row{"1"});
        run({{"HOS_INPUT_PLAY", acts}, {"HOS_INPUT_RECORD", again}, {"SCRAMBLE", "1"}, {"FAKEOPT", "33:7@0"}}, 170);
        CHECK(opts(lines(again)) == opts(l));   // (a recorded replay writes the recording's rows, not the player's)
    }
    SUBCASE("a load longer or shorter than the recording's: re-based at its anchor") {
        const std::string loads = tmp / "load.jsonl";
        run({{"HOS_INPUT_RECORD", loads}, {"LOAD", "60:20"}});
        CHECK(of(lines(loads), "anchor") == std::vector<Obj>{{{"f", "59"}, {"cmd", "anchor"}, {"n", "0"}, {"gap", "21"}}});
        for (auto [length, shift] : {std::pair{30, 10}, std::pair{12, -8}}) {
            CAPTURE(length);
            Out p = run({{"HOS_INPUT_PLAY", loads}, {"SCRAMBLE", "1"}, {"LOAD", "60:" + std::to_string(length)}, {"HOS_INPUT_SYNC", "0"}}, 175);
            for (int fr = 60 + length + 1; fr < 150 + shift; fr++) {
                CAPTURE(fr);
                const Row r = p.at("READ", fr);
                CHECK(Row{r.at(1), r.at(3)} == (fr - shift >= 100 ? Row{"2", "1234"} : Row{"0", "32767"}));
            }
            CHECK((p.log("1 of 1 anchors met") && p.log("playback over at frame 129 of 129: 0 of")));
            if (length > 20) {
                CHECK(p.log("waits at frame 59 for its load to end"));
                for (int fr = 81; fr < 91; fr++) CHECK(Row{p.at("READ", fr).at(1), p.at("READ", fr).at(3)} == Row{"0", "32767"});
            }
        }
    }
    SUBCASE("a load the recording does not have: a divergence, not an anchor") {
        Out p = run({{"HOS_INPUT_PLAY", rec}, {"SCRAMBLE", "1"}, {"LOAD", "60:20"}, {"HOS_INPUT_SYNC", "0"}}, 170);
        CHECK(p.logs_with("the recording does not have there") == 1);
    }
    SUBCASE("a route holds no guest words; its replay puts the camera's angles back") {
        const std::string route = tmp / "route.jsonl";
        run({{"HOS_INPUT_RECORD", route}, {"HOS_INPUT_ROUTE", "1"}, {"HOS_INPUT_SAVE", "kokiri-start"}});
        const auto l = lines(route);
        CHECK((val(l[0], "profile") == "route" && val(l[0], "save") == "kokiri-start"));
        bool yaw = false;
        for (size_t i = 1; i < l.size(); i++) {
            CHECK((!l[i].count("w") && !l[i].count("in") && !l[i].count("screen") && !l[i].count("button") &&
                   val(l[i], "cmd") != "focus" && val(l[i], "cmd") != "itemkey"));
            yaw |= val(l[i], "cmd") == "view" && l[i].count("yaw");
        }
        CHECK(yaw);
        const auto tabs = of(l, "tab");
        REQUIRE(tabs.size() == 1);
        CHECK(val(tabs[0], "page") == "system");
        Out p = run({{"HOS_INPUT_PLAY", route}, {"SCRAMBLE", "1"}, {"VIEWDRIFT", "100"}, {"MENUSCREEN", "111"}}, 170);
        CHECK(p.menu == std::vector<Row>{{"82", "2", "0", "tab:system"}});
        for (int fr = 21; fr < 150; fr++) CHECK(p.at("VIEW", fr)[0] == g(0.25 * fr));
        CHECK(p.log("playback over at frame 129 of 129: 0 of 129 updates of Link's apart"));
    }
    SUBCASE("above 60 fps the recording plays at its own speed, by the game clock's time") {
        Out p = run({{"HOS_INPUT_PLAY", rec}, {"SCRAMBLE", "1"}, {"CLOCKSTEP", "0.5"}, {"FAKE_REALTIME", "1"}}, 300);
        int played = 0;
        for (auto& [fr, v] : p.k["READ"]) {
            if (v[0] != "1") continue;
            played++;
            const int f = int(0.5 * fr - 10.5 + 0.5) + 21;
            CAPTURE(fr);
            CHECK(v[1] == (30 <= f && f < 40 ? "1" : f >= 100 ? "2" : "0"));
        }
        CHECK(played > 250);
        CHECK(p.log("follows the recording by the game clock's time"));
    }
}

TEST_CASE("run-time starts, recordings above 60 fps, from boot, two reads a frame") {
    TempDir tmp;
    const std::string runtime = tmp / "runtime.jsonl";
    Out o = run({{"RUNREC", runtime}, {"FAKEMAP", "Field"}});
    const auto l = lines(runtime);
    REQUIRE(!l.empty());
    CHECK((o.k["RECSTART"] == std::map<int, Row>{{25, {"1"}}} && val(l[0], "map") == "Field" && val(l[0], "profile") == "full"));
    CHECK(o.log("recorded 74 frames"));
    // (puts at MOVIE_POSE_PUTS updates, still for MOVIE_POSE_STILL more, then the recording's frames from the next update)
    auto played = [](Out& p, int first) {
        auto& reads = p.k["READ"];
        int start = -1;
        for (auto& [fr, v] : reads) if (v[0] == "1") { start = fr; break; }
        REQUIRE(start == first + 5 + 10 + 2);
        const int shift = start - 26;
        for (int fr = 0; fr < start; fr++) CHECK(p.at("READ", fr)[0] == "0");
        for (int fr = start; fr < start + 74; fr++) {
            CAPTURE(fr);
            const Row r = p.at("READ", fr);
            CHECK(r[0] == "1");
            const int f = fr - shift;
            CHECK(Row{r[1], r[3]} == (30 <= f && f < 40 ? Row{"1", "0"} : Row{"0", f >= 40 ? "32767" : "0"}));
        }
        CHECK(p.at("READ", start + 74)[0] == "0");
        std::map<int, Row> before;
        for (auto& [fr, v] : p.k["SNAP"]) if (fr < start) before[fr] = v;
        std::map<int, Row> want;
        for (int fr = first + 1; fr < first + 6; fr++) want[fr] = {"0"};
        CHECK(before == want);
    };
    SUBCASE("played from the run's middle") {
        Out p = run({{"RUNPLAY", runtime}, {"SCRAMBLE", "1"}, {"FAKEMAP", "Field"}});
        CHECK(p.k["PLAYSTART"] == std::map<int, Row>{{25, {"1"}}});
        played(p, 25);
        CHECK(p.log("Link stands still after"));
    }
    SUBCASE("Follow by default and when asked; Verify with sync 0 or HOS_INPUT_VERIFY=1") {
        const std::pair<Env, bool> modes[] = {{{}, true}, {{{"RUNSYNC", "0"}}, false}, {{{"HOS_INPUT_VERIFY", "1"}}, false},
                                              {{{"RUNFOLLOW", "1"}, {"HOS_INPUT_VERIFY", "1"}}, true}};
        for (auto [env, follow] : modes) {
            env.insert({{"RUNPLAY", runtime}, {"SCRAMBLE", "1"}, {"FAKEMAP", "Field"}});
            Out p = run(env);
            CHECK(p.k["PLAYSTART"] == std::map<int, Row>{{25, {"1"}}});
            CHECK(p.log("input: Follow:") == follow);
        }
    }
    SUBCASE("Follow pins Link at every sync-th update") {
        for (auto [sync, gap] : {std::pair{"3", 3}, std::pair{"", 1}}) {
            Env env{{"RUNPLAY", runtime}, {"SCRAMBLE", "1"}, {"FAKEMAP", "Field"}};
            if (*sync) env["RUNSYNC"] = sync;
            Out p = run(env);
            std::vector<int> pins;
            for (auto& [fr, v] : p.k["PIN"]) pins.push_back(fr);
            CHECK(p.log("input: Follow:"));
            REQUIRE(pins.size() > 40);
            for (size_t i = 33; i < pins.size(); i++) CHECK(pins[i] - pins[i - 1] == gap);   // (past the start's settle)
        }
    }
    SUBCASE("Follow interpolates Link's facing at the game clock's time, not the uninterpolated mark two updates on") {
        // (recorded with a 0 -> 0.3 rad facing step at loop frame 50 (recorded frame 24, since RUNREC starts at loop
        //  frame 25 and clock0 is frame 26); played at CLOCKSTEP=0.5 so an update lands at t=23.5, half a recorded
        //  frame before the turn, and sees 0.0 -> 0.15 -> 0.3 at those exact updates rather than snapping early at t2)
        const std::string turned = tmp / "turned.jsonl";
        CHECK(run({{"RUNREC", turned}, {"FAKEMAP", "Field"}, {"FACE", "1"}, {"FACEDRIFT", "50"}}).k["RECSTART"] ==
              std::map<int, Row>{{25, {"1"}}});
        Out p = run({{"RUNPLAY", turned}, {"FAKEMAP", "Field"}, {"CLOCKSTEP", "0.5"}, {"SCRAMBLE", "1"}}, 260);
        CHECK(p.log("input: Follow:"));
        double clock0 = -1.0;
        for (const auto& l : p.logs) {
            const auto pos = l.find("game clock ");
            if (l.find("input: playback from frame 0") != std::string::npos && pos != std::string::npos) {
                clock0 = std::stod(l.substr(pos + 11));
                break;
            }
        }
        REQUIRE(clock0 >= 0.0);
        const int mid_fr = static_cast<int>(std::llround((clock0 + 23.5) / 0.5));
        REQUIRE(p.k["PIN"].count(mid_fr - 1));
        REQUIRE(p.k["PIN"].count(mid_fr));
        REQUIRE(p.k["PIN"].count(mid_fr + 1));
        REQUIRE(p.k["TURN"].count(mid_fr - 1));
        REQUIRE(p.k["TURN"].count(mid_fr));
        REQUIRE(p.k["TURN"].count(mid_fr + 1));
        CHECK(std::fabs(std::stod(p.k["TURN"][mid_fr - 1].at(1)) - 0.0) < 1e-4);
        CHECK(std::fabs(std::stod(p.k["TURN"][mid_fr].at(1)) - 0.15) < 1e-4);
        CHECK(std::fabs(std::stod(p.k["TURN"][mid_fr + 1].at(1)) - 0.3) < 1e-4);
    }
    SUBCASE("Follow's diverge limit scales with the update's game frames: a slow PC keeps its route (issue 3821)") {
        // (the reported Deck shape: ~22 fps: 2.756 game frames between Link's updates, so his own move past a mark runs
        //  ~1 m where at 60 fps it is 0.35 - a 1.012 m overshoot gave the benchmark's route up. STICKTO lets the walk
        //  fill the recording (marks only go in as his pose changes, so a 74-frame tape would run out before Follow's
        //  30-update settle even checks at that step), and BUMP overshoots him by its metres for one update, as that
        //  run's did - at update 170, past the slow clock's longer pose phase and the settle, mid-route either way)
        const std::string slow = tmp / "slow.jsonl";
        CHECK(run({{"RUNREC", slow}, {"FAKEMAP", "Field"}, {"RUNRECSTOP", "400"}, {"STICKTO", "400"}}, 420)
                  .k["RECSTART"] == std::map<int, Row>{{25, {"1"}}});
        // (1.2 m past at a 2.756-frame step: inside 1 m x 2.756: the route is kept, no divergence, clean at the end)
        Out p = run({{"RUNPLAY", slow}, {"FAKEMAP", "Field"}, {"CLOCKSTEP", "2.756"}, {"BUMP", "170:1.2"},
                     {"SCRAMBLE", "1"}}, 300);
        CHECK((p.log("input: Follow:") && !p.log("the replay diverged") && p.k["LAST"] == std::map<int, Row>{{1, {"1", "0"}}}));
        // (3.5 m past at that step: still past 1 m x 2.756: said once, diverged, not clean)
        p = run({{"RUNPLAY", slow}, {"FAKEMAP", "Field"}, {"CLOCKSTEP", "2.756"}, {"BUMP", "170:3.5"},
                 {"SCRAMBLE", "1"}}, 300);
        CHECK((p.log("past 2.76 m (HOS_INPUT_SYNC_MAX 1.00 m x step 2.76)") && p.k["LAST"] == std::map<int, Row>{{1, {"0", "1"}}}));
        // (the same 1.2 m at a one-frame step: the old 1 m limit unchanged)
        p = run({{"RUNPLAY", slow}, {"FAKEMAP", "Field"}, {"BUMP", "170:1.2"}, {"SCRAMBLE", "1"}}, 460);
        CHECK((p.log("past 1.00 m (HOS_INPUT_SYNC_MAX 1.00 m x step 1.00)") && p.k["LAST"] == std::map<int, Row>{{1, {"0", "1"}}}));
        // (never tighter than the one-frame limit: at a half-frame step his own move is smaller but the pin's lag
        //  correction costs as much as it ever did, so 0.8 m is kept where a step-times rule would call it diverged
        //  at 0.50 m, and 1.2 m still diverges. Each fixture iteration at this step advances the game clock by half
        //  a frame, so the bump at iteration 170 lands at game frame 85, and the 400-frame tape takes about twice
        //  the iterations a one-frame step needs)
        p = run({{"RUNPLAY", slow}, {"FAKEMAP", "Field"}, {"CLOCKSTEP", "0.5"}, {"BUMP", "170:0.8"},
                 {"SCRAMBLE", "1"}}, 830);
        CHECK((p.log("input: Follow:") && !p.log("the replay diverged") && p.k["LAST"] == std::map<int, Row>{{1, {"1", "0"}}}));
        p = run({{"RUNPLAY", slow}, {"FAKEMAP", "Field"}, {"CLOCKSTEP", "0.5"}, {"BUMP", "170:1.2"},
                 {"SCRAMBLE", "1"}}, 400);
        CHECK(p.log("past 1.00 m (HOS_INPUT_SYNC_MAX 1.00 m x step 1.00)"));
        //  (the engine's step cap and the fallback past it. At a capped step the limit is four metres and the pin
        //  outruns trouble: a scripted 6 m overshoot lands before the check sees it, and what is actually measured is
        //  the pin's own lag, 0.755 m here - so the route is kept clean, at a rounding-past-four step (4.02) included.
        //  Past the cap plus slack the scaling stops: at a six-frame step the plain one-metre limit stands, and this
        //  tape's stride, a full metre plus the 2 m overshoot at loop 40, breaks it: diverged at step 1.00, not 6.00.
        //  (BUMP counts loop frames: 40 sits past the settle of 30 loops, inside the tape, which ends near loop 62))
        p = run({{"RUNPLAY", slow}, {"FAKEMAP", "Field"}, {"CLOCKSTEP", "4.0"}, {"BUMP", "60:3.5"},
                 {"SCRAMBLE", "1"}}, 300);
        CHECK((p.log("input: Follow:") && !p.log("the replay diverged") && p.k["LAST"] == std::map<int, Row>{{1, {"1", "0"}}}));
        p = run({{"RUNPLAY", slow}, {"FAKEMAP", "Field"}, {"CLOCKSTEP", "4.02"}, {"SCRAMBLE", "1"}}, 300);
        CHECK((p.log("input: Follow:") && !p.log("the replay diverged") && p.k["LAST"] == std::map<int, Row>{{1, {"1", "0"}}}));
        p = run({{"RUNPLAY", slow}, {"FAKEMAP", "Field"}, {"CLOCKSTEP", "6.0"}, {"BUMP", "40:2.0"},
                 {"SCRAMBLE", "1"}}, 300);
        CHECK((p.log("past 1.00 m (HOS_INPUT_SYNC_MAX 1.00 m x step 1.00)") && p.k["LAST"] == std::map<int, Row>{{1, {"0", "1"}}}));
    }
    SUBCASE("without the game clock a default play is Verify; Follow asked for ends not clean, saying why") {
        Out p = run({{"RUNPLAY", runtime}, {"SCRAMBLE", "1"}, {"FAKEMAP", "Field"}, {"NOCLOCK", "1"}});
        CHECK((p.k["PIN"].empty() && p.log("no game clock in this build") && p.k["LAST"] == std::map<int, Row>{{1, {"1", "0"}}}));
        p = run({{"RUNPLAY", runtime}, {"SCRAMBLE", "1"}, {"FAKEMAP", "Field"}, {"NOCLOCK", "1"}, {"RUNFOLLOW", "1"}});
        CHECK((p.k["PIN"].empty() && p.k["LAST"] == std::map<int, Row>{{1, {"0", "1"}}}));
        CHECK(p.log("Follow was asked for and needs the game clock"));
    }
    SUBCASE("from another map: the teleport there first; a map no teleport goes to, not played") {
        Out p = run({{"RUNPLAY", runtime}, {"SCRAMBLE", "1"}, {"FAKEMAP", "Market"}});
        CHECK((p.k["PLAYSTART"] == std::map<int, Row>{{25, {"1"}}} && p.k["TELEPORT"] == std::map<int, Row>{{26, {"Field"}}}));
        CHECK(p.log("Link is in Market and the recording starts in Field: the teleport there first"));
        played(p, 41);
        const std::string norec = tmp / "nowhere.jsonl";
        run({{"RUNREC", norec}, {"FAKEMAP", "Nowhere"}}, 110);
        p = run({{"RUNPLAY", norec}, {"FAKEMAP", "Market"}}, 60);
        CHECK(p.k["PLAYSTART"] == std::map<int, Row>{{25, {"-2"}}});
        for (auto& [fr, v] : p.k["READ"]) CHECK(v[0] == "0");
        CHECK(p.log("starts in Nowhere, which no teleport goes to"));
    }
    SUBCASE("a route session (--here): Record input records a route from where Link stands") {
        const std::string here = tmp / "here.jsonl";
        Out p = run({{"RUNREC", "here"}, {"HOS_INPUT_ROUTE", "1"}, {"HOS_INPUT_HERE", here}, {"HOS_INPUT_SAVE", "kokiri-start"}, {"FAKEMAP", "Market"}});
        const auto h = lines(here);
        REQUIRE(h.size() > 1);
        CHECK((p.k["RECSTART"] == std::map<int, Row>{{25, {"1"}}} && val(h[0], "profile") == "route" &&
               val(h[0], "save") == "kokiri-start" && val(h[0], "map") == "Market"));
        double first = 1e9;
        for (size_t i = 1; i < h.size(); i++) {
            first = std::min(first, num(h[i], "f"));
            if (val(h[i], "cmd") == "view") CHECK((!h[i].count("w") && !h[i].count("in")));
        }
        CHECK(first == 0);
    }
    SUBCASE("a recording made above 60 fps plays back") {
        const std::string half = tmp / "half.jsonl";
        run({{"HOS_INPUT_RECORD", half}, {"CLOCKSTEP", "0.5"}, {"FAKE_REALTIME", "1"}}, 300);
        Out p = run({{"HOS_INPUT_PLAY", half}, {"SCRAMBLE", "1"}, {"CLOCKSTEP", "0.5"}, {"FAKE_REALTIME", "1"}}, 320);
        CHECK((!p.log("is not ls-input-recording") && p.log("playback over")));
    }
    SUBCASE("from boot on the wall clock; a file of another format refused") {
        const std::string boot = tmp / "boot.jsonl", bad = tmp / "bad.jsonl";
        Out p = run({{"HOS_INPUT_RECORD", boot}, {"HOS_INPUT_FROM", "boot"}, {"FAKE_REALTIME", "1"}}, 50);
        const Obj head = lines(boot).at(0);
        CHECK((val(head, "from") == "boot" && val(head, "step") == "wall clock" && val(head, "start") == "100"));
        CHECK(p.log("follows the wall clock"));
        write_file(bad, "{\"format\":\"something/1\"}\n", 25);
        p = run({{"HOS_INPUT_PLAY", bad}}, 30);
        for (auto& [fr, v] : p.k["READ"]) CHECK(v[0] == "0");
        CHECK(p.log("is not ls-input-recording/2"));
    }
    SUBCASE("two reads a frame: every read of a frame its pad, a frame of three reads too") {
        const std::string two = tmp / "two.jsonl";
        Out r = run({{"TWOREADS", "1"}, {"HOS_INPUT_RECORD", two}}, 60);
        CHECK(of(lines(two), "frames") == std::vector<Obj>{{{"f", "0"}, {"cmd", "frames"}, {"count", "39"}, {"reads", "2"}, {"read", "0"}}});
        for (int fr = 21; fr < 60; fr++) {
            char w[16];
            std::snprintf(w, sizeof w, "%x", 0x100 * fr);
            CHECK(r.at("READ2", fr * 16 + 1) == Row{"1", w});   // (a frame's second read given its first's pad)
        }
        for (const char* extra : {"", "30"}) {
            CAPTURE(extra);
            Env env{{"TWOREADS", "1"}, {"SCRAMBLE", "1"}, {"HOS_INPUT_PLAY", two}};
            if (*extra) env["EXTRA"] = extra; else env["LINKMID"] = "1";
            Out p = run(env, 60);
            for (auto& [key, v] : p.k["READ2"]) {
                const int fr = key / 16;
                char w[16];
                std::snprintf(w, sizeof w, "%x", 0x100 * fr);
                CAPTURE(key);
                CHECK(v == (fr < 21 ? Row{"0", v.at(1)} : Row{"1", w}));
            }
            if (*extra) {
                CHECK(p.at("READ2", 30 * 16 + 2) == Row{"1", "1e00"});
                CHECK((p.log("frame 9 had 2 reads in the recording, 3 here") && p.log("1 frames had another count of reads")));
            } else {
                CHECK(p.log("0 frames had another count of reads"));
            }
        }
    }
}
