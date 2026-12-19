# The pipeline tour (scripts/pipeline_tour.py and scripts/tours/) without the game: its wiring in the game's sources,
# routes, presses, command line, lists, the bridge, memory guard, renderer profile and game copy.
from tests.py.support import ROOT, load, symlink
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock


from devtools import mod_manifest
TOUR = ROOT / "scripts" / "pipeline_tour.py"
bridge = drive = lists = memory = route = vkprofile = None   # (the client and the tour's parts: main imports them)

def tour_source():
    return "".join(p.read_text(encoding="utf-8") for p in [TOUR] + sorted((ROOT / "scripts" / "tours").glob("*.py")))

def menu_sources():
    vk = ROOT / "gpu" / "vk"
    files = sorted((vk / "settings").glob("*.cpp")) + [vk / n for n in ("vk_stats.cpp", "vk_startup.cpp", "vk_drs.cpp",
                                                                       "vk_auto.cpp", "settings/module.h")]
    return "\n".join(p.read_text(encoding="utf-8-sig") for p in files + [ROOT / "game/crates/api/src/services/renderer_reasons.rs"])

def fail(why):
    raise AssertionError(why)

def text(path):
    return (ROOT / path).read_text(encoding="utf-8")

def source(tour, a):
    debug, travel = text("game/crates/game-core/src/debug.rs"), text("game/crates/game-core/src/travel.rs")
    hid, menu, ctl_c = text("host/nn_hid.c"), menu_sources(), text("host/control.c")
    cheats = text("game/mods/cheats/src/debug_tab.rs")
    assert (not ("Ask::Teleport(i) => code = Action::Teleport(i).code()," not in debug or "code = AGE_ACTION;" not in debug or \
            "Action::Teleport(i) => TELEPORT_ACTION + i as i32," not in debug)), "game/crates/game-core's debug.rs no longer takes the bridge's teleport and age switch as the Debug tab's actions"
    for cmd in ("teleport", "age", "status", "wait", "sequence", "press", "quit"):
        assert not ('!strcmp(cmd, "%s")' % cmd not in ctl_c), "host/control.c has no %s command" % cmd
    tap = text("game/crates/game-core/src/state_tap.rs")
    assert (not ('buf_puts(&b, ",\\"game\\":");' not in ctl_c or '"{\\"event\\":%s,\\"loading\\":%s,\\"age\\":\\"%s\\"}"' not in ctl_c or \
            'const char *keys[] = {"event", "loading", "age"};' not in ctl_c)), "host/control.c's status no longer says the game's event, loading and age, which the tour waits on"
    for field in ('l.put_str(",\\"event\\":");', 'l.put_str(",\\"loading\\":");', 'l.put_str(",\\"age\\":");'):
        assert not (field not in tap), "the state tap's sample no longer has %s, which status's game passes on" % field
    assert not ('strcmp(units, "hos")' not in ctl_c or 'const JNode *list = j_get(d, req, "steps");' not in ctl_c), "host/control.c's sequence no longer takes HOS_INPUT_SCRIPT's units or steps (the tour's presses)"
    assert not ('"refused"' not in ctl_c or '"cancelled"' not in ctl_c), "host/control.c no longer replies refused or cancelled"
    refusals = travel.split("pub enum Refusal {", 1)[1].split("\n}\n", 1)[0]
    whys = re.findall(r'#\[error\("([^"]+)"\)\]', refusals)
    assert whys, "game/crates/game-core's travel.rs teleport refusals not found"
    for why in whys:
        permanent = any(p in why for p in drive.PERMANENT)
        transient = any(w in why for w in ("event is playing", "map is loading", "in progress", "not there yet"))
        assert not (permanent == transient), "a teleport refusal neither asked again nor given up on, or both: %r" % why
    assert re.search(r'if \(!strncmp\(line, "!cheat ", 7\)\) game_live_cheat\(atoi\(line \+ 7\)\)', hid), "host/nn_hid.c's live input no longer reads \"!cheat <action>\""
    assert not ("TELEPORT_ACTION + i32::try_from(game_core::travel::menu_destination(i as usize)" not in cheats or a["teleport"] != 1000), "the cheats mod's Teleport and TELEPORT_ACTION (%d) differ" % a["teleport"]
    assert not ("SWITCH_AGE => AGE_ACTION" not in cheats or a["age"] != 999), "the cheats mod's Switch age and AGE_ACTION (%d) differ" % a["age"]
    entries = [(re.search(r'"([^"]+)"', e).group(1), child) for e, (child, _) in zip(route.destinations(travel), route.bancs(travel))]
    assert not ([label for label, _ in entries] != [name for name, _ in a["teleports"]]), ("the teleport names and game/crates/game-core's travel.rs DESTINATIONS differ:\n%s\n%s" % (
            [label for label, _ in entries], [name for name, _ in a["teleports"]]))
    for (label, child), (_, adult_only) in zip(entries, a["teleports"]):
        assert not ((child is None) != adult_only), "%s: adult only in the menu %s, no child map in the table %s" % (label, adult_only, child is None)
    assert not (len(a["bancs"]) != len(a["teleports"]) or any((child is None) != only for (child, _), (_, only) in zip(a["bancs"], a["teleports"]))), "the destinations' maps and the teleport list differ"
    assert 0 < a["dungeons"] < len(a["teleports"]), "the teleport list's Dungeons section not found (game/mods/cheats/debug.json teleportSections)"
    hour = re.search(r"pub const HOUR_ACTION: i32 = (\d+);", debug)
    assert (not (not hour or int(hour.group(1)) != route.TIME_ACTION or "(HOUR_ACTION..HOUR_ACTION + 24).contains(&code)" not in debug or \
            "Some(Action::SetHour((code - HOUR_ACTION) as u32))" not in debug)), "game/crates/game-core's debug.rs clock action is not TIME_ACTION + hour"
    names = list(a["items"])
    for must in ("Item_Bomb", "Item_Hookshot", "Item_Longshot", "Item_Arrow_Fire", "Item_DinFire", "Weapon_Range_Bow",
                 "Item_Ocarina_Time"):
        assert not (must not in a["items"]), "%s is not in the inventory list" % must
    assert (not (a["items"][names[0]][0] != 0 or a["items"]["Item_Bomb"][1] != 1 or a["items"]["Item_Longshot"][1] != 0 or \
            a["items"]["Item_Hookshot"][1] != 0 or a["items"]["Item_Hookshot"][0] + 1 != a["items"]["Item_Longshot"][0])), "the inventory's indices or kinds are read wrong: %s" % list(a["items"].items())[:16]
    unlock = route.items_unlock(a)
    count = len(a["items"])
    by_index = {i: name for name, (i, _) in a["items"].items()}
    for n in unlock:
        item, op = divmod(n - a["item"], 256)
        assert not (not 0 <= item < count or item not in by_index or not (op == 200 or 0 < op - 64 <= 63)), "an inventory action out of range: %d" % n
    assert not (any(n.startswith(route.QUEST_ITEMS) for n in [by_index[(x - a["item"]) // 256] for x in unlock])), "the quest items (the story's flags) are given"
    env_src = "".join(text(p) for p in ("host/nn_vi.c", "host/nn_hid.c", "host/pad_sdl.c", "host/nn_audio.c", "host/hos_main.c",
                                        "host/nn_applet.c", "host/display.c")) + menu + \
        "".join(p.read_text(encoding="utf-8", errors="replace") for p in (ROOT / "gpu" / "vk").glob("*.cpp")) + \
        "".join(p.read_text(encoding="utf-8", errors="replace") for top in ("game/crates", "game/mods")
                for p in sorted((ROOT / top).rglob("*.rs")))   # (the game side's switches)
    for name in list(tour.BASE_ENV) + ["LONGSHOT_SET", "HOS_CONTROL", "HOS_INPUT_LIVE", "HOS_WINDOW_SIZE", "HOS_WINDOW_NOACTIVATE",
                                       "RX_VK_SHOTS"]:
        assert not ('"%s"' % name not in env_src and name not in ("HOS_CONTROL",)), "%s: no switch of that name in the game's source" % name
    keys = {"output_res", "vsync", "resolution", "frame_rate_cap", "upscaling", "dlss", "handheld_profile", "ultrawide"}
    for p in sorted((ROOT / "game" / "mods").glob("*/src/*.rs")):
        keys.update(re.findall(r'&str = "([a-z0-9_\-]+)";', p.read_text(encoding="utf-8")))
    for p in mod_manifest.folders(ROOT / "game" / "mods"):   # (a system mod's settings: their ids)
        keys.update(s["id"] for s in mod_manifest.read(p).get("settings", []) if "id" in s)
    for key in tour.BASE_INI:
        assert not (key not in keys), "%s: no Insert menu row writes it to longshot_options.ini" % key
    cap = next(s for s in mod_manifest.read(ROOT / "game" / "mods" / "graphics")["settings"] if s["id"] == "frame_rate_cap")
    assert not (tour.BASE_INI["frame_rate_cap"] != "6" or cap["options"][6 - cap.get("first", 0)] != "Uncapped"), "frame_rate_cap=6 is not Uncapped"
    draw, paths, layout = text("gpu/vk/vk_draw.cpp"), text("gpu/vk/vk_paths.h"), text("game/crates/longshot-game/src/layout.rs")
    assert (not ('return strstr(name, "_shipped") ? data_file(name) : cache_path(name);' not in draw or \
            'std::string pipe_notes_path() { return cache_path("longshot_pipelines.bin"); }' not in draw or \
            'return shared.empty() ? game_sub_path("cache", name) : shared + name;' not in paths)), "the pipeline notes and lists are no longer in the game folder's cache/ (vk_draw.cpp, vk_paths.h)"
    assert not (tour.LIST != "cache/longshot_pipeline_states.bin" or tour.LIST not in tour.STATE_FILES), "the tour's list is not cache/longshot_pipeline_states.bin: %s" % tour.LIST
    assert not ("for (const uint64_t key : computes_read())" not in draw), "the state list no longer takes the earlier play's compute programs in (vk_draw.cpp): longshot_computes.bin need not go aside"
    for name in ("longshot_pipelines.bin", "longshot_pipeline_states.bin", "longshot_pipeline_states_v1.bin", "longshot_computes.bin"):
        assert (not ('"%s"' % name not in layout.split("const TO_CACHE: &[&str] = &[", 1)[1].split("];", 1)[0] or "cache/" + name not in tour.STATE_FILES \
                or name not in tour.STATE_FILES)), "%s: not put aside in cache/ and beside the game, or the game no longer moves it into cache/" % name
    assert (not ("longshot_pipeline_states_shipped.bin" not in tour.STATE_FILES or len({tour.aside_name(n) for n in tour.STATE_FILES}) != \
            len(tour.STATE_FILES))), "the shipped list is not put aside, or two files are put aside under one name"
    pgo, build = text("host/pgo_rt.c"), text("builder/crates/build-compile/src/plan.rs")
    assert (not ('"-DPGO_ENV=\\"RX_VK_PGO_FILE\\""' not in build or vkprofile.PGO_ENV != "RX_VK_PGO_FILE" or \
            vkprofile.PGO_MARK != b"RX_VK_PGO_FILE\x00")), ("the renderer's copy of host/pgo_rt.c no longer reads RX_VK_PGO_FILE (builder/crates/build-compile/src/plan.rs "
             "-DPGO_ENV)")
    for want in ('snprintf(dump, sizeof dump, "%s.dump", path);', 'snprintf(reset, sizeof reset, "%s.reset", path);',
                 "memset(PGO_CNT_BEGIN, 0,", "pgo_write(path);\n            DeleteFileA(dump);", "DeleteFileA(reset);",
                 "const char *e = getenv(PGO_ENV);"):
        assert not (want not in pgo), "host/pgo_rt.c no longer has %r (the tour's reset and dump)" % want
    magic = re.search(r"(0x[0-9a-f]+)ULL,\s*/\* magic", pgo)
    assert not (not magic or struct.pack("<Q", int(magic.group(1), 16)) != vkprofile.PGO_RAW_MAGIC or "ndata, 0, ncnt" not in pgo), "host/pgo_rt.c's raw profile header is not the one merge-profile checks"
    assert not ('"longshot_vk.dll"' not in text("host/rx_backend.c") or set(vkprofile.RENDERERS) != {"longshot_vk.so", "longshot_vk.dll"}), "the renderer module the tour looks at is not the one the game loads (host/rx_backend.c)"

def routes(tour, a):
    steps = route.route(a)
    assert not (steps[0] != ("newgame",) or ("items",) not in steps), "the route does not start with a new game and the items"
    visits = [(s[1], s[2]) for s in steps if s[0] == "visit"]
    for i, (name, adult_only) in enumerate(a["teleports"]):
        for age in ("child", "adult"):
            want = not (age == "child" and adult_only) and (age, name) not in route.LEFT_OUT
            assert not (((age, i) in visits) != want), "%s (%s) is %s the route" % (name, age, "not in" if want else "in")
    ages = [k for k, s in enumerate(steps) if s == ("age",)]
    assert not (len(ages) != 1 or any(s[0] == "visit" and s[1] == "adult" for s in steps[:ages[0]])), "the age is not switched once, before the adult stops"
    for part in ("child", "adult"):
        plan = route.plan_stops(a, part)
        assert not (not plan or any(age != part for age, _ in plan)), "the %s part visits other ages" % part
    for age, name in route.LEFT_OUT:
        assert not (name not in [n for n, _ in a["teleports"]]), "a left-out stop names no destination: %s" % name
    assert not (len(route.plan_stops(a, "all")) != len(route.plan_stops(a, "child")) + len(route.plan_stops(a, "adult"))), "the child and adult parts are not the whole route"
    for part in ("child-dungeons", "adult-dungeons"):
        assert not (not route.plan_stops(a, part) or any(a["menu_place"][i] < a["dungeons"] for _, i in route.plan_stops(a, part))), "%s visits the overworld" % part
    names = lambda part: {a["teleports"][i][0] for _, i in route.plan_stops(a, part)}
    assert not ("Hyrule Field (Market side)" not in names("child-overworld") or "Inside the Deku Tree" not in names("child-dungeons")), "the overworld and dungeon parts are not split by the menu's Dungeons heading"
    for age in ("child", "adult"):   # (a stop the game does not teleport out of goes last in its age)
        names = [a["teleports"][i][0] for g, i in route.plan_stops(a, "all") if g == age]
        for last in route.LAST:
            assert not (last in names and names.index(last) != len(names) - 1 - sum(1 for n in names[names.index(last) + 1:] if n in route.LAST)), "%s is not last in the %s's stops" % (last, age)
    resumed = route.plan_stops(a, "child", first="Market")
    assert not (a["teleports"][resumed[0][1]][0] != "Market" or len(resumed) >= len(route.plan_stops(a, "child"))), "--first Market does not start the route there"
    for part in route.PARTS:   # (the runs of 8 stops cover the part's route, each starting where the one before ended)
        runs = tour.chunks(a, part, 8)
        covered = sum((route.plan_stops(a, part, stops, first) for first, stops in runs), [])
        assert not (covered != route.plan_stops(a, part)), "the %s part's runs of 8 stops are not its route" % part
    assert not (tour.chunks(a, "opening", 8) != [(None, None)]), "the opening part is not one run"
    assert not (len([s for s in route.route(a, stops=3) if s[0] == "visit"]) != 3), "--stops 3 is not three stops"
    over = route.route(a, "gameover")
    assert not (over[-1][0] != "gameover" or a["teleports"][over[-1][1]][0] != route.GAME_OVER_AT), "the gameover part does not go to %s" % route.GAME_OVER_AT
    items_where(tour, a)

def items_where(tour, a):
    import types
    names = [n for n, _ in a["teleports"]]
    plan = route.plan_stops(a, "all")
    assert not (set(route.ITEMS_ONCE) != {"child", "adult"}), "the items are not used once for each age: %s" % route.ITEMS_ONCE
    for age, name in route.ITEMS_ONCE.items():
        first = route.plan_stops(a, age + "-overworld")[0]
        assert not (names[first[1]] != name), "the %s's items are not at the first stop of its overworld (%s, not %s)" % (age, name, names[first[1]])
    for name, why in route.ITEMS_PASSES.items():
        assert not (name not in names or not any(names[i] == name for _, i in plan) or not why.strip()), "an item stop the route does not visit, or with no reason: %s (%r)" % (name, why)
    stops = route.item_stops(a)
    for age in ("child", "adult"):
        at = [names[i] for g, i in stops if g == age]
        want = [names[i] for g, i in plan if g == age and (names[i] == route.ITEMS_ONCE[age] or names[i] in route.ITEMS_PASSES)]
        assert not (at != want or at.count(route.ITEMS_ONCE[age]) != 1), "the %s's item stops: %s, wanted %s" % (age, at, want)
    assert not (len(stops) > 20 or len({route.pause_pick(k)[0] for k in range(len(stops))}) != len(stops)), "the item stops' picks are not all different (%d stops)" % len(stops)
    assert not (len(stops) >= len(plan) // 3), "the items are used at %d of %d stops: not once an age and at the passes' stops" % (len(stops), len(plan))
    with tempfile.TemporaryDirectory() as d:
        g = drive.Game(None, d, os.path.join(d, "none.bin"), dry=True)
        seen, rows = [], []
        g.press = lambda script, label=None: seen.append(("press", label))
        g.settle = lambda quiet, most, step=15: seen.append(("settle", quiet, most))
        drive.play(g, a, route.route(a), rows, lambda label: (seen.append(("count", label)), rows.append({"stop": label})),
                  types.SimpleNamespace(settle_quiet=150, settle_max=600))
        g.steps.close()
    pressed, used, picks, settles = [], set(), [], set()
    for ev in seen:
        if ev[0] == "press":
            pressed.append(ev[1])
            if ev[1].startswith("item "):
                picks.append(ev[1])
        elif ev[0] == "settle":
            settles.add(ev[1:])
        else:
            if "sword, shield, item" in pressed:
                used.add(ev[1])
            pressed = []
    want = {"%s (%s)" % (names[i], age) for age, i in stops}
    assert not (used != want), "play uses the items at %s, not %s" % (sorted(used ^ want), sorted(want))
    assert not (len(picks) != len(set(picks)) or len(picks) != len(stops)), "play's item picks: %s" % picks
    assert not (settles != {(150, 600)}), "play's settle is not the run's --settle-quiet and --settle-max: %s" % settles

def presses(tour):
    hid = text("host/nn_hid.c")
    known = set(re.findall(r'\{"([A-Z]+)", (?:B_|-1)', hid))
    assert {"A", "B", "PLUS", "ZL", "ZR", "LUP", "RLEFT"} <= known, "host/nn_hid.c's button names not read: %s" % sorted(known)
    texts = [(route.LOOK, route.LOOK_SPAN), (route.ACT, route.ACT_SPAN), (route.PAUSE_TOUR, route.PAUSE_SPAN), (route.DIVE, route.DIVE_SPAN),
             (route.UNDERWATER_GEAR, route.GEAR_SPAN), (route.BOOTS_OFF, route.BOOTS_SPAN)]
    texts += [route.pause_pick(k) for k in range(25)] + [(u, 1.0) for u in route.UNSTICK]
    for script, span in texts:
        for press in script.split(","):
            m = re.fullmatch(r"([\d.]+):([A-Z+]+)(?:/(\d+))?", press)
            assert not (not m or not set(m.group(2).split("+")) <= known), "a press nn_hid.c does not read: %s" % press
            assert not (float(m.group(1)) + int(m.group(3) or 200) / 1000 > span + 1e-6), "a press past its step's span (%g s): %s" % (span, press)
    assert not (len({route.pause_pick(k)[0] for k in range(20)}) != 20), "the item picks do not differ from stop to stop"
    assert not (any("A" in p.split(":", 1)[1].split("/")[0].split("+") for p in route.ACT.split(","))), "the item use presses A (next to someone it starts a conversation)"

def cli(tour, a):
    p = tour.parser()
    r = p.parse_args(["run", "--game", "g", "--out", "o"])
    assert not ((r.part, r.name, r.nice, r.env, r.ini, r.skip_opening) != ("all", "play", 5, [], [], False)), "run's defaults: %s" % r
    t = p.parse_args(["tour", "--game", "g", "--out", "o", "--publish"])
    assert not (t.parts != "opening,child-overworld,dungeons,adult-overworld" or t.chunk != 8 or t.nice != 19 or not t.publish), "tour's defaults: %s" % t
    for parts in t.parts.split(","):
        assert not (parts not in route.PARTS), "a default part that is not one: %s" % parts
    for argv in (["run", "--game", "g", "--out", "o", "--part", "nope"], ["frobnicate"]):
        try:
            with open(os.devnull, "w") as null:
                old, sys.stderr = sys.stderr, null
                try:
                    p.parse_args(argv)
                finally:
                    sys.stderr = old
            fail("%s taken" % argv)
        except SystemExit as e:
            if e.code != 2:
                raise
    try:
        tour.tour(p.parse_args(["tour", "--game", "g", "--out", "o", "--parts", "child,nope"]))
        fail("a tour with an unknown part ran")
    except SystemExit as e:
        if "nope" not in str(e):
            raise
    ran = subprocess.run([sys.executable, "-I", str(TOUR), "run", "--game", "x", "--out", "x", "--dry-run", "--part", "child",
                          "--stops", "3"], capture_output=True, text=True)
    lines = ran.stdout.splitlines()
    first = "visit %s (child): teleport 0" % a["teleports"][0][0] + (", sword, shield, item 1" if ("child", 0) in route.item_stops(a)
                                                                     else "")
    assert not (ran.returncode or lines[0] != "newgame" or not lines[1].startswith("items: ") or len(lines) != 5 or lines[2] != first), "run --dry-run: %s%s" % (ran.stdout, ran.stderr)
    env = tour.run_env(p.parse_args(["run", "--game", "g", "--out", "o"]))
    for k, v in (("HOS_HEADLESS", "1"), ("HOS_FPS_MAX", "1000"), ("HOS_FPS_STEP", "0"), ("HOS_NO_PACING", "1"),
                 ("RX_VK_FRAMEGEN", "0"),
                 ("LONGSHOT_SET", "system/gameplay:game_speed=0,system/graphics:output_res=640x360,system/cheats:debug_tools=1,"
                                  "system/cheats:heart_protection=1,system/skip-title:skip_opening=0")):
        assert not (env.get(k) != v), "the run's %s is %s, not %s" % (k, env.get(k), v)
    env = tour.run_env(p.parse_args(["run", "--game", "g", "--out", "o", "--window", "960x540", "--part", "gameover",
                                     "--skip-opening", "--env", "HOS_AUDIO=-", "--env", "RX_VK_FORCE_MESH_FALLBACK=1"]))
    assert (not ("HOS_HEADLESS" in env or env.get("HOS_WINDOW_SIZE") != "960x540" or \
            "system/cheats:heart_protection=0" not in env["LONGSHOT_SET"] or \
            "system/skip-title:skip_opening=1" not in env["LONGSHOT_SET"] or "HOS_AUDIO" in env or env.get("RX_VK_FORCE_MESH_FALLBACK") != "1")), "the run's switches: %s" % env
    for part in route.PARTS:   # (the speed settings in every part's game, the opening's too)
        env = tour.run_env(p.parse_args(["run", "--game", "g", "--out", "o", "--part", part] + (["--skip-opening"] if part != "opening"
                                                                                             else [])))
        for k, v in (("HOS_HEADLESS", "1"), ("HOS_NO_PACING", "1"), ("HOS_FPS_MAX", "1000"), ("HOS_FPS_STEP", "0")):
            assert not (env.get(k) != v), "the %s part's %s is %s, not %s" % (part, k, env.get(k), v)
        assert not ("system/graphics:output_res=640x360" not in env["LONGSHOT_SET"]), "the %s part's output is not 640x360: %s" % (part, env["LONGSHOT_SET"])
    for k, v in (("output_res", "640x360"), ("frame_pacing", "0"), ("frame_rate_cap", "6"), ("vsync", "0")):
        assert not (tour.BASE_INI.get(k) != v), "the runs' options: %s=%s, not %s" % (k, tour.BASE_INI.get(k), v)
    assert (not ((r.settle_quiet, r.settle_max) != (route.SETTLE_QUIET, route.SETTLE_MAX) or not 30 <= route.SETTLE_QUIET < 150 or \
            route.SETTLE_MAX < 4 * route.SETTLE_QUIET)), "the settle's defaults: %d quiet frames, %d at most" % (route.SETTLE_QUIET, route.SETTLE_MAX)
    old = p.parse_args(["run", "--game", "g", "--out", "o", "--settle-quiet", "150", "--settle-max", "600"])
    assert not ((old.settle_quiet, old.settle_max) != (150, 600)), "run --settle-quiet 150 --settle-max 600: %s %s" % (old.settle_quiet, old.settle_max)
    ot = p.parse_args(["tour", "--game", "g", "--out", "o", "--settle-quiet", "150", "--compare-to", "old.bin"])
    ot.copy, ot.out_dir = "/g-tour", "/o"
    cmd = tour.run_command(ot, "child", "play-child", None, None, True)
    assert (not (cmd[cmd.index("--settle-quiet") + 1] != "150" or ot.compare_to != "old.bin" or \
            p.parse_args(["tour", "--game", "g", "--out", "o"]).compare_to is not None)), "tour --settle-quiet is not passed to its runs, or --compare-to not taken: %s" % cmd
    t = p.parse_args(["tour", "--game", "g", "--out", "o", "--cpus", "6-11", "--env", "X=1", "--mem", "soft_mb=5000"])
    t.copy, t.out_dir = "/g-tour", "/o"
    cmd = tour.run_command(t, "dungeons", "play-dungeons-1", "Fire Temple (child)", 3, True)
    want = ["run", "--game", "/g-tour", "--out", "/o", "--name", "play-dungeons-1", "--part", "dungeons", "--nice", "19",
            "--settle-quiet", str(route.SETTLE_QUIET), "--settle-max", str(route.SETTLE_MAX), "--env", "X=1",
            "--mem", "soft_mb=5000", "--first", "Fire Temple (child)", "--stops", "3", "--skip-opening", "--cpus", "6-11"]
    assert not (cmd[3:] != want), "the tour's run: %s" % cmd[3:]
    assert not (r.vk_profile is not None or t.vk_profile is not None or vkprofile.PGO_ENV in tour.run_env(r)), "--vk-profile is on by default"
    t.vk_profile = "/prof"
    assert not (tour.run_command(t, "dungeons", "play-dungeons-1", None, None, True)[-2:] != ["--vk-profile", os.path.abspath("/prof")]), "the tour's run is not given --vk-profile"
    assert not (p.parse_args(["run", "--game", "g", "--out", "o", "--vk-profile", "d"]).vk_profile != "d"), "run --vk-profile"
    assert not (tour.cpu_list("0-3,12-13,20") != {0, 1, 2, 3, 12, 13, 20}), "cpu_list"

def list_tools(tour, states, rec):
    head = states.MAGIC + struct.pack("<I", states.SIZE)
    with tempfile.TemporaryDirectory() as d:
        one, two, out = (os.path.join(d, n) for n in ("one.bin", "two.bin", "out.bin"))
        open(one, "wb").write(head + rec(1, 2, 3) + rec(1, 2, 4))
        open(two, "wb").write(head + rec(1, 2, 4) + rec(5, 0, 3))
        n, programs, recs = lists.list_counts(states, one)
        assert not ((n, programs, len(recs)) != (2, 1, 2)), "list_counts: %d pipelines, %d programs, expected 2 and 1" % (n, programs)
        assert not (lists.list_counts(states, os.path.join(d, "none.bin"))[:2] != (0, 0)), "a missing list is not empty"
        ran = subprocess.run([sys.executable, "-I", str(TOUR), "merge", "--out", out, one, two], capture_output=True, text=True)
        assert not (ran.returncode or "1 not in the lists before it" not in ran.stdout), "merge: %s%s" % (ran.stdout, ran.stderr)
        assert not (states.read(out) != [rec(1, 2, 3), rec(1, 2, 4), rec(5, 0, 3)]), "merge did not write the three different pipelines in order"
        diff = lists.list_diff(states, one, two)
        assert not ((diff["new"], diff["old"], diff["lost"], diff["gained"]) != (2, 2, {rec(5, 0, 3)}, {rec(1, 2, 3)})), "list_diff: %s" % diff
        assert not (lists.list_diff(states, out, one)["lost"]), "list_diff: the merge lost a pipeline of one of its lists"
        ran = subprocess.run([sys.executable, "-I", str(TOUR), "compare", one, two], capture_output=True, text=True)
        assert not (ran.returncode or "lost): 1 pipelines" not in ran.stdout or "gained): 1 pipelines" not in ran.stdout), "compare: %s%s" % (ran.stdout, ran.stderr)
        ran = subprocess.run([sys.executable, "-I", str(TOUR), "compare", out, one], capture_output=True, text=True)
        assert not (ran.returncode or "lost): none" not in ran.stdout), "compare against a list it holds whole: %s%s" % (ran.stdout, ran.stderr)
        ini = os.path.join(d, "longshot_options.ini")
        open(ini, "w").write("dlss=1\nhdr=0\n")
        old = tour.set_ini(ini, [("hdr", "1"), ("handheld_profile", "1")])
        assert not (old != "dlss=1\nhdr=0\n" or open(ini).read() != "dlss=1\nhdr=1\nhandheld_profile=1\n"), "set_ini: %r" % open(ini).read()
        report = tour.write_report(d, [{"stop": "a", "seconds": 1, "pipelines": 2, "programs": 1, "new": 2},
                                       {"stop": "b", "seconds": 2, "pipelines": 3, "programs": 2, "new": 1}],
                                   {"name": "t", "seconds": 2, "env": {"X": "1"}, "ini": [], "completed": False, "error": "x"})
        assert not ("3 pipelines" not in report or "NOT COMPLETED: x" not in report or not os.path.exists(os.path.join(d, "report.json"))), "the report: %s" % report
        assert "renderer profile" not in report, "a report without --vk-profile speaks of the renderer's profile"
        report = tour.write_report(d, [], {"name": "t", "seconds": 2, "env": {}, "ini": [], "settle": [60, 600],
                                           "vk_profile": {"file": "/p/t.profraw", "reset": True, "why": None}})
        assert not ("renderer profile: /p/t.profraw" not in report), "the report does not say where the renderer's counters went: %s" % report
        assert not ("settle: on after 60 frames with no new pipeline, 600 at most" not in report), "the report does not say the settle's frames: %s" % report
    with tempfile.TemporaryDirectory() as d:
        part = os.path.join(d, "run-child")
        os.makedirs(part)
        open(os.path.join(part, "states.bin"), "wb").write(head + rec(1, 2, 3) + rec(5, 0, 3))
        json.dump({"meta": {"seconds": 120, "env": {"HOS_OUTPUT_RES": "640x360", "RX_VK_PGO_FILE": "/run/vk.profraw"},
                            "version": "v9.9.9-1-gabc",
                            "renderer": "Vulkan: Some GPU 9000, driver 1.2.3"}, "stops": []},
                  open(os.path.join(part, "report.json"), "w"))
        sources = os.path.join(d, "sources")
        os.makedirs(sources)
        assert not (tour.publish([os.path.join(part, "states.bin")], [part], ["child"], sources)), "publish failed"
        note = open(os.path.join(sources, "tour.md"), encoding="utf-8").read()
        assert not (states.read(os.path.join(sources, "tour.bin.xz")) != [rec(1, 2, 3), rec(5, 0, 3)]), "publish did not write the parts' pipelines"
        for want in ("Some GPU 9000", "v9.9.9-1-gabc", "640x360", "parts child", "frame_rate_cap=6"):
            assert not (want not in note), "the tour's note lacks %r:\n%s" % (want, note)
        assert not ("RX_VK_PGO_FILE" in note or "vk.profraw" in note), "the tour's note names the renderer counters' file as a setting:\n%s" % note

class FakeGame:
    def __init__(self, bancs):
        self.bancs, self.frame, self.map, self.age, self.event_until, self.loading = bancs, 100, None, "child", 0, False
        self.title_at, self.a_presses, self.pending, self.requests, self.lock = 300, 0, None, [], threading.Lock()
        self.refuse = {}     # (index: refusals still to give)
        self.stuck = set()   # (indices sent but never arriving)
        self.inputs = []
        self.stale_from, self.stale_until = 0, 0   # (status.game kept from stale_from until stale_until: a load's)
        self.refuse_text = None   # (the refusals' message: an event playing unless set)

    def advance(self, n):
        self.frame += n
        if self.pending and self.frame >= self.pending[1]:
            self.map, self.loading, self.event_until, self.pending = self.pending[0], False, self.frame + 40, None
        if self.map is None and self.a_presses >= 3:
            self.map, self.event_until = "LinkHouse", self.frame + 200

    def answer(self, req):
        with self.lock:
            self.requests.append(req)
            cmd, r = req.get("cmd"), {"id": req.get("id"), "ok": True}
            event = self.frame < self.event_until or self.loading
            if cmd == "status":
                self.advance(1)
                r.update(state="play" if self.map else "menu" if self.frame >= self.title_at else "intro",
                         draws=400.0 if self.frame >= self.title_at else 5.0, map=self.map, version="v0.0.0-test",
                         renderer="Vulkan: Fake GPU, driver 1")
                if self.map:   # (the snapshot is of this frame, or of the last before a stale spell: docs/dev/reference/control-bridge.md)
                    taken = self.frame if self.frame >= self.stale_until else self.stale_from
                    r["game"] = {"event": event, "loading": self.loading, "age": self.age, "frame": taken}
            elif cmd == "press":
                self.advance(1)
                if req.get("buttons") == "A" and self.frame >= self.title_at:
                    self.a_presses += 1
                r.update(queued=1, frames=req.get("frames", 8))
            elif cmd == "sequence":   # (steps in frames, or a script in HOS units, as the tour sends it)
                if isinstance(req.get("steps"), list) and req["steps"]:
                    self.inputs.append(req["steps"])
                    span = max(s["at"] + s["frames"] for s in req["steps"])
                elif req.get("units") == "hos" and req.get("script"):
                    self.inputs.append(req["script"])
                    span = int(60 * max(float(p.split(":")[0]) + int((p.split("/") + ["200"])[1]) / 1000
                                        for p in req["script"].split(",")))
                else:
                    return {"id": req.get("id"), "ok": False, "error": "bad_request", "message": "steps or a script in hos units"}
                start = self.frame
                self.advance(span + 1)
                r.update(start=start, end=self.frame)
            elif cmd == "wait":
                if req["event"] == "present":
                    self.advance(req.get("frames", 1))
                elif req["event"] == "frame":
                    self.advance(max(0, req["frame"] - self.frame))
                elif req["event"] in ("map", "loading_end"):
                    if not self.pending or self.pending[1] == float("inf"):
                        self.advance(int(req.get("timeout", 60) * 60))
                        return {"id": req["id"], "ok": False, "frame": self.frame, "error": "timeout", "message": "not met"}
                    self.advance(self.pending[1] - self.frame)
                    if req["event"] == "map":
                        r["map"] = self.map
                r.update(state="play", waited=1)
            elif cmd in ("teleport", "age"):
                self.advance(2)
                to = req.get("to")
                key = to if cmd == "teleport" else "age"
                if self.refuse.get(key):
                    self.refuse[key] -= 1
                    r = {"id": req["id"], "ok": False, "error": "refused", "message": self.refuse_text or
                         "the game refused the teleport: an event is playing (a cutscene, a map change's)"}
                elif event:
                    r = {"id": req["id"], "ok": False, "error": "refused",
                         "message": "the game refused the teleport: an event is playing (a cutscene, a map change's)"}
                elif cmd == "age":
                    if self.age == to:
                        r.update(age=to, sent=False)
                    else:
                        self.age, self.loading = to, True
                        self.pending = (self.map, self.frame + 90)
                        r.update(age=to, sent=True, map=self.map, accepted=True)
                else:
                    child, adult = self.bancs[to]
                    target = child if self.age == "child" else adult
                    if target is None:
                        r = {"id": req["id"], "ok": False, "error": "refused",
                             "message": "the game refused the teleport: this destination has no map for the child"}
                    else:
                        self.pending = (target, float("inf") if to in self.stuck else self.frame + 120)
                        self.loading = to not in self.stuck
                        r.update(teleport=to, sent=True, map=target, accepted=to not in self.stuck)
            elif cmd == "quit":
                r["quitting"] = True
            else:
                r = {"id": req.get("id"), "ok": False, "error": "unknown_cmd", "message": cmd}
            r["frame"] = self.frame
            return r

def serve(fake, path):
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(path)
    srv.listen(2)

    def one(c):
        f = c.makefile("rwb", buffering=0)
        for raw in f:
            r = fake.answer(json.loads(raw))
            f.write(b'{"event":"present","sub":0,"frame":1,"fps":60,"state":"play"}\n')   # (an event first: skipped)
            f.write((json.dumps(r) + "\n").encode())

    def loop():
        while True:
            c, _ = srv.accept()
            threading.Thread(target=one, args=(c,), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start()
    return srv

def bridge_driving(tour, a, states, rec):
    short = len(tempfile.gettempdir()) <= 48 or not os.path.isdir("/tmp")
    with tempfile.TemporaryDirectory(prefix="tour-", dir=None if short else "/tmp") as d:
        fake = FakeGame(a["bancs"])
        path = os.path.join(d, "control.sock")
        srv = serve(fake, path)
        b = bridge.Bridge(path, 5)
        live = os.path.join(d, "live.txt")
        open(live, "w").close()
        lst = os.path.join(d, tour.LIST)
        os.makedirs(os.path.dirname(lst), exist_ok=True)
        open(lst, "wb").write(states.MAGIC + struct.pack("<I", states.SIZE) + rec(1, 2, 3))
        g = drive.Game(b, d, lst, live, cheat_gap=0)
        phases = drive.new_game(g)
        assert not (set(phases) != {"title", "player", "control"} or fake.map != "LinkHouse" or fake.frame < fake.event_until), "new game: %s, in %s at frame %d (its event until %d)" % (phases, fake.map, fake.frame, fake.event_until)
        assert any(r.get("cmd") == "press" and r.get("wait") is False for r in fake.requests), "the title's A is not pressed through the bridge"
        child_stop = next(i for i, (c, _) in enumerate(a["bancs"]) if c)
        fake.refuse[child_stop] = 2
        st = drive.teleport(g, child_stop, a["bancs"][child_stop][0], "child")
        assert not (st["map"] != a["bancs"][child_stop][0] or fake.map != st["map"] or st["event"] or st["loading"]), "the teleport did not arrive: %s" % st
        assert not (sum(1 for r in fake.requests if r.get("cmd") == "teleport") != 3), "a refused teleport is not asked again"
        for r in fake.requests:
            assert not (r["cmd"] == "teleport" and not isinstance(r.get("to"), int)), "a teleport not by the destination's index: %s" % r
        before = fake.frame
        g.press(route.LOOK)
        assert not (fake.inputs[-1] != route.LOOK or fake.frame - before < int((route.LOOK_SPAN - 0.2) * 60)), "the look around is not one sequence over its span"
        before = fake.frame
        g.cheat(a["item"] + 200)
        g.cheat(a["item"] + 256 + 124)
        assert not (open(live).read() != "!cheat %d\n!cheat %d\n" % (a["item"] + 200, a["item"] + 256 + 124)), "the live file: %r" % open(live).read()
        assert not (fake.frame - before < 6), "the live lines are not three frames apart (%d frames for two)" % (fake.frame - before)
        adult_only = next(i for i, (c, _) in enumerate(a["bancs"]) if c is None)
        n = len(fake.requests)
        try:
            drive.teleport(g, adult_only, a["bancs"][adult_only][1], "child")
            fail("a teleport with no map for the age arrived")
        except drive.Failed as e:
            if "no map" not in str(e):
                raise
        assert not (sum(1 for r in fake.requests[n:] if r.get("cmd") == "teleport") != 1), "a refusal for good is asked again"
        other = next(i for i, (c, _) in enumerate(a["bancs"]) if c and i != child_stop)
        fake.stuck.add(other)
        n = len(fake.requests)
        try:
            drive.map_change(g, "teleport", lambda st: st["map"] == a["bancs"][other][0], 10 ** 9, arrive_s=1, to=other)
            fail("a teleport that never moved arrived")
        except drive.Failed as e:
            if "five times" not in str(e):
                raise
        assert not (sum(1 for r in fake.requests[n:] if r.get("cmd") == "teleport") != 5), "an unmoved teleport is not sent five times"
        start = fake.frame
        try:
            drive.map_change(g, "teleport", lambda st: st["map"] == a["bancs"][other][0], 10 ** 9, arrive_s=60, to=other)
            fail("a teleport that never moved arrived")
        except drive.Failed as e:
            if "five times" not in str(e):
                raise
        assert not (fake.frame - start > 5 * 60 * (drive.NOT_TAKEN_S + 10)), "a send the game did not take waited %d frames over five sends: arrive_s, not NOT_TAKEN_S" % (fake.frame - start)
        fake.stuck.clear()
        fake.pending = None
        st = drive.switch_age(g, "adult")
        assert not (st["age"] != "adult" or fake.age != "adult"), "the age switch: %s" % st
        st = drive.switch_age(g, "adult")
        assert not (st["age"] != "adult"), "the age switch to the age Link is: %s" % st
        st = drive.teleport(g, adult_only, a["bancs"][adult_only][1], "adult")
        assert not (st["map"] != a["bancs"][adult_only][1]), "the adult's teleport: %s" % st
        before = fake.frame
        g.settle(150, 600)
        assert 150 <= fake.frame - before <= 200, "settle took %d frames, wanted about 150" % (fake.frame - before)
        before = fake.frame
        g.settle(route.SETTLE_QUIET, route.SETTLE_MAX)
        assert route.SETTLE_QUIET <= fake.frame - before <= route.SETTLE_QUIET + 50, "the default settle took %d frames, wanted about %d" % (fake.frame - before, route.SETTLE_QUIET)
        fake.stale_from, fake.stale_until = fake.frame - drive.STALE_FRAMES - 1, fake.frame + 200
        g.calm(lambda st: True, 2000)
        assert not (fake.frame < fake.stale_until), "calm took a stale snapshot (game.frame %d, reply %d) for control" % (fake.stale_from, fake.frame)
        presses = sum(1 for r in fake.requests if r.get("cmd") == "sequence")
        adult_stop = next(i for i, (_, adult) in enumerate(a["bancs"]) if adult and i != adult_only)
        fake.refuse_text = "the game refused the teleport: another teleport is still in progress (one every 8 s)"
        fake.refuse[adult_stop] = 12   # (720 frames of refusals: past the 240 after which a busy game is pressed at)
        st = drive.teleport(g, adult_stop, a["bancs"][adult_stop][1], "adult")
        fake.refuse_text = None
        assert not (st["map"] != a["bancs"][adult_stop][1] or sum(1 for r in fake.requests if r.get("cmd") == "sequence") != presses), "the teleport's 8 s refusal is pressed at (unstick), where it is only waited out: %s" % st
        g.steps.close()
        drive.stop_game(None, b)
        b.close()
        srv.close()

def folder_kept(tour):
    with tempfile.TemporaryDirectory() as d:
        game, run_dir = os.path.join(d, "game"), os.path.join(d, "run")
        os.makedirs(os.path.join(game, "cache"))
        os.makedirs(run_dir)
        for name, body in (("cache/longshot_pipeline_states.bin", "player's list"), ("cache/longshot_computes.bin", "player's"),
                           ("longshot_pipeline_states_shipped.bin", "shipped")):
            open(os.path.join(game, name), "w").write(body)
        aside = os.path.join(game, ".pipeline_tour_aside")
        tour.set_aside(game, aside)
        assert not (any(os.path.exists(os.path.join(game, n)) for n in tour.STATE_FILES)), "set_aside left a list or note in the game folder"
        open(os.path.join(game, "cache", "longshot_pipeline_states.bin"), "w").write("the run's list")
        open(os.path.join(game, "cache", "longshot_pipelines.bin"), "w").write("the run's notes")
        moved = []
        saved = tour.shutil.move
        tour.shutil.move = lambda src, dst: (moved.append(src), saved(src, dst))[1]   # (shutil.move: a copy across drives)
        try:
            problems = tour.put_back(game, aside, run_dir)
        finally:
            tour.shutil.move = saved
        assert not (problems or os.path.exists(aside) or len(moved) != 2), "put_back: %s, aside %s, moved %s" % (problems, os.path.exists(aside), moved)
        assert (not (open(os.path.join(game, "cache", "longshot_pipeline_states.bin")).read() != "player's list" or \
                open(os.path.join(game, "cache", "longshot_computes.bin")).read() != "player's" or \
                os.path.exists(os.path.join(game, "cache", "longshot_pipelines.bin")) or \
                open(os.path.join(run_dir, "longshot_pipeline_states.bin")).read() != "the run's list")), "put_back did not put the player's files back and the run's in its folder"
        ini = os.path.join(game, tour.OPTIONS)
        old = tour.set_ini(ini, [("dlss", "0")])
        tour.restore_ini(ini, old)
        assert not (old is not None or os.path.exists(ini)), "a folder with no options file keeps the run's"
        open(ini, "w").write("dlss=1\n")
        tour.restore_ini(ini, tour.set_ini(ini, [("dlss", "0")]))
        assert not (open(ini).read() != "dlss=1\n"), "the options file is not put back"
        name = "longshot-game.exe" if os.name == "nt" else "longshot-game"
        open(os.path.join(game, name), "w").close()
        os.makedirs(os.path.join(game, "bin"))
        open(os.path.join(game, "bin", name), "w").close()
        assert not (bridge.game_exe(game) != os.path.join(game, name)), "game_exe starts an older builder's bin/ game, not the folder's own: %s" % bridge.game_exe(game)
    for bad in ("0-3,", "x", "5-2"):
        try:
            tour.cpu_list(bad)
            fail("--cpus %s taken" % bad)
        except SystemExit as e:
            if "--cpus" not in str(e):
                raise
    assert not (tour.cpu_list("0-3, 12") != {0, 1, 2, 3, 12}), "cpu_list"
    src = tour_source()
    body = src.split("\ndef run(args):", 1)[1].split("\ndef ", 1)[0]
    assert (not ("try:\n        touched = True\n        set_aside(game, aside)" not in body or \
            body.index("cpu_list(args.cpus)") > body.index("set_aside(game, aside)"))), "the run changes the game folder before what can fail, or outside the try that puts it back"
    assert not ("except KeyboardInterrupt:" not in body or "hold_stops()" not in body.split("finally:", 1)[1][:40]), "a stopped run does not write its report, or a second stop can cut its putting back short"
    env = drive.run_environ({"PATH": "/bin", "RX_VK_NO_STATE_LIST": "1", "HOS_FPS_MAX": "30", "HOME": "/h"}, {"HOS_FPS_MAX": "1000"})
    assert not (env != {"PATH": "/bin", "HOME": "/h", "HOS_FPS_MAX": "1000"}), "run_environ: %s" % env
    assert not ('"HOS_ENV_FILE": no_env' not in src or 'game_command(game, exe, ["--user", user], full)' not in src or '"LONGSHOT_PROFILE": profile' not in src), "the game reads the folder's longshot_env.txt, or its saves are not the run's own (its profile)"
    assert (not (tour.published_settings({"RX_VK_SHOTS": "/home/u/run/shots", "RX_VK_PGO_FILE": "/r/vk.profraw", "RX_VK_SHOT_W": "320",
                                "HOS_OUTPUT_RES": "640x360", "RX_VK_X": "/abs"}) != {"RX_VK_SHOT_W": "320", "HOS_OUTPUT_RES": "640x360"})), "tour.md would name a path of the run's"
    class Child:
        def __init__(self):
            self.calls, self.signals = 0, []
        def wait(self, timeout=None):
            self.calls += 1
            if self.calls == 1:
                raise KeyboardInterrupt
            return 130
        def send_signal(self, sig):
            self.signals.append(sig)
        def kill(self):
            fail("a stopped tour killed its run at once")
    for term in (False, True):
        child = Child()
        del tour.TERMINATED[:]
        if term:
            tour.TERMINATED.append(15)
        try:
            tour.run_child(["run"], popen=lambda cmd: child)
            fail("a stopped tour went on")
        except KeyboardInterrupt:
            pass
        assert not (child.calls != 2 or child.signals != ([tour.signal.SIGTERM] if term else [])), "run_child (%s): waited %d times, signals %s" % ("SIGTERM" if term else "Ctrl+C", child.calls, child.signals)
    del tour.TERMINATED[:]
    assert not ("run_child(run_command(" not in src), "the tour does not start its runs through run_child"

def memory_guard(tour, a):
    info = "MemTotal: 31000000 kB\nMemAvailable: %d kB\nSwapTotal: 60000000 kB\nSwapFree: %d kB\n"
    free, swap = memory.meminfo(info % (10 * 1048576, 60000000 - 2 * 1048576))
    assert not (abs(free - 10) > 1e-9 or abs(swap - 2) > 1e-9), "meminfo: %s %s" % (free, swap)
    assert not (memory.meminfo("MemTotal: 1 kB\n") != (None, None)), "meminfo without MemAvailable"
    assert not (memory.held_mb("VmRSS:\t9000000 kB\nRssAnon:\t1048576 kB\nRssFile:\t5000000 kB\nRssShmem:\t2097152 kB\n") != 3072), "held_mb is not anonymous + shared memory (the file pages can be dropped)"
    mem = dict(memory.MEM)
    assert not (memory.start_problem(mem, (mem["min_free_gb"] + 1, 0)) is not None or memory.start_problem(mem, (None, None)) is not None), "a game may not start with memory free"
    assert not (not memory.start_problem(mem, (mem["min_free_gb"] - 1, 0)) or not memory.start_problem(mem, (20, mem["max_swap_gb"] + 1))), "a game starts without memory or with swap full"
    assert not (memory.run_problem(mem, (10, 1), mem["hard_mb"] - 1) is not None), "a game within its limits stopped"
    for info, held in (((10, 1), mem["hard_mb"] + 1), ((mem["floor_gb"] - 0.5, 1), 1000), ((10, mem["max_swap_gb"] + 5), 1000)):
        assert memory.run_problem(mem, info, held), "a game past a limit not stopped: %s, %s MB" % (info, held)
    assert not (not mem["soft_mb"] < mem["hard_mb"] < mem["scope_gb"] * 1024 or mem["min_free_gb"] <= mem["floor_gb"]), "the limits are out of order: %s" % mem
    now, looks = [0.0], iter([(2, 0), (2, 0), (12, 0)])
    sleep = lambda s: now.__setitem__(0, now[0] + s)
    assert not (memory.wait_memory(dict(mem, wait_s=100), read=lambda: next(looks), sleep=sleep, clock=lambda: now[0], say=lambda *x, **k: 0)), "wait_memory gave up though the memory came"
    now[0] = 0.0
    why = memory.wait_memory(dict(mem, wait_s=100), read=lambda: (1, 0), sleep=sleep, clock=lambda: now[0], say=lambda *x, **k: 0)
    assert not (not why or now[0] < 100 or now[0] > 120), "wait_memory did not give up after its wait (%s, %s s)" % (why, now[0])
    assert not (memory.scope_prefix(dict(mem, scope_gb=0)) != []), "a scope though scope_gb is 0"
    ok = type("R", (), {"returncode": 0})
    bad = type("R", (), {"returncode": 1})
    if tour.shutil.which("systemd-run") and not os.environ.get("GAME_NO_SCOPE"):
        pre = memory.scope_prefix(mem, run=lambda *x, **k: ok)
        assert not (pre[:3] != ["systemd-run", "--user", "--scope"] or "MemoryMax=%dG" % mem["scope_gb"] not in pre or pre[-1] != "--"), "the scope: %s" % pre
        assert not (memory.scope_prefix(mem, run=lambda *x, **k: bad) != []), "a scope that does not start is used"
    plan = ["%s (%s)" % (a["teleports"][i][0], age) for age, i in route.plan_stops(a, "child-overworld")]
    calls = []

    def start(script):
        def run(first, stops, k):
            calls.append((first, stops))
            return script[k]
        return run
    first_chunk = tour.chunks(a, "child-overworld", 4)
    tour.part_runs(a, "child-overworld", 4, start([(4, {"memory_stop": "x", "memory_soft": True, "left": plan[2:4]})] +
                                                  [(0, {})] * 20), say=lambda *x, **k: 0)
    assert not (calls[:3] != [first_chunk[0], (plan[2], 2), first_chunk[1]] or len(calls) != len(first_chunk) + 1), "the tour does not go on from where the guard ended a game: %s" % calls[:4]
    calls.clear()
    hard = (4, {"memory_stop": "x", "memory_soft": False, "left": plan[1:4]})
    tour.part_runs(a, "child-overworld", 4, start([hard, hard] + [(0, {})] * 20), say=lambda *x, **k: 0)
    assert not (calls[:3] != [first_chunk[0], (plan[1], 3), (plan[2], 2)]), "a stop the guard ended twice is not left out: %s" % calls[:3]
    calls.clear()
    out = tour.part_runs(a, "child-overworld", 4, start([(0, {}), (3, {"memory_wait": "x", "left": plan[4:8]})] + [(0, {})] * 20),
                         say=lambda *x, **k: 0)
    assert not (out[-1] != (1, 3) or len(calls) != 2), "a part goes on after a game could not start for memory: %s" % out
    calls.clear()
    tour.part_runs(a, "child-overworld", 4, start([(1, {})] + [(0, {})] * 20), say=lambda *x, **k: 0)
    assert not (len(calls) != 1), "a part goes on after a failed game"
    args = type("A", (), {"mem": ["soft_mb=5000", "floor_gb=2.5"], "no_mem_guard": False})()
    m = tour.mem_settings(args)
    assert not (m["soft_mb"] != 5000 or m["floor_gb"] != 2.5 or m["hard_mb"] != memory.MEM["hard_mb"]), "--mem: %s" % m
    assert not (tour.mem_settings(type("A", (), {"mem": [], "no_mem_guard": True})()) is not None), "--no-mem-guard still guards"
    try:
        tour.mem_settings(type("A", (), {"mem": ["nope=1"], "no_mem_guard": False})())
        fail("--mem with an unknown key taken")
    except SystemExit as e:
        if "nope" not in str(e):
            raise
    src = tour_source()
    assert "threading" not in src, "the tour runs games at once (one game can hold 14 GB)"
    sleeps = re.findall(r"^.*\btime\.sleep\(.*$", src, re.M)
    assert (not ([s.strip() for s in sleeps] != ["time.sleep(self.cheat_gap)", "time.sleep(0.1)   # (no frames to count yet: the bridge is not there)"] \
            or "self.frames(3)" not in src.split("def cheat(", 1)[1].split("\n    def ", 1)[0])), "the tour waits on the game in wall time where it could count frames: %s" % sleeps
    assert not ("raise MemoryStop(why)" not in src or "wait_memory(mem)" not in src), "the run does not check memory"

def worth(tour, states, rec):
    with tempfile.TemporaryDirectory() as d:
        r = [rec(i, 0, 3) for i in range(1, 40)]
        open(os.path.join(d, "states.bin"), "wb").write(states.MAGIC + struct.pack("<I", states.SIZE) + b"".join(r[:30]))
        rows = [{"stop": "new game: x", "took": 50, "pipelines": 10}, {"stop": "A", "took": 20, "pipelines": 22,
                 "marks": [["arrive", 15], ["look", 20]]}, {"stop": "B", "took": 30, "pipelines": 30}]
        json.dump({"meta": {}, "stops": rows}, open(os.path.join(d, "report.json"), "w"))
        steps = lists.run_steps(states, d)
        (r2,), _ = states.as_v2([r], force=True)
        assert not ([(k, len(v)) for k, _, v in steps] != [("new game: x", 10), ("A", 12), ("B", 8)] or steps[1][2] != set(r2[10:22])), "run_steps: %s" % [(k, len(v)) for k, _, v in steps]
        sub = lists.run_steps(states, d, sub=True)
        assert not ([(k, len(v)) for k, _, v in sub] != [("new game: x", 10), ("A / arrive", 5), ("A / look", 5), ("A / settle", 2), ("B", 8)]), "run_steps --sub: %s" % [(k, len(v)) for k, _, v in sub]
    s = lambda *ids: {i for i in ids}
    runs = [[("new game: x", 50, s(1)), ("B", 20, s(2, 3, 4)), ("D", 10, s(1, 2))],
            [("new game: x", 50, s(1)), ("C", 40, s(2, 3, 4)), ("E", 10, s(*range(10, 30)))]]
    rows = {r["step"]: r for r in lists.worth(runs, against=s(4), floor=2)}
    assert not (not rows["new game: x"]["kept"] or rows["D"]["kept"] or not rows["E"]["kept"] or rows["E"]["only"] != 20), "worth: %s" % rows
    assert not (rows["B"]["kept"] == rows["C"]["kept"] or not rows["B"]["kept"]), "worth: of two steps meeting the same pipelines not the faster kept: %s" % rows
    assert not (rows["B"]["beyond"] != 2 or rows["B"]["only"] != 2), "worth: the players' lists not taken away: %s" % rows["B"]

class CountingWriter:
    def __init__(self, file, period=0.05):
        self.file, self.period, self.cleared, self.dumps, self.done = file, period, 0, 0, threading.Event()
        threading.Thread(target=self.loop, daemon=True).start()

    def loop(self):
        while not self.done.wait(self.period):
            if os.path.exists(self.file + ".reset"):
                self.cleared += 1
                os.remove(self.file + ".reset")
            if os.path.exists(self.file + ".dump"):
                self.dumps += 1
                with open(self.file, "wb") as f:
                    f.write(RAW_MAGIC + struct.pack("<QQQ", 10, 0, 1) + bytes(64) + struct.pack("<Q", self.cleared))
                os.remove(self.file + ".dump")

RAW_MAGIC = struct.pack("<Q", 0xff6c70726f667281)

def vk_profile(tour, a):
    import lzma
    import types
    with tempfile.TemporaryDirectory() as d:
        counting, plain, none = (os.path.join(d, n) for n in ("counting", "plain", "none"))
        for folder in (counting, plain, none):
            os.makedirs(folder)
        open(os.path.join(counting, "longshot_vk.so"), "wb").write(b"x" * ((1 << 20) - 5) + vkprofile.PGO_MARK + b"y" * 100)
        open(os.path.join(plain, "longshot_vk.so"), "wb").write(b"x" * 5000 + b"RX_VK_PGO\x00HOS_PGO\x00")
        assert (not (vkprofile.counting_renderer(counting) != os.path.join(counting, "longshot_vk.so") or vkprofile.counting_renderer(plain) or \
                vkprofile.counting_renderer(none))), "a counting renderer is not told apart from another"
        open(os.path.join(plain, "longshot"), "w").close()
        p = tour.parser()
        for argv in (["run", "--game", plain, "--out", os.path.join(d, "out"), "--vk-profile", os.path.join(d, "prof"),
                      "--no-mem-guard"],
                     ["tour", "--game", plain, "--out", os.path.join(d, "out"), "--vk-profile", os.path.join(d, "prof")]):
            try:
                (tour.run if argv[0] == "run" else tour.tour)(p.parse_args(argv))
                fail("%s --vk-profile ran with a renderer that does not count" % argv[0])
            except SystemExit as e:
                if "RX_VK_PGO=gen" not in str(e):
                    raise
            assert (not (os.path.exists(os.path.join(plain, ".pipeline_tour_aside")) or os.path.exists(os.path.join(plain, tour.OPTIONS)) \
                    or os.path.exists(plain + "-tour"))), "%s --vk-profile touched the game folder before refusing it" % argv[0]
        out = os.path.join(d, "prof")
        file = os.path.join(d, "vk.profraw")
        for stale in (file, file + ".dump", file + ".reset"):
            open(stale, "w").close()
        prof = vkprofile.Profile(file, out, "play-child-0", wait_s=5)
        assert not (any(os.path.exists(f) for f in (file, file + ".dump", file + ".reset"))), "an earlier run's counter files are kept"
        meta, why = vkprofile.profile_end(prof, True)
        assert not (why or meta["file"] or meta["reset"] or os.path.exists(file + ".dump")), "counters never cleared after control are dumped, or the run failed for it: %s %s" % (meta, why)
        writer = CountingWriter(file)
        prof.reset()
        assert not (writer.cleared != 1 or not prof.was_reset or os.path.exists(file + ".reset")), "the counters are not cleared on request (%d)" % writer.cleared
        meta, why = vkprofile.profile_end(prof, True)
        to = os.path.join(out, "play-child-0.profraw")
        assert not (why or meta["file"] != to or not os.path.isfile(to) or os.path.exists(file) or writer.dumps != 1 or vkprofile.raw_problem(to)), "the counters are not written and moved to <dir>/<name>.profraw: %s %s" % (meta, why)
        meta, why = vkprofile.profile_end(prof, False)
        assert not (why or meta["file"] or writer.dumps != 1), "a game that ended is asked for its counters: %s" % meta
        writer.done.set()
        lone = vkprofile.Profile(os.path.join(d, "lone.profraw"), out, "play-adult-0", wait_s=0.3)
        try:
            lone.reset()
            fail("a reset nothing took passed")
        except drive.Failed as e:
            if "RX_VK_PGO=gen" not in str(e) or os.path.exists(lone.file + ".reset"):
                raise
        lone.was_reset = True
        meta, why = vkprofile.profile_end(lone, True)
        assert (not (not why or "RX_VK_PGO=gen" not in why or meta["file"] or os.path.exists(os.path.join(out, "play-adult-0.profraw")) or \
                os.path.exists(lone.file + ".dump"))), "a dump nothing wrote does not fail the run: %s %s" % (meta, why)
        assert not (vkprofile.profile_end(None, True) != (None, None)), "a run without --vk-profile has a profile"
    for with_profile in (True, False):
        order, saved = [], drive.new_game
        drive.new_game = lambda g: order.append("control") or {}
        try:
            prof = types.SimpleNamespace(reset=lambda: order.append("reset")) if with_profile else None
            g = types.SimpleNamespace(mem=None, dry=False, profile=prof, note=lambda w: None,
                                      cheat=lambda n: order.append("cheat") if "cheat" not in order else None,
                                      frames=lambda n: None)
            rows = []
            drive.play(g, a, [("newgame",), ("items",)], rows, lambda label: (order.append("count"), rows.append({"stop": label})),
                      None)
        finally:
            drive.new_game = saved
        assert not (order != (["control", "reset", "count", "cheat", "count"] if with_profile else ["control", "count", "cheat", "count"])), "the counters are not cleared right after control (%s): %s" % ("on" if with_profile else "off", order)
    src = tour_source()
    assert (not ("env[PGO_ENV] = os.path.join(run_dir, \"vk.profraw\")" not in src or "g.profile = Profile(env[PGO_ENV], vk_out, args.name)" \
            not in src or "profile_end(g.profile, proc is not None and proc.poll() is None, hard)" not in src)), "the run does not set RX_VK_PGO_FILE for the game, or does not write its counters at its end"
    assert not (src.index("profile_end(g.profile") > src.index("stop_game(proc, bridge if not hard")), "the counters are asked for after the game was stopped"
    with tempfile.TemporaryDirectory() as d:
        root, prof = os.path.join(d, "root"), os.path.join(d, "prof")
        os.makedirs(os.path.join(root, "assets", "profiles"))
        os.makedirs(prof)
        calls = []
        def fake_run(cmd, **kw):
            calls.append(cmd)
            if cmd[1:] == ["--version"]:
                return types.SimpleNamespace(returncode=0, stdout="LLVM (http://llvm.org/):\n  LLVM version 23.1.5\n")
            with open(cmd[3], "wb") as f:
                for raw in (x for x in cmd[4:] if x != "--sparse"):
                    f.write(open(raw, "rb").read())
            return types.SimpleNamespace(returncode=0, stdout="")
        args = types.SimpleNamespace(dir=prof, out=None, publish="pc-b", remake=False, llvm_profdata="/kit/llvm-profdata")
        try:
            vkprofile.merge_profile(args, root, fake_run)
            fail("merge-profile merged an empty folder")
        except SystemExit as e:
            if "no .profraw" not in str(e):
                raise
        raws = []
        for k, part in enumerate(("child-overworld", "dungeons")):
            raw = os.path.join(prof, "play-%s-%d.profraw" % (part, k))
            open(raw, "wb").write(RAW_MAGIC + struct.pack("<QQQ", 10, 0, 2) + bytes(64))
            json.dump({"name": "play-%s-%d" % (part, k), "part": part, "seconds": 600, "completed": k == 0,
                       "version": "v0.0.0-test", "renderer": "Vulkan: Fake GPU, driver 1"}, open(raw[:-8] + ".json", "w"))
            raws.append(raw)
        vkprofile.merge_profile(args, root, fake_run)
        merged = os.path.join(root, "work", "longshot_vk.profdata")
        assert not (calls[0] != ["/kit/llvm-profdata", "merge", "-o", merged] + sorted(raws) + ["--sparse"]), "merge-profile's command: %s" % calls[0]
        data = open(merged, "rb").read()
        assert (not (lzma.decompress(open(os.path.join(root, vkprofile.VK_PROFILE), "rb").read()) != data or \
                "preset=9 | lzma.PRESET_EXTREME" not in src)), "--publish does not write the merged profile as xz -9e"
        note = open(os.path.join(prof, "README-note.md"), encoding="utf-8").read()
        for want in ("Fake GPU, driver 1", "child-overworld, dungeons", "2 games", "v0.0.0-test", "LLVM version 23.1.5",
                     "play-dungeons-1", time.strftime("%Y-%m-%d", time.gmtime())[:4]):
            assert not (want not in note), "the profile's note lacks %r:\n%s" % (want, note)
        by_hand = vkprofile.profile_note(prof, [os.path.join(prof, "hand.profraw")], "/kit/llvm-profdata", fake_run)
        assert "played by hand" in by_hand and "tour" not in by_hand, "a hand recording's note: %s" % by_hand
        # (the recordings, each its own file: the committed profile is made of them and nothing else, whichever is added,
        # replaced or deleted)
        kept, shipped = os.path.join(root, vkprofile.RECORDINGS), os.path.join(root, vkprofile.VK_PROFILE)
        def ships():
            assert open(os.path.join(kept, "SHA256SUMS"), encoding="utf-8").read() == vkprofile.sums(
                open(shipped, "rb").read(), vkprofile.recordings(root)), "SHA256SUMS is not of now"
            return lzma.decompress(open(shipped, "rb").read())
        assert ships() == data, "the one recording is not the profile"
        open(os.path.join(kept, "pc-a.profdata.xz"), "wb").write(lzma.compress(b"another PC's"))
        with open(raws[0], "ab") as f:   # (another recording of that PC)
            f.write(b"newer")
        vkprofile.merge_profile(args, root, fake_run)
        newer = open(merged, "rb").read()
        assert newer != data and b"newer" in newer, "the counters did not change"
        assert lzma.decompress(open(os.path.join(kept, "pc-b.profdata.xz"), "rb").read()) == newer, "the old recording is kept"
        assert ships() == b"another PC's" + newer, "a recording published again is not in place of its old one"
        # (the profile cannot be made, as with a recording this llvm-profdata does not read: everything stays as it was)
        def there():
            files = [shipped] + [os.path.join(kept, n) for n in sorted(os.listdir(kept))]
            return {f: open(f, "rb").read() for f in files}
        was = there()
        with open(raws[0], "ab") as f:
            f.write(b"newest")
        def no_remake(cmd, **kw):
            return types.SimpleNamespace(returncode=1) if any("pc-a" in x for x in cmd) else fake_run(cmd, **kw)
        try:
            vkprofile.merge_profile(args, root, no_remake)
            fail("a profile that could not be made passed")
        except SystemExit:
            pass
        assert there() == was, "a failed remake replaced a file"
        remade = types.SimpleNamespace(dir=None, out=None, publish=None, remake=True, llvm_profdata="/kit/llvm-profdata")
        os.remove(os.path.join(kept, "pc-b.profdata.xz"))
        vkprofile.merge_profile(remade, root, fake_run)
        assert ships() == b"another PC's", "a deleted recording's counts are still in the profile"
        os.remove(os.path.join(kept, "pc-a.profdata.xz"))
        for bad in (remade, types.SimpleNamespace(**dict(vars(args), publish="../x")),
                    types.SimpleNamespace(**dict(vars(args), publish="con")), types.SimpleNamespace(**dict(vars(args), publish="")),
                    types.SimpleNamespace(**dict(vars(args), dir=None)),
                    types.SimpleNamespace(**dict(vars(args), remake=True))):
            try:
                vkprofile.merge_profile(bad, root, fake_run)
                fail("merge-profile took %s" % bad)
            except SystemExit:
                pass
        os.remove(shipped)
        vkprofile.merge_profile(types.SimpleNamespace(dir=prof, out=os.path.join(d, "own.profdata"), publish=None,
                                                 remake=False, llvm_profdata="/kit/llvm-profdata"), root, fake_run)
        assert not (not os.path.isfile(os.path.join(d, "own.profdata")) or os.path.exists(os.path.join(root, vkprofile.VK_PROFILE))), "merge-profile --out without --publish"
        for bad, why in ((b"not a profile at all, no" + bytes(16), "not an LLVM raw profile"),
                         (RAW_MAGIC + struct.pack("<QQQ", 10, 0, 0) + bytes(64), "no counted functions")):
            open(os.path.join(prof, "zz.profraw"), "wb").write(bad)
            try:
                vkprofile.merge_profile(args, root, fake_run)
                fail("merge-profile merged a file that is %s" % why)
            except SystemExit as e:
                if why not in str(e):
                    raise
        os.remove(os.path.join(prof, "zz.profraw"))
        try:
            vkprofile.merge_profile(args, root, lambda cmd, **kw: types.SimpleNamespace(returncode=1, stdout=""))
            fail("merge-profile passed though llvm-profdata failed")
        except SystemExit as e:
            if "wrote no profile" not in str(e):
                raise

def game_copy(tour):
    import types
    real_run = tour.subprocess.run

    def no_reflinks(cmd, *a, **kw):   # (whatever this machine's drive can do, the ext4 path)
        if "--reflink=always" in cmd:
            return types.SimpleNamespace(returncode=1)
        return real_run(cmd, *a, **kw)
    tour.subprocess.run = no_reflinks
    try:
        with tempfile.TemporaryDirectory() as d:
            game = os.path.join(d, "game")
            for rel, data in (("romfs/Pack/a.pack", b"A" * 4096), ("romfs/b.bin", b"B"), ("longshot-game", b"\x7fELF"),
                              ("cache/longshot_programs.bin", b"P"), ("longshot_options.ini", b"dlss=2\n"), ("image.bin", b"I")):
                os.makedirs(os.path.dirname(os.path.join(game, rel)), exist_ok=True)
                with open(os.path.join(game, rel), "wb") as f:
                    f.write(data)
            copy = game + "-tour"
            import contextlib
            import io
            said = io.StringIO()
            with contextlib.redirect_stdout(said):
                seal = tour.copy_game(game, copy)
            said = said.getvalue()
            assert not ("the reflink copy failed" not in said or "no room" not in said), "the fallback's line does not allow for a full drive: %r" % said
            assert not (not seal or sorted(seal) != [os.path.join("Pack", "a.pack"), "b.bin"]), "the copy's romfs/ stamp is %s" % seal
            for rel in ("romfs/Pack/a.pack", "romfs/b.bin"):
                assert not (os.stat(os.path.join(game, rel)).st_ino != os.stat(os.path.join(copy, rel)).st_ino), "%s is not hard-linked in the copy" % rel
            for rel in ("longshot-game", "cache/longshot_programs.bin", "longshot_options.ini", "image.bin"):
                p = os.path.join(copy, rel)
                assert not (os.path.islink(p) or os.stat(p).st_ino == os.stat(os.path.join(game, rel)).st_ino), "%s in the copy is not a file of its own" % rel
            with open(os.path.join(copy, "cache/longshot_programs.bin"), "ab") as f:   # (as the program cache appends)
                f.write(b"more")
            assert not (open(os.path.join(game, "cache/longshot_programs.bin"), "rb").read() != b"P"), "a write to the copy's cache reached the game folder"
            assert not (tour.romfs_changed(copy, seal)), "an untouched romfs/ was reported changed"
            with open(os.path.join(copy, "romfs/b.bin"), "r+b") as f:   # (a write the game should never make)
                f.write(b"X")
            assert not (tour.romfs_changed(copy, seal) != ["b.bin"]), "a write into the hard-linked romfs/ was not found"
            shutil.rmtree(copy)
            assert not (open(os.path.join(game, "romfs/Pack/a.pack"), "rb").read() != b"A" * 4096), "removing the copy changed the game folder"
    finally:
        tour.subprocess.run = real_run

def rec(vs, fs, topo):
    r = bytearray(PipelineTour.states.SIZE)
    struct.pack_into("<QQ", r, 0, vs, fs)
    struct.pack_into("<I", r, 44, topo)
    return bytes(r)


class PipelineTour(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        global bridge, drive, lists, memory, route, vkprofile
        cls.tour = load("scripts/pipeline_tour.py", "pipeline_tour")
        import longshot_bridge as bridge
        from tours import drive, lists, memory, route, vkprofile
        cls.a, cls.states = route.actions(), lists.state_tool()

    def test_source(self):
        source(self.tour, self.a)

    def test_routes(self):
        routes(self.tour, self.a)

    def test_presses(self):
        presses(self.tour)

    def test_cli(self):
        cli(self.tour, self.a)

    def test_list_tools(self):
        list_tools(self.tour, self.states, rec)

    # (the fake bridge is a Unix socket; longshot_bridge.py opens a named pipe on Windows, whatever its Python has)
    @unittest.skipUnless(os.name != "nt" and hasattr(socket, "AF_UNIX"),
                         "the bridge is a Unix socket: the tour runs on Linux, checked there")
    def test_bridge_driving(self):
        bridge_driving(self.tour, self.a, self.states, rec)

    def test_folder_kept(self):
        folder_kept(self.tour)

    def test_memory_guard(self):
        memory_guard(self.tour, self.a)

    def test_worth(self):
        worth(self.tour, self.states, rec)

    def test_vk_profile(self):
        vk_profile(self.tour, self.a)

    def test_the_committed_profile_is_the_recordings(self):
        from tours import vkprofile
        with open(os.path.join(ROOT, vkprofile.RECORDINGS, "SHA256SUMS"), encoding="utf-8") as f:
            committed = f.read()
        with open(os.path.join(ROOT, vkprofile.VK_PROFILE), "rb") as f:
            self.assertEqual(committed, vkprofile.sums(f.read(), vkprofile.recordings(ROOT)),
                             "a recording changed and the profile was not made again: python -I scripts/pipeline_tour.py merge-profile --remake")

    def test_game_copy(self):
        cp = shutil.which("cp")
        if cp is None:
            self.skipTest("copying and hard-linking the fixture requires GNU cp")
        version = subprocess.run([cp, "--version"], capture_output=True, timeout=5, check=False)
        if version.returncode or b"GNU coreutils" not in version.stdout:
            self.skipTest("copying and hard-linking the fixture requires GNU cp")
        game_copy(self.tour)

    def test_game_copy_refuses_low_space(self):
        with tempfile.TemporaryDirectory() as d:
            game, copy = os.path.join(d, "game"), os.path.join(d, "copy")
            os.makedirs(os.path.join(game, "romfs"))
            with mock.patch.object(self.tour.subprocess, "run", return_value=subprocess.CompletedProcess([], 1)) as cp, \
                    mock.patch.object(self.tour.shutil, "disk_usage", return_value=mock.Mock(free=1 << 20)):
                with self.assertRaisesRegex(SystemExit, "free"):
                    self.tour.copy_game(game, copy)
                cp.assert_called_once()
            self.assertFalse(os.path.lexists(copy))

    def test_game_copy_refuses_linked_romfs(self):
        with tempfile.TemporaryDirectory() as d:
            game, copy, target = (os.path.join(d, name) for name in ("game", "copy", "romfs-elsewhere"))
            os.mkdir(game)
            os.mkdir(target)
            symlink(self, os.path.join(game, "romfs"), target, directory=True)
            with mock.patch.object(self.tour.subprocess, "run", return_value=subprocess.CompletedProcess([], 1)) as cp:
                with self.assertRaisesRegex(SystemExit, "hard-link"):
                    self.tour.copy_game(game, copy)
                cp.assert_called_once()
            self.assertFalse(os.path.lexists(copy))
