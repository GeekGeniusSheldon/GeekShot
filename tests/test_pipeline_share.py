"""Save my pipeline list: the zip a player attaches to the "Submit your pipelines" issue (#14), made by the game
(longshot-game pipeline_share.rs, from the renderer's facts: settings/pipeline_list.cpp) and by the builders'
`longshot-builder share` (builder/crates/build-assets/src/share.rs). The zip, the checks of a list, the template and the
folders are the game crate's own tests (cargo test -p longshot-game pipeline_share). Source checks only, no game:

  - the game and the builder agree: the same fields, issue, file names and upscaler shares; the builder's names for the
    options are the menu's (share.rs's own tests check its report);
  - the list holds only pipelines the game drew: state_record() is reached only from draw() (never the precompile,
    predicted pipelines or the shipped list);
  - the menu's row (Debug tab, under Developer) saves it, opens nothing in a run without a window and uploads nothing.

python -I -B tests/test_pipeline_share.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GAME = ROOT / "game" / "crates" / "longshot-game" / "src"


class Share:
    """The builders' share (builder/crates/build-assets/src/share.rs): its constants, read from the source"""
    def __init__(self):
        src = (ROOT / "builder" / "crates" / "build-assets" / "src" / "share.rs").read_text(encoding="utf-8")

        def const(name):
            m = re.search(r"const %s: [^=]+= (.*?);\n" % name, src, re.S)
            assert m, "share.rs has no %s" % name
            return m.group(1)
        strings = lambda name: tuple(re.findall(r'"((?:[^"\\]|\\.)*)"', const(name)))
        self.ISSUE_URL, self.LIST, self.REPORT = (strings(n)[0] for n in ("ISSUE_URL", "LIST", "REPORT"))
        self.FIELDS, self.UPSCALERS, self.FRAMEGEN, self.HDR = (strings(n) for n in ("FIELDS", "UPSCALERS", "FRAMEGEN", "HDR"))
        self.PERCENT = tuple(int(x) for x in re.findall(r"\d+", const("PERCENT")))
        self.OUTPUTS = tuple((int(a), int(b)) for a, b in re.findall(r"\((\d+), (\d+)\)", const("OUTPUTS")))
        self.WHERE = next(f for f in self.FIELDS if f.startswith("Where you played"))


share = Share()

def decl_all(key):
    sys.path.insert(0, str(ROOT / "tests"))
    from area_settings import setting
    return setting(key)


