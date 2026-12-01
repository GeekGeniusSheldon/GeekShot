"""The DLSS FG through row (gpu/vk/menu/framegen.cpp): who runs NVIDIA DLSS Frame Generation's frames, NVIDIA Streamline or
NVIDIA's NGX, chosen in the game. Game-free.

With NVIDIA Streamline's files beside longshot.exe, Streamline made DLSS FG's frames whenever the saved rows asked for them
(Frame generation Fixed, by DLSS FG, NVIDIA DLSS or DLAA): the only way to have NGX make them was RX_VK_DLSSG=0 in
longshot_env.txt. Now the row chooses, where both can run (Streamline's files pass dlssg_load's checks, and NGX's DLSS-G
runtime is in a folder NGX looks in) and DLSS FG is chosen. Streamline starts before Vulkan from the options file as saved,
so a change applies after a restart, said by this row alone. Checked here:
- a saved dlss_fg_through=1 keeps Streamline from starting where it would start otherwise (vk_dlssg.cpp saved_rows, with
  dlssg_rules.h: compiled), and the start says so in the log; RX_VK_DLSSG=0 still wins over the row;
- NGX's DLSS-G runtime is looked for in the folders NGX looks in (vk_dlss.cpp dlss_fg_runtime_found: compiled, with
  folders of its own);
- the row: its key, its place after Frame generation by, its restart (its own restart value, which the Frame generation by
  row's leaves out), shown only where dlssg_through_row says, locked with its line saying why (RX_VK_DLSSG=0, Frame
  generation's Auto, an Upscaler Streamline is not started with), its texts and lines (compiled), every line among its
  variants;
- the rows as they run carry it (rows_now), Streamline's signature is the same check dlssg_load makes;
- every translation table has the new texts, and the docs and the switch table name the row.
The rules themselves (dlssg_rules.h through_row, through_restart) are tests/dlssg_rules_test.cpp's.

    python -I -B tests/test_dlss_fg_through.py [--cxx g++]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import between, block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

# (the row's own texts, each translated in every table of gpu/vk/menu_i18n.h)
TEXTS = (
    "DLSS FG through",
    "Who runs NVIDIA DLSS Frame Generation: NVIDIA Streamline, which shows its frames at even times with its own Reflex, or "
    "NVIDIA's NGX, as in a game without Streamline. Streamline runs at a Fixed multiplier with NVIDIA DLSS or DLAA. Shown "
    "where both can run. Applies after a restart.",
    "NVIDIA's NGX makes DLSS FG's frames, as in a game without NVIDIA Streamline.",
    "After a restart, NVIDIA's NGX makes DLSS FG's frames. Until then, NVIDIA Streamline makes them.",
    "NVIDIA Streamline makes a Fixed multiplier's frames only: choose Fixed on the Frame generation row for it.",
)
SL_MAKES = ("NVIDIA DLSS Frame Generation through NVIDIA Streamline: made from the Upscaler's depth and motion, and shown at "
            "even times.")
SL_STARTS = ("After a restart, NVIDIA Streamline makes DLSS FG's frames and shows them at even times. Until then, NVIDIA's "
             "NGX makes them.")
SL_UPSCALER = ("With this Upscaler NVIDIA's NGX makes these frames, without NVIDIA Streamline's even pacing: choose NVIDIA "
               "DLSS or DLAA for it.")
SWITCH = "RX_VK_DLSSG=0 is set: it chooses for this run."
STUBS = "\n#else  // (no Streamline SDK in this build"   # (vk_dlssg.cpp: the stubs of a build without Streamline after it)


def need(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def read(path):
    return path.read_text(encoding="utf-8")


def compile_run(cxx, source, runs, tmp, name, flags=()):
    """source built once; each of runs (args, env) run, its output's lines returned"""
    cpp, exe = Path(tmp) / (name + ".cpp"), Path(tmp) / name
    cpp.write_text(source, encoding="utf-8")
    subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", *flags, "-I", str(VK), str(cpp), "-o", str(exe)], check=True)
    out = []
    for args, env in runs:
        r = subprocess.run([str(exe), *args], check=True, capture_output=True, text=True, encoding="utf-8", env=env)
        out.append(r.stdout.splitlines())
    return out


