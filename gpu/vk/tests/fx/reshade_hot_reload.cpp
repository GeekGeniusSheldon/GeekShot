// The renderer takes a changed list of ReShade presets while the game runs (reshade/fx_packs.cpp, fx_files.cpp, the
// effect runtime's follow-up and the menu's settings): a held list keeps reading its own files, also from another thread;
// the game's list given back once copied; a preset found again by its id, or Off when gone; an unchanged pack neither
// copied nor compiled again; an edit leaves the effect before until the new one is ready.
#include "check.h"
#include "fx_files.h"
#include "fx_packs.h"
#include "vk_internal.h"
#include "std_all.h"
#include <future>
#include <filesystem>
namespace {
// the stand-in game: the presets named, each shader's text, and the lists it has out
std::atomic<uint64_t> generation{1};
std::vector<std::pair<std::string, std::string>> now;   // (name, shader text)
std::string other;   // (a second pack's shader, listed first; "": no such pack)
int out_lists = 0;
struct Handed {
    GameReshadeList list;
    std::vector<std::string> strings;
    std::vector<GameReshadeFile> files;
    GameReshadePack packs[2];
    std::vector<GameReshadePreset> presets;
};
const GameReshadeList* hand() {
    auto* h = new Handed;
    h->strings.reserve(now.size() * 4 + 4);
    h->files.reserve(now.size() + 1);
    const uint32_t main = other.empty() ? 0 : 1;
    const auto add = [h](const std::string& mod, const std::string& name, const std::string& text, uint32_t pack) {
        const auto& path = h->strings.emplace_back("shaders/" + name + ".fx");
        const auto& data = h->strings.emplace_back(text);
        const auto& id = h->strings.emplace_back(mod + ":" + name);
        const auto& ini = h->strings.emplace_back(name);
        h->files.push_back({path.c_str(), reinterpret_cast<const uint8_t*>(data.data()), data.size()});
        h->presets.push_back({ini.c_str(), "presets/x.ini", id.c_str(), pack});
    };
    if (main) add("b/more", "more", other, 0);
    for (const auto& [name, text] : now) add("a/looks", name, text, main);
    if (main) h->packs[0] = {h->files.data(), 1};
    h->packs[main] = {h->files.data() + main, static_cast<uint32_t>(h->files.size()) - main};
    h->list = {h->packs, h->presets.data(), main + 1, static_cast<uint32_t>(h->presets.size())};
    ++out_lists;
    return &h->list;
}
void release(const GameReshadeList* list) { --out_lists, delete reinterpret_cast<const Handed*>(list); }
uint64_t current() { return generation.load(); }
void publish(std::vector<std::pair<std::string, std::string>> next) { now = std::move(next), ++generation; }
const mkwvk::Host stand_in{hand, release, current};
}  // namespace
namespace mkwvk { const Host* host = &stand_in; }
using namespace mkwvk::reshade;
static std::string read(const Packs& list, int choice, const char* name) {
    const auto packed = list.packed(choice);
    if (!packed) return "(none)";
    const std::filesystem::path root = packed->root;
    const ls::reshade::FxFileScope scope(std::span(&root, 1));
    std::string data;
    return ls::reshade::read_fx_file(root / "shaders" / name, data) ? data : "(unreadable)";
}
namespace runtime {
using mkwvk::reshade::Packs;
using mkwvk::reshade::packs;
using mkwvk::reshade::user_preset;
struct Scene {};
struct Program { bool depth = false; std::string of; };
std::atomic<bool> enabled{false}, needs_tick{false}, depth_requested{false};
template <class... A> void logf(const char*, A...) {}
uint64_t vk_retirement_value() { return 1; }
std::string read_selection() { return "mine.ini"; }
#include "cut/rh_request.inc"
;
#include "cut/rh_prepared.inc"
;
#include "cut/rh_state.inc"
;
#include "cut/rh_runtime_fns.inc"
State& state() {
    static State s;
    return s;
}
#include "cut/rh_select.inc"
void compiled(bool ok = true) {   // (the compile asked for ends: with a program, or failed)
    auto& s = state();
    std::unique_ptr<Program> program;
    if (ok) program = std::make_unique<Program>(Program{false, s.request.id});
    adopt(s, Prepared{s.request.revision, {}, std::move(program), ok ? "Ready" : "broken"});
}
std::string drawn() { return state().active ? state().active->of : std::string{}; }   // (what record() draws)
void list_changed() { follow_list(state()); }
}  // namespace runtime
namespace menu {
namespace reshade {
using namespace mkwvk::reshade;
using runtime::select;
}  // namespace reshade
struct { int reshade = 0; } opts;
struct Now { int reshade_preset = 0, reshade_user_pick = 0; };
int user_pick = 0;
std::vector<std::string> user_names;
bool take_setting(int& held, int value) { return held != value ? (held = value, true) : false; }
void user_picked(int) {}
#include "cut/rh_settings.inc"
}  // namespace menu