def check_sources():
    mine_src = (GAME / "pipeline_share.rs").read_text(encoding="utf-8")

    def const(name):
        m = re.search(r"const %s: [^=]+= (.*?);\n" % name, mine_src, re.S)
        assert m, "pipeline_share.rs has no %s" % name
        return m.group(1)
    strings = lambda name: tuple(re.findall(r'"((?:[^"\\]|\\.)*)"', const(name)))
    for mine, theirs in (("ISSUE_URL", share.ISSUE_URL), ("LIST_NAME", share.LIST), ("REPORT_NAME", share.REPORT)):
        assert strings(mine)[0] == theirs, "the game's %s is not the builder's" % mine
    assert strings("FIELDS") == share.FIELDS, "the game's template fields are not the builder's"
    assert strings("UPSCALERS") == share.UPSCALERS, "the game's upscaler names are not the builder's"
    assert tuple(int(x) for x in re.findall(r"\d+", const("PERCENT"))) == share.PERCENT, "the Render resolution's shares differ"
    rows = (ROOT / "gpu" / "vk" / "upscaler_rows.h").read_text(encoding="utf-8")
    # the builder names the options as the menu does (#2434 f: their declarations, the graphics and hdr mods')
    sys.path.insert(0, str(ROOT / "scripts"))
    from devtools import mod_manifest
    decl = {s["id"]: s for m in ("graphics", "hdr") for s in mod_manifest.read(ROOT / "game" / "mods" / m).get("settings", [])}
    assert tuple(decl["dlss"]["options"]) == share.UPSCALERS, "the Upscaler's names differ from the menu's"
    # (frame_generation= in the options file as the renderer keeps it: 0 Off, 1 Auto, 2..8 Fixed at that multiplier: the
    # mode's choices and the multiplier's range, in x)
    mode, mult = decl["frame_generation"], decl["frame_generation_multiplier"]
    names = (*mode["options"][:2], *("%dx" % n for n in range(mult["min"], mult["max"] + 1)))
    assert mode["options"][2] == "Fixed" and mult.get("unit") == "x" and names == share.FRAMEGEN, \
        "Frame generation's names differ from the menu's"
    assert tuple(decl["hdr"]["options"]) == share.HDR, "HDR's names differ from the menu's"
    m = re.search(r"constexpr int kPercent\[\] = \{([^}]*)\}", rows)
    assert m and tuple(int(x) for x in m.group(1).split(",")) == share.PERCENT, "the Render resolution's shares differ"
    # (the sizes saved by number before: the game's own, then the ones offered where the screen's are not known)
    output = (ROOT / "game/crates/api/src/services/output.rs").read_text(encoding="utf-8")
    pairs = lambda text: tuple((int(a), int(b)) for a, b in re.findall(r"\((\d+), (\d+)\)", text))
    game = pairs(re.search(r"const GAME: Size = (\([^)]*\));", output).group(1))
    before = pairs(re.search(r"const BEFORE: \[Size; 5\] = \[(.*?)\];", output).group(1))
    assert game + before == share.OUTPUTS
    # the row: system/developer's button on the Developer page the Debug tab links to, of the menu mod's layout (its
    # place's section), labelled Save; its press the pipeline list module's RENDERER_ACTION; its value (Save, Saved, Not
    # saved) settings-host's from the renderer's status (pipeline_list)
    row = decl_all("save_pipeline_list")
    assert row and row["type"] == "button" and row.get("verb") == "Save" and row["place"]["tab"] == "debug", \
        "the menu has no Save my pipeline list row on the Debug tab"
    layout = (ROOT / "game" / "mods" / "menu" / "src" / "layout.ts").read_text(encoding="utf-8")
    assert row["place"].get("section") == "developer" and \
        '{ key: "developer", label: "Developer", from: { tab: "debug", section: "developer" }' in layout and \
        '{ link: "developer", opens: "developer", label: "Developer",' in layout, \
        "the row is not on the Debug tab's Developer page"
    assert '"save_pipeline_list" => match SHARE.get()' in \
        (ROOT / "game/crates/api/src/services/devices.rs").read_text(encoding="utf-8"), "a press does not save the list"
    said = [(r.get("when"), r.get("text")) for r in row.get("textWhen", [])]
    assert said == [("status.pipelineList == 2", "Saved"), ("status.pipelineList == 3", "Not saved"), (None, "Save")], \
        "the row's text is not Save, Saved or Not saved by its status"
    save = mine_src[mine_src.index("\nfn save() -> bool {"):]
    assert save.index("check_list(") < save.index("let zip = zip("), "the list is zipped before it is checked"
    assert save.index('"HOS_HEADLESS"') < save.index("platform::open("), "a run without a window would open the browser"
    assert "std::thread::Builder::new()" in mine_src[mine_src.index("pub fn press()"):mine_src.index("\nfn check_list(")], \
        "the save is not on a worker"
    platform = (GAME / "pipeline_share" / "platform.rs").read_text(encoding="utf-8")
    assert platform.count('"your home folder"') == 2, "the home folder is named on screen (the user's name)"
    assert '"WINDIR"' in platform, "explorer.exe is taken from the search path"
    assert "CLOSE_RANGE_CLOEXEC" in platform, "a desktop program can inherit the game's files"
    assert "wl-copy" not in platform + mine_src and "xclip" not in platform + mine_src, \
        "the clipboard is the game's own window's: the game starts no program for it"
    for word in ("WinHttp", "curl", "POST", "TcpStream"):
        assert word not in mine_src + platform, "Save my pipeline list uploads something (%s)" % word


def body_of(source, signature):
    at = source.find(signature)
    assert at >= 0, signature + " is missing"
    body = source[at:]
    return body[:body.index("\n}\n")]