# vk_dlssg.cpp's saved_rows, the rows as the start reads them from the options file, with dlssg_rules.h's starts()
START_FIXTURE = r"""
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "dlssg_rules.h"
namespace mkwvk {
std::string g_options;
std::string options_path() { return g_options; }
/* SAVED_ROWS */
}  // namespace mkwvk
int main(int, char** argv) {
    mkwvk::g_options = argv[1];
    mkwvk::dlssg_rules::Start s;
    s.built = true;
    s.killed = argv[2][0] == '1';   // (RX_VK_DLSSG=0)
    mkwvk::saved_rows(s);
    std::printf("%d\n", mkwvk::dlssg_rules::starts(s) ? 1 : 0);
}
"""

# vk_dlss.cpp's dlss_fg_runtime_found with the folders NGX looks in (runtime_dirs), the game folder the fixture's
RUNTIME_FIXTURE = r"""
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
namespace fs = std::filesystem;
fs::path g_game;
fs::path game_dir() { return g_game; }
#ifdef _WIN32
fs::path env_path(const wchar_t* name) {
    const wchar_t* e = _wgetenv(name);
    return e && *e ? fs::path(e) : fs::path();
}
#else
fs::path env_path(const char* name) {
    const char* e = getenv(name);
    return e && *e ? fs::path(e) : fs::path();
}
#endif
/* NAMES */
/* DIRS */
/* FOUND */
int main(int, char** argv) {
    g_game = argv[1];
    std::printf("%d\n", dlss_fg_runtime_found() ? 1 : 0);
}
"""

# menu/framegen.cpp's texts, line, shown and locked for the row, with stand-ins for what Streamline's code says
ROW_FIXTURE = r"""
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include "dlssg_rules.h"
namespace mkwvk {
struct Options { int dlss_fg_through = 0; } opts;
int row_now = dlssg_rules::THROUGH_HIDDEN, restart_now = 0, restart_by = 0;
int dlssg_through_row() { return row_now; }
int dlssg_through_restart() { return restart_now; }
int dlssg_restart_needed() { return restart_by; }   // (the Frame generation by row's restart)
int unavailable = 0;
constexpr int FG_SKIP_NONE = 0;
int dlss_fg_unavailable() { return unavailable; }
/* ROW */
}  // namespace mkwvk
using namespace mkwvk;
int main() {
    static const char* const rows[] = {"hidden", "switch", "auto", "upscaler", "choice"};
    for (int row = 0; row < 5; row++)
        for (int restart = 0; restart <= 1; restart++)
            for (int v = 0; v <= 1; v++) {
                row_now = row, restart_now = restart, opts.dlss_fg_through = v;
                const char* locked = through_locked();
                std::printf("%s %d %d\t%d\t%s\t%s\t%s\n", rows[row], restart, v, through_shown() ? 1 : 0,
                            tx_dlss_fg_through(v), locked ? locked : "-", hn_dlss_fg_through(v, -1));
            }
    restart_now = 0, restart_by = 1;   // (the Frame generation by row's restart, this row a choice)
    for (int v = 0; v <= 1; v++) {
        row_now = dlssg_rules::THROUGH_CHOICE, opts.dlss_fg_through = v;
        std::printf("by %d\t%s\n", v, hn_dlss_fg_through(v, -1));
    }
    for (int v = 0; v <= 1; v++)
        for (int k = 0; const char* h = hn_dlss_fg_through(v, k); k++) std::printf("variant %d\t%s\n", v, h);
    unavailable = 1;
    for (int row = 1; row < 5; row++) {
        row_now = row;
        for (int v = 0; v <= 1; v++)
            std::printf("recovery %d %d\t%s\n", row, v, hn_dlss_fg_through(v, -1));
    }
}
"""


def streamline_part():
    """vk_dlssg.cpp's code with Streamline (LONGSHOT_SL), not its stubs"""
    return read(VK / "vk_dlssg.cpp").split(STUBS, 1)[0]


