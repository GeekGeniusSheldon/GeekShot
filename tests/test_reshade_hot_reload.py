"""The renderer takes a changed list of ReShade presets while the game runs: the real gpu/vk/reshade/fx_packs.cpp and
fx_files.cpp, with a stand-in game, and the effect runtime's and the Compare toolbar's follow-up cut from their sources.
A list held (a compile in progress) keeps reading its own files while later lists replace it, also from another thread;
the game's list is given back as soon as it is copied; a chosen preset is found again by its id, or turned Off when gone;
a pack whose files did not change is neither copied nor compiled again; an edit leaves the effect before until the new one is ready, also after the toolbar; the open toolbar and the picture
agree.

    python -I -B tests/test_reshade_hot_reload.py [--cxx CXX]
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

STAND_IN = """#pragma once
#include <cstdint>
%s
namespace mkwvk {
struct Host {
    const GameReshadeList* (*game_reshade_presets)(void);
    void (*game_reshade_release)(const GameReshadeList*);
    uint64_t (*game_reshade_generation)(void);
};
extern const Host* host;
}
"""

PROGRAM = r"""
#include "fx_files.h"
#include "fx_packs.h"
#include "vk_internal.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <mutex>
#include <optional>
#include <map>
#include <thread>

#define CHECK(x) do { if (!(x)) { std::printf("failed, line %%d: %%s\n", __LINE__, #x); std::exit(1); } } while (0)

namespace {
// The stand-in game: the presets named, each shader's text, and the lists it has out.
std::atomic<uint64_t> generation{1};
std::vector<std::pair<std::string, std::string>> now;   // (name, shader text), the main thread's
std::string other;   // (a second pack's shader, listed first; "" no such pack)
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
void release(const GameReshadeList* list) {
    --out_lists;
    delete reinterpret_cast<const Handed*>(list);   // (the list is first)
}
uint64_t current() { return generation.load(); }
void publish(std::vector<std::pair<std::string, std::string>> next) {
    now = std::move(next);
    ++generation;
}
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

// ---- the effect runtime's choice and display rules, as they are, over a stand-in compile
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
void preview_bypass(bool) {}
%(runtime)s
State& state() {
    static State s;
    return s;
}
%(preview)s

// (the compile asked for ends: with a program, or failed)
void compiled(bool ok = true) {
    auto& s = state();
    std::unique_ptr<Program> program;
    if (ok) program = std::make_unique<Program>(Program{false, s.request.id});
    adopt(s, Prepared{s.request.revision, {}, std::move(program), ok ? "Ready" : "broken"});
}
// (what record() draws: the preset the active program is of, "" nothing)
std::string drawn() { return shows_active(state()) ? state().active->of : std::string{}; }
void list_changed() { follow_list(state()); }
}  // namespace runtime

// ---- the Compare toolbar and the menu's settings, as they are
namespace menu {
namespace reshade {
using namespace mkwvk::reshade;
using runtime::preview_select;
using runtime::select;
std::vector<std::string> user_presets() { return {"mine.ini"}; }
std::string user_selection() { return "mine.ini"; }
}  // namespace reshade
template <class... A> void logf(const char*, A...) {}
%(toolbar_types)s;
Comparison comparison;
%(toolbar)s
struct { int reshade = 0; } opts;
struct Now { int reshade_preset = 0, reshade_user_pick = 0; };
int user_pick = 0;
std::vector<std::string> user_names;
bool take_setting(int& held, int value) { return held != value ? (held = value, true) : false; }
void user_picked(int) {}
%(settings)s
}  // namespace menu

static void open_toolbar(int choice) {
    const auto list = packs();
    menu::comparison = {};
    menu::comparison.open = true;
    menu::comparison.preset = choice;
    menu::comparison.id = list->id(choice);
    menu::comparison.generation = list->generation;
    menu::preview_preset();
}
static void browse(int choice) {
    menu::comparison.preset = choice;
    menu::comparison.id = packs()->id(choice);
    menu::preview_preset();
}
static void close_toolbar() {
    menu::comparison.open = false;
    runtime::preview_end(menu::opts.reshade);
}