def check_drawn_only():
    """The list a player shares holds only pipelines the game drew on that PC: longshot_pipeline_states.bin gets a record only from
    state_record(), which only pipeline_note() calls, and only with the draw's colour types, which only graphics_pipeline() passes,
    which only draw() calls. The precompile's notes, predicted pipelines (predict_run, vk_predict.cpp) and the shipped list never
    reach it"""
    draw = (ROOT / "gpu" / "vk" / "vk_draw.cpp").read_text(encoding="utf-8")
    others = {p.name: p.read_text(encoding="utf-8", errors="replace") for p in (ROOT / "gpu" / "vk").glob("*.cpp") if p.name != "vk_draw.cpp"}
    for name, text in others.items():
        assert "state_record(" not in text and "state_file" not in text, "%s writes the pipeline state list" % name
    calls = [m.start() for m in re.finditer(r"(?<![\w:])state_record\(", draw)]
    defs = [m.start() for m in re.finditer(r"\nvoid state_record\(", draw)]
    callers = [c for c in calls if not any(d < c < d + 20 for d in defs)]
    note = body_of(draw, "bool pipeline_note(")
    assert len(callers) == 1 and note.count("if (color_types) state_record(") == 1, \
        "state_record() is called from somewhere other than pipeline_note(), with the draw's colour types"
    # pipeline_note with colour types (a 6th argument): only graphics_pipeline()
    def top_args(text):   # (the arguments at the call's own level)
        n, depth = 1, 0
        for ch in text:
            depth += ch in "([{" and 1 or ch in ")]}" and -1 or 0
            n += ch == "," and depth == 0
        return n
    six = [m for m in re.finditer(r"pipeline_note\(([^;]*)\);", draw) if top_args(m.group(1)) >= 6 and "uint64_t key" not in m.group(1)]
    gp = body_of(draw, "PipeEntry* graphics_pipeline(")
    assert len(six) == 1 and six[0].group(0) in gp, "pipeline_note() gets colour types from outside graphics_pipeline()"
    users = [m.start() for m in re.finditer(r"(?<![\w:*])graphics_pipeline\(", draw)]
    users = [u for u in users if draw[max(0, u - 12):u] != "PipeEntry* " and not draw[max(0, u - 11):u].endswith("PipeEntry* ")]
    d = body_of(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    # (and a Ray tracing row's lit variant's, in draw() too: its pipelines are noted in no list, vk_rt_lit.cpp)
    lit = d.count("graphics_pipeline(*variant, ")
    assert lit == 1 and "(p.rt_gi || p.rt_refl) ? false : pipeline_note(" in gp, \
        "a lit variant's pipeline is not asked for in draw(), or would be noted in the state lists"
    assert len(users) == 2 and d.count("graphics_pipeline(") == 2, "graphics_pipeline() is reached from outside draw()"
    for fn in ("void precompile_run(", "void state_list_prepare("):
        if fn in draw:
            b = body_of(draw, fn)
            assert "state_record(" not in b and "graphics_pipeline(" not in b, fn + " can write the list"
    # records are written in state_record() alone (state_open_locked writes a new list's header), and a compute program's in
    # state_record_compute(), which only dispatch() calls, at the program's first dispatch (tests/test_pipeline_state_computes.py)
    writes = [m.start() for m in re.finditer(r"fwrite\([^;]*state_file", draw)]
    spans = []
    for fn in (r"\nvoid state_record\([^;{]*\) \{", r"\nvoid state_open_locked\(\) \{", r"\nvoid state_record_compute\(uint64_t key\) \{"):
        m = re.search(fn, draw)
        assert m, fn
        spans.append((m.start(), draw.index("\n}\n", m.start())))
    assert writes and all(any(a <= w < b for a, b in spans) for w in writes), "the list is written outside state_record()"
    assert "fwrite(&r, sizeof r, 1, state_file)" in draw[spans[0][0]:spans[0][1]]
    computes = [m.start() for m in re.finditer(r"(?<![\w:])state_record_compute\(", draw)]
    d = body_of(draw, "void dispatch(VkCommandBuffer cmd, NvnState& s, uint32_t x, uint32_t y, uint32_t z, uint64_t indirect,")
    assert len(computes) == 2 and d.count("state_record_compute(p.key)") == 1, "a compute record is written outside dispatch()"
    assert all("state_record_compute(" not in text for text in others.values()), "another file writes compute records"


def main():
    check_sources()
    check_drawn_only()
    print("PASS: the game's and the builder's share agree; only drawn pipelines are listed; the row saves, uploads nothing")


if __name__ == "__main__":
    main()