def check_start(cxx, tmp):
    sl = streamline_part()
    source = START_FIXTURE.replace("/* SAVED_ROWS */", block(sl, "void saved_rows(dlssg_rules::Start& s) {"))
    asking = "frame_generation=2\nframe_generation_by=0\ndlss=1\n"
    files = {"default": asking, "streamline": asking + "dlss_fg_through=0\n", "ngx": asking + "dlss_fg_through=1\n",
             "ngx-first": "dlss_fg_through=1\n" + asking, "out-of-range": asking + "dlss_fg_through=9\n"}
    env = {k: v for k, v in os.environ.items() if k != "RX_VK_FRAMEGEN_MULT"}
    runs, names = [], []
    for name, text in files.items():
        path = Path(tmp) / ("options-" + name + ".ini")
        path.write_text(text, encoding="utf-8")
        for killed in ("0", "1"):
            runs.append(([str(path), killed], env))
            names.append((name, killed))
    said = dict(zip(names, (lines[0] for lines in compile_run(cxx, source, runs, tmp, "start"))))
    need(said[("default", "0")] == "1", "the start: Streamline does not start for Fixed 2x by DLSS FG with DLSS saved")
    need(said[("streamline", "0")] == "1", "the start: dlss_fg_through=0 (Streamline) keeps Streamline from starting")
    need(said[("ngx", "0")] == "0" and said[("ngx-first", "0")] == "0",
         "the start: a saved dlss_fg_through=1 (NGX) still starts Streamline: the DLSS FG through row is not read from "
         "the options file before Vulkan (vk_dlssg.cpp saved_rows), so NGX can be chosen only with RX_VK_DLSSG=0")
    need(said[("out-of-range", "0")] == "0", "the start: a hand-edited dlss_fg_through past 1 is not held at NGX (1)")
    need(all(said[(name, "1")] == "0" for name in files), "the start: RX_VK_DLSSG=0 no longer wins over the row")
    # (said in the log where the row alone keeps it out, before the rule's early return; the signature's answer kept)
    load = block(sl, "PFN_vkGetInstanceProcAddr dlssg_load() {")
    said_at = load.find("if (s.could && dlssg_rules::through_keeps_out(s.start))")
    need(0 <= said_at < load.find("if (!dlssg_rules::starts(s.start) || !s.could) return nullptr;") and
         "the DLSS FG through row chooses NVIDIA's NGX" in load,
         "dlssg_load: the log does not say that the DLSS FG through row keeps Streamline out")
    need(0 <= load.find("s.signature.store(signature ? 1 : 0") < load.find("LoadLibraryW(path.c_str())"),
         "dlssg_load: the signature's answer is not kept for the menu's check (signed_ok)")
    # (a saved NGX without NGX's DLSS-G runtime is Streamline, before the rule decides: the launcher's builds share one
    # options file, and one built without nvngx_dlssg.dll would otherwise lose DLSS FG's frames with the row hidden)
    ignored = load.find("if (s.start.through == dlssg_rules::kThroughNgx && !dlss_fg_runtime_found()) {")
    need(0 <= ignored < said_at and "s.start.through = dlssg_rules::kThroughStreamline;" in load[ignored:said_at] and
         "no nvngx_dlssg.dll is in NGX's folders" in load[ignored:said_at],
         "dlssg_load: a saved NGX keeps Streamline out where NGX's DLSS-G runtime is not there")
    # (not started with its files there: the signature on a thread of its own, never on the menu's: signed_ok reads it)
    spawn = load.find("if (s.could && !s.start.prepare_only && !dlssg_rules::starts(s.start))\n        std::thread([path] {")
    need(0 <= spawn < load.find("if (!dlssg_rules::starts(s.start) || !s.could) return nullptr;") and
         "verifyEmbeddedSignature(path.c_str())" in load[spawn:spawn + 300] and ".detach();" in load[spawn:spawn + 300],
         "dlssg_load: NVIDIA's signature is not checked on a thread of its own where Streamline does not start")
    need(block(sl, "bool signed_ok(const State& s) {").count("verifyEmbeddedSignature") == 0,
         "signed_ok: WinTrust runs on the menu's thread (the present thread, its lock held)")