static void choices() {
    using runtime::compiled;
    using runtime::drawn;
    const std::string warm = "a/looks:warm", cool = "a/looks:cool";
    int edit = 0;
    const auto publish_edit = [&](bool cool_too = true) {
        std::vector<std::pair<std::string, std::string>> next{{"warm", std::to_string(++edit)}};
        if (cool_too) next.push_back({"cool", "c"});
        publish(next);
    };
    publish_edit();
    menu::settings({2, 0});
    compiled();
    CHECK(drawn() == warm);

    // An edit: the effect before stays while it compiles, and when it does not.
    publish_edit();
    runtime::list_changed();
    CHECK(drawn() == warm);
    compiled(false);
    CHECK(drawn() == warm);

    // A list where the preset's pack is as it was: its folder is kept and nothing is compiled again, also when another
    // pack moves its place.
    menu::settings({2, 0});
    publish_edit();
    runtime::list_changed();
    compiled();
    const auto revision = runtime::state().request.revision;
    const auto root = packs()->packed(2)->root;
    publish(now);
    runtime::list_changed();
    CHECK(runtime::state().request.revision == revision && packs()->packed(2)->root == root && drawn() == warm);
    other = "m";
    publish(now);
    runtime::list_changed();
    menu::settings({3, 0});
    CHECK(runtime::state().request.revision == revision && runtime::state().request.preset == 3);
    CHECK(packs()->packed(3)->root == root && read(*packs(), 2, "more.fx") == "m" && drawn() == warm);
    other.clear();
    publish(now);
    runtime::list_changed();
    menu::settings({2, 0});
    CHECK(runtime::state().request.revision == revision && drawn() == warm);

    // The toolbar browsed and back: no other preset's effect once closed, and later edits still keep the old one.
    open_toolbar(2);
    browse(3);
    CHECK(drawn().empty());
    compiled();
    CHECK(drawn() == cool);
    browse(2);
    CHECK(drawn().empty());
    close_toolbar();
    CHECK(drawn().empty());   // (cool's is not the saved preset)
    compiled();
    CHECK(drawn() == warm);
    publish_edit();
    runtime::list_changed();
    CHECK(drawn() == warm);
    compiled(false);
    CHECK(drawn() == warm);
    publish_edit();
    runtime::list_changed();
    CHECK(drawn() == warm);
    compiled();

    // An edit while the toolbar is open, nothing browsed.
    open_toolbar(2);
    publish_edit();
    runtime::list_changed();
    CHECK(drawn() == warm);
    close_toolbar();
    CHECK(drawn() == warm);
    compiled(false);
    CHECK(drawn() == warm);

    // A saved preset that does not compile leaves the last working one, also after a look at the toolbar.
    menu::settings({3, 0});
    compiled(false);
    CHECK(drawn() == warm);
    open_toolbar(3);
    close_toolbar();
    CHECK(drawn() == warm);
    menu::settings({2, 0});
    compiled();

    // The saved preset's place moves while another is previewed: the preview stays.
    open_toolbar(2);
    browse(3);
    compiled();
    publish({{"new", "n"}, {"warm", "w"}, {"cool", "c"}});
    runtime::list_changed();
    menu::follow_comparison(*packs());
    menu::settings({3, 0});
    CHECK(menu::comparison.preset == 4 && runtime::state().request.id == cool && drawn() == cool);

    // The previewed preset goes: the toolbar names another, and that one is previewed.
    publish({{"warm", "w"}});
    runtime::list_changed();
    menu::settings({2, 0});
    menu::follow_comparison(*packs());
    CHECK(menu::comparison.preset == 2 && menu::comparison.id == warm);
    CHECK(runtime::state().request.preset == 2 && runtime::state().request.id == warm);

    // With none left: User, its files listed and the user's one previewed.
    publish({});
    runtime::list_changed();
    menu::follow_comparison(*packs());
    CHECK(menu::comparison.preset == 1 && menu::comparison.id.empty());
    CHECK(menu::comparison.files_scanned && menu::comparison.files.size() == 1);
    CHECK(runtime::state().request.preset == 1 && runtime::state().request.name == "mine.ini");
    menu::settings({0, 0});
    close_toolbar();
    CHECK(runtime::state().request.preset == 0 && !runtime::enabled);
}