TEST_CASE("a changed preset list while a compile holds the old one, from another thread") {
    publish({{"warm", "one"}, {"cool", "blue"}});
    const auto first = packs();
    CHECK(out_lists == 0);   // (copied and given back)
    CHECK(first == packs());
    CHECK((first->last() == 3 && first->name(2) == "warm" && first->id(3) == "a/looks:cool"));
    CHECK((first->name(0) == "Off" && first->name(1) == "User" && first->name(4).empty() && !first->packed(1)));
    CHECK(read(*first, 2, "warm.fx") == "one");
    std::atomic<bool> stop{false}, bad{false};
    std::atomic<int> reads{0};
    std::thread compile([first, &stop, &reads, &bad] {
        do bad = bad || read(*first, 2, "warm.fx") != "one", ++reads;
        while (!stop);
    });
    for (int i = 0; i < 200; ++i) {
        publish({{"new", "n"}, {"warm", "edit " + std::to_string(i)}, {"cool", "blue"}});
        CHECK(read(*packs(), 3, "warm.fx") == "edit " + std::to_string(i));
        CHECK(read(*first, 2, "warm.fx") == "one");
    }
    while (!reads) std::this_thread::yield();
    stop = true;
    compile.join();
    CHECK_FALSE(bad);
}

TEST_CASE("the chosen preset follows the list") {
    using runtime::compiled;
    using runtime::drawn;
    const std::string warm = "a/looks:warm", cool = "a/looks:cool";
    int edit = 0;
    const auto publish_edit = [&] { publish({{"warm", std::to_string(++edit)}, {"cool", "c"}}); };
    publish_edit();
    menu::settings({2, 0});
    compiled();
    CHECK(drawn() == warm);
    publish_edit();   // (an edit: the effect before stays while it compiles, and when it does not)
    runtime::list_changed();
    CHECK(drawn() == warm);
    compiled(false);
    CHECK(drawn() == warm);
    menu::settings({2, 0});   // (the preset's pack as it was: its folder kept, nothing compiled again, also when another pack moves it)
    publish_edit();
    runtime::list_changed();
    compiled();
    const auto revision = runtime::state().request.revision;
    const auto root = packs()->packed(2)->root;
    publish(now);
    runtime::list_changed();
    CHECK((runtime::state().request.revision == revision && packs()->packed(2)->root == root && drawn() == warm));
    other = "m";
    publish(now);
    runtime::list_changed();
    menu::settings({3, 0});
    CHECK((runtime::state().request.revision == revision && runtime::state().request.preset == 3));
    CHECK((packs()->packed(3)->root == root && read(*packs(), 2, "more.fx") == "m" && drawn() == warm));
    other.clear();
    publish(now);
    runtime::list_changed();
    menu::settings({2, 0});
    CHECK((runtime::state().request.revision == revision && drawn() == warm));
    menu::settings({3, 0});   // (a saved preset that does not compile leaves the last working one)
    compiled(false);
    CHECK(drawn() == warm);
    menu::settings({2, 0});
    compiled();
    menu::settings({3, 0});   // (its place moves: found again by its id)
    compiled();
    publish({{"new", "n"}, {"warm", "w"}, {"cool", "c"}});
    runtime::list_changed();
    CHECK((runtime::state().request.preset == 4 && runtime::state().request.id == cool));
    publish({{"warm", "w"}});   // (gone: Off)
    runtime::list_changed();
    CHECK((runtime::state().request.preset == 0 && !runtime::enabled));
}

TEST_CASE("a list's files go when the last holder of it does") {
    std::filesystem::path root;
    {
        publish({{"warm", "kept"}});
        const auto held = packs();
        root = held->packed(2)->root;
        publish({{"warm", "after"}});
        packs();
        CHECK(read(*held, 2, "warm.fx") == "kept");
    }
    runtime::state().request = {};   // (the runtime's request holds its list)
    const ls::reshade::FxFileScope scope(std::span(&root, 1));
    std::string data;
    CHECK_FALSE(ls::reshade::read_fx_file(root / "shaders" / "warm.fx", data));
    CHECK(out_lists == 0);
}