def check_runtime(cxx, tmp):
    ngx = read(VK / "vk_dlss.cpp").split("#else  // (no NGX SDK", 1)[0]   # (with NGX, not its stubs)
    source = (RUNTIME_FIXTURE
              .replace("/* NAMES */", between(ngx, "#ifdef _WIN32\nconstexpr const char* kFgRuntime =", "// (DLSS-G's sets"))
              .replace("/* DIRS */", block(ngx, "std::vector<fs::path> runtime_dirs(const fs::path& game) {"))
              .replace("/* FOUND */", block(ngx, "bool dlss_fg_runtime_found() {")))
    windows = os.name == "nt"   # (the fixture is built for this PC: its _WIN32 branch on Windows)
    name = "nvngx_dlssg.dll" if windows else "libnvidia-ngx-dlssg.so.310.4.0"
    base = Path(tmp) / "folders"
    env = {k: v for k, v in os.environ.items() if k not in ("RX_VK_DLSS_DIR", "LOCALAPPDATA", "XDG_DATA_HOME")}
    games = {}
    for case in ("none", "dlss-only", "empty", "game", "user", "switch"):
        game = base / case
        (game / "ngx").mkdir(parents=True)
        games[case] = game
    (games["dlss-only"] / "ngx" / ("nvngx_dlss.dll" if windows else "libnvidia-ngx-dlss.so.310.4.0")).write_bytes(b"x")
    (games["empty"] / "ngx" / name).write_bytes(b"")
    (games["game"] / "ngx" / name).write_bytes(b"x")
    switch_dir = base / "switch-folder"
    switch_dir.mkdir()
    (switch_dir / name).write_bytes(b"x")
    runs = []
    for case, game in games.items():
        e = dict(env)
        user = base / (case + "-user")   # (%LOCALAPPDATA% on Windows, $XDG_DATA_HOME on Linux: the user's folder, each its own)
        e["LOCALAPPDATA" if windows else "XDG_DATA_HOME"] = str(user)
        if case == "switch":
            e["RX_VK_DLSS_DIR"] = str(switch_dir)
        if case == "user":
            folder = user / ("Longshot" if windows else "longshot") / "ngx"
            folder.mkdir(parents=True)
            (folder / name).write_bytes(b"x")
        runs.append(([str(game)], e))
    found = dict(zip(games, (lines[0] for lines in compile_run(cxx, source, runs, tmp, "runtime", ("-Wno-unused",)))))
    need(found == {"none": "0", "dlss-only": "0", "empty": "0", "game": "1", "user": "1", "switch": "1"},
         "dlss_fg_runtime_found: NGX's DLSS-G runtime is not found exactly where NGX looks for it (the game folder's ngx, "
         "the user's folder, RX_VK_DLSS_DIR), a file with something in it: %s" % found)