int main() {
    publish({{"warm", "one"}, {"cool", "blue"}});
    const auto first = packs();
    CHECK(out_lists == 0);   // (copied and given back)
    CHECK(first == packs());
    CHECK(first->last() == 3 && first->name(2) == "warm" && first->id(3) == "a/looks:cool");
    CHECK(first->name(0) == "Off" && first->name(1) == "User" && first->name(4).empty() && !first->packed(1));
    CHECK(read(*first, 2, "warm.fx") == "one");

    // A compile holds the first list and reads on while later lists come and go.
    std::atomic<bool> stop{false};
    std::atomic<int> reads{0};
    std::thread compile([first, &stop, &reads] {
        do {
            CHECK(read(*first, 2, "warm.fx") == "one");
            ++reads;
        } while (!stop);
    });
    for (int i = 0; i < 200; ++i) {
        publish({{"new", "n"}, {"warm", "edit " + std::to_string(i)}, {"cool", "blue"}});
        const auto next = packs();
        CHECK(read(*next, 3, "warm.fx") == "edit " + std::to_string(i));
        CHECK(read(*first, 2, "warm.fx") == "one");
    }
    while (!reads) std::this_thread::yield();
    stop = true;
    compile.join();

    choices();

    // A list's files go when the last holder of it does.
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
    CHECK(!ls::reshade::read_fx_file(root / "shaders" / "warm.fx", data));
    CHECK(out_lists == 0);
    std::puts("ReShade presets: swapped while held, and the choice followed");
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "g++"))
    args = parser.parse_args()
    game = (ROOT / "game" / "game.h").read_text(encoding="utf-8")
    start = game.index("typedef struct GameReshadeFile {")
    end = game.index("} GameReshadeList;") + len("} GameReshadeList;")
    structs = "\n".join(line for line in game[start:end].splitlines() if not line.startswith("//"))
    source = (VK / "reshade" / "fx_runtime.cpp").read_text(encoding="utf-8")
    toolbar = (VK / "menu" / "reshade.cpp").read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="reshade-hot-") as tmp:
        tmp = Path(tmp)
        (tmp / "vk_internal.h").write_text(STAND_IN % structs, encoding="utf-8")
        program = tmp / "hot.cpp"
        types = [block(source, marker) + ";" for marker in ("struct Request {", "struct Prepared {", "struct State {")]
        functions = [block(source, marker) for marker in (
            "void retire(State& s)", "static std::string request_key(", "static bool shows_active(",
            "static void adopt(", "static void request_preset(", "static void follow_list(State& s)")]
        parts = {
            "runtime": "\n".join(types + functions),
            "preview": block(source, "void select(int preset)") + "\n" +
                       block(source, "void preview_select(int preset, std::string user_file)") + "\n" +
                       block(source, "void preview_end(int saved_preset)"),
            "toolbar_types": block(toolbar, "enum CompareControl") + ";\n" + block(toolbar, "struct Comparison {"),
            "toolbar": block(toolbar, "void preview_preset()") + "\n" +
                       block(toolbar, "void follow_comparison(const reshade::Packs& list)"),
            "settings": block(toolbar, "MENU_SETTINGS(reshade,").replace(
                'MENU_SETTINGS(reshade, "reshade_preset", "reshade_user_pick")', "void settings(const Now& now)"),
        }
        program.write_text(PROGRAM % parts, encoding="utf-8")
        exe = tmp / "hot"
        subprocess.run([args.cxx, "-std=c++20", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-pthread", "-Wno-deprecated-declarations",
                        "-I", str(tmp), "-I", str(VK / "reshade"), str(program), str(VK / "reshade" / "fx_packs.cpp"),
                        str(VK / "reshade" / "fx_files.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