def check_row(cxx, tmp):
    fg = read(VK / "menu" / "framegen.cpp")
    row_code = "\n".join((block(fg, "const char* tx_dlss_fg_through(int v) {"),
                          block(fg, "const char* hn_dlss_fg_through(int v, int variant) {"),
                          block(fg, "bool through_shown() {"), block(fg, "const char* through_locked() {")))
    out = compile_run(cxx, ROW_FIXTURE.replace("/* ROW */", row_code), [([], None)], tmp, "row")[0]
    cases, variants = {}, {0: [], 1: []}
    for line in out:
        key, *rest = line.split("\t")
        if key.startswith("variant "):
            variants[int(key.split()[1])].append(rest[0])
        else:
            cases[key] = rest   # (shown, text, locked, line)
    for restart in (0, 1):
        for v in (0, 1):
            k = " %d %d" % (restart, v)
            need(cases["hidden" + k][0] == "0", "the row is shown where dlssg_through_row hides it")
            for row in ("switch", "auto", "upscaler", "choice"):
                need(cases[row + k][0] == "1", "the row is not shown at %s" % row)
            need(cases["choice" + k][2] == "-", "the row is locked where it has a choice")
            need(cases["choice" + k][1] == ("NGX" if v else "Streamline"), "the row's choice does not read its value")
            need(cases["switch" + k][1] == "NGX", "with RX_VK_DLSSG=0 the row does not read NGX, which makes the frames")
            for row, line in (("switch", SWITCH), ("auto", TEXTS[4]), ("upscaler", SL_UPSCALER)):
                need(cases[row + k][2] == line and cases[row + k][3] == line,
                     "the row at %s is not locked with its line saying why (%r)" % (row, cases[row + k][2]))
    need(cases["choice 0 0"][3] == SL_MAKES and cases["choice 0 1"][3] == TEXTS[2], "the row's line is not its choice's")
    need(cases["choice 1 1"][3] == TEXTS[3], "the row at NGX waiting for the restart does not say Streamline makes them "
                                             "until then")
    need(cases["choice 1 0"][3] == SL_STARTS, "the row at Streamline waiting for the restart does not say NGX makes them "
                                              "until then")
    # (the Frame generation by row's restart, this row a choice: Frame generation turned on with Streamline not started
    # makes NGX's frames until the restart, so the line says that, not the choice's own)
    need(cases["by 0"][0] == SL_STARTS and cases["by 1"][0] == TEXTS[3],
         "the row's line at a choice does not say who makes the frames until the Frame generation by row's restart")
    for row in (3, 4):
        for v in (0, 1):
            need(cases["recovery %d %d" % (row, v)][0] ==
                 "DLSS FG is unavailable through NGX in this run. Try Streamline with Fixed and NVIDIA DLSS or DLAA after a restart.",
                 "recovery: the row must explain that NGX cannot make DLSS FG in this run")
    for v in (0, 1):
        need(cases["by %d" % v][0] in variants[v], "a line the row shows is not among its variants (measure_help's room)")
        shown = {c[3] for k, c in cases.items() if k.endswith(" %d" % v) and c[0] == "1"}
        need(shown <= set(variants[v]), "a line the row shows is not among its variants (measure_help's room): %s"
             % sorted(shown - set(variants[v])))

    # (the row as described: its key and value, a restart of its own, shown and locked by its hooks, after Frame
    # generation by)
    need('.row({.key = "dlss_fg_through",' in fg, "menu/framegen.cpp: no DLSS FG through row (key dlss_fg_through)")
    row = between(fg, '.row({.key = "dlss_fg_through",', '.row({.key = "frame_rate_cap",')
    for part in ('.label = "DLSS FG through"', ".value = &opts.dlss_fg_through", ".lo = 0, .hi = 1",
                 '.choices = {"Streamline", "NGX"}', ".restart = true,", ".preset_exempt = true,",
                 ".shown = MENU_HOOK(through_shown)", ".locked = MENU_HOOK(through_locked)",
                 ".hint = MENU_HOOK(hn_dlss_fg_through)",
                 ".restart_value = MENU_HOOK([](int) { return dlssg_through_restart(); })"):
        need(part in row, "menu/framegen.cpp: the DLSS FG through row lacks %s" % part)
    need(fg.find('.key = "frame_generation_by"') < fg.find('.key = "dlss_fg_through"') < fg.find('.key = "frame_rate_cap"'),
         "menu/framegen.cpp: the DLSS FG through row is not right after Frame generation by")
    need("int dlss_fg_through = 0;" in read(VK / "vk_menu.h"), "vk_menu.h: no dlss_fg_through option, Streamline by default")


def check_wiring():
    sl = streamline_part()
    rows = block(sl, "dlssg_rules::Start rows_now(const State& s) {")
    need("now.through = dlssg_rules::through_saved(opts.dlss_fg_through," in rows and "dlss_fg_runtime_found()" in rows,
         "rows_now: the DLSS FG through row is not among the rows as they are, NGX only with its runtime (as the start)")
    need('strncmp(line, "dlss_fg_through=", 16)' in block(sl, "void saved_rows(dlssg_rules::Start& s) {"),
         "saved_rows: the DLSS FG through row's line is not read")
    needed = block(sl, "int dlssg_restart_needed() {")
    need("dlssg_rules::restart_needed(run, could, rows_now(s)) && !dlssg_through_restart()" in needed,
         "dlssg_restart_needed: the Frame generation by row also says After restart for the DLSS FG through row's restart")
    own = block(sl, "int dlssg_through_restart() {")
    need(own.split("{", 1)[1].lstrip().startswith("if (!dev.device) return 0;") and
         "if (dlssg_through_row() == dlssg_rules::THROUGH_HIDDEN) return 0;" in own and
         "dlssg_rules::through_restart(run_of(s), through_could(s), rows_now(s), s.start.through)" in own,
         "dlssg_through_restart: not dlssg_rules.h's rule on the restart's start and could, not 0 before the device, or "
         "a hidden row's restart")
    need("dlssg_rules::through_could(streamline_files(s), dlss_fg_unavailable() == FG_SKIP_NONE, dlss_why() == DLSS_OK,"
         in block(sl, "bool through_could(const State& s) {"),
         "through_could: not dlssg_rules.h's rule on Streamline's files, NGX's answer and DLSS's")
    row = block(sl, "int dlssg_through_row() {")
    first = row.find("if (dlssg_rules::through_row(true, now) == dlssg_rules::THROUGH_HIDDEN)")
    need(0 <= first < row.find("const bool files = streamline_files(s);") <
         row.find("files && dlssg_rules::through_offered(files,") and
         re.search(r"dlss_fg_runtime_found\(\),\s*s\.start\.through\)", row) and
         "return dlssg_rules::through_row(offered, now);" in row,
         "dlssg_through_row: not the rows first, then offered from Streamline's files and NGX's DLSS-G runtime (or a "
         "start at NGX)")
    need("signed_ok(s)" in block(sl, "bool could_start(const State& s) {") and
         "signed_ok(s)" in block(sl, "bool streamline_files(const State& s) {"),
         "could_start: Streamline's files are not checked for NVIDIA's signature, as dlssg_load checks them")
    stubs = read(VK / "vk_dlssg.cpp").split(STUBS, 1)[1]
    for stub in ("int dlssg_through_row() { return 0; }", "int dlssg_through_restart() { return 0; }"):
        need(stub in stubs, "vk_dlssg.cpp: a build without Streamline shows the row (%s)" % stub)
    need("bool dlss_fg_runtime_found() { return false; }" in read(VK / "vk_dlss.cpp").split("#else  // (no NGX SDK", 1)[1],
         "vk_dlss.cpp: a build without NGX finds NGX's DLSS-G runtime")


def check_texts():
    src = read(VK / "menu_i18n.h")
    tables = dict(re.findall(r'inline constexpr Entry (k\w+)\[\] = \{\n(.*?)\n\};', src, re.S))
    need(len(tables) == 13, "menu_i18n.h: not 13 tables")
    for name, body in tables.items():
        pairs = dict(re.findall(r'^    \{"((?:[^"\\]|\\.)*)", "((?:[^"\\]|\\.)*)"\},$', body, re.M))
        for text in TEXTS:
            need(text in pairs and pairs[text] and pairs[text] != text, "%s: %r is not translated" % (name, text))
    fg = read(VK / "menu" / "framegen.cpp")
    joined = re.sub(r'"\s*\n\s*"', "", fg)
    for text in TEXTS + (SL_MAKES, SL_STARTS, SL_UPSCALER):
        need('"%s"' % text in joined, "menu/framegen.cpp: the row does not say %r" % text)
    docs = read(ROOT / "docs" / "user" / "graphics-and-controls.md")
    need(re.search(r"^\| \| DLSS FG through \|", docs, re.M), "graphics-and-controls.md: the settings table has no DLSS FG "
                                                              "through line")
    need("**DLSS FG through**" in docs, "graphics-and-controls.md: the Frame generation text does not name DLSS FG through")
    need("DLSS FG through" in read(ROOT / "docs" / "user" / "advanced.md"),
         "advanced.md: RX_VK_DLSSG=0 is still the only way named to keep Streamline out")
    switch = re.search(r"^SW\(RX_VK_DLSSG, .*$", read(VK / "switches.def"), re.M)
    need(switch and "DLSS FG through" in switch.group(0), "switches.def: RX_VK_DLSSG does not say it wins over the row")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    with tempfile.TemporaryDirectory(prefix="dlss-fg-through-") as tmp:
        check_start(a.cxx, tmp)   # (first: on main a saved NGX still starts Streamline)
        check_runtime(a.cxx, tmp)
        check_row(a.cxx, tmp)
    check_wiring()
    check_texts()
    print("OK: the DLSS FG through row chooses Streamline or NGX for the next start")


if __name__ == "__main__":
    main()
