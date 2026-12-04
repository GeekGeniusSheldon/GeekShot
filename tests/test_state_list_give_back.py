# SPDX-License-Identifier: GPL-3.0-or-later
"""The programs a start reads in to note the state lists' pipelines are let go again once noted, their records back in the
program cache's list (gpu/vk/vk_draw.cpp state_list_prepare, gpu/vk/vk_progcache.cpp program_cache_give_back).
RX_VK_STATE_GIVE_BACK=0 keeps them.

The start that prepares the shaders (a first start, a new translator, an update's lists) reads every program a state list
names in whole and kept them all for the session with their shader modules, whose SPIR-V the driver keeps in the process's
heap. On a Steam Machine (16 GB, RADV) a first start read 23,926 of them: malloc held 4,683 MB in use from the title to the
end of the session where a later start holds 1,133-1,761 MB, and the process went 4-5 GB into swap. Their records were out
of the list, so the loads at the game's create calls had nothing to read for them (15,241 create calls with nothing kept,
a later start 2,404) and their pipelines were made at their first draws: 7,731 new graphics pipelines and 15,577 draws left
out in play, a later start 12 and 55. Checked here without a GPU or game:
- state_list_prepare gives its programs back after the last note, where the start loads at the game's create calls
  (precompile_warm borrows its programs; RX_VK_LOAD=start's precompile_run builds from those in memory, so there they
  stay), behind its switch, which has its row;
- program_cache_give_back, cut out of vk_progcache.cpp with program_cache_load_some and the cache's readers, run on a real
  program cache file with tests/linux_pressure_test.cpp's stand-ins: the programs state_list_prepare read, and a variant it
  made whose record the list names, are let go with their modules and layouts, and their records are in the list again in
  the file's order, read back as the same variants with the same SPIR-V; a mesh fallback program, a variant no record names
  and a program whose modules were let go for play stay; a cache that is off or compressed gives nothing back;
- the same with the shader store (gpu/vk/spirv_pack.h).

python -I -B tests/test_state_list_give_back.py [--cxx clang++]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def block(text, marker):
    if text.count(marker) != 1:
        raise SystemExit("FAIL: no single " + marker)
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def check_source():
    draw = (ROOT / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    prep = block(draw, "void state_list_prepare(")
    for needle, why in (
            ("program_cache_load_some(keys, [](Program& p) { ensure_layout(p); }, false);",
             "state_list_prepare no longer reads the state lists' programs in by their keys"),
            ("const ProgramsGivenBack back = program_cache_give_back(keys);",
             "state_list_prepare keeps the programs it read in for the session: their modules' SPIR-V stays in the heap, and "
             "no create call loads them"),
            ('static const bool give_back = env_on_or("RX_VK_STATE_GIVE_BACK", 1);', "the give-back has no switch, or is off unset"),
            ("if (give_back && programs_load_at_create()) {",
             "the give-back is not kept to the starts that load at the game's create calls")):
        if needle not in prep:
            raise SystemExit("FAIL: " + why + " (looked for: " + needle + ")")
    # (after the last use of a program read in: the notes are made from them)
    if not prep.index("added += pipeline_note(") < prep.index("program_cache_give_back(keys)"):
        raise SystemExit("FAIL: state_list_prepare gives its programs back before it has noted their pipelines")
    if prep.count("program_cache_give_back(") != 1:
        raise SystemExit("FAIL: state_list_prepare has another give-back call")
    # (why only there: the warm pass of a start that loads at create borrows each program, and start's precompile does not)
    if "program_cache_borrow(progs[i]," not in block(draw, "void precompile_warm("):
        raise SystemExit("FAIL: precompile_warm no longer borrows its programs: it needs those state_list_prepare read in")
    if "program_find(n.prog, n.variant)" not in block(draw, "void precompile_run("):
        raise SystemExit("FAIL: precompile_run no longer builds its notes from the programs in memory: the give-back's gate "
                         "(programs_load_at_create) wants looking at again")
    table = (ROOT / "gpu/vk/switches.def").read_text(encoding="utf-8")
    if "SW(RX_VK_STATE_GIVE_BACK, kill, bool," not in table:
        raise SystemExit("FAIL: RX_VK_STATE_GIVE_BACK has no row in gpu/vk/switches.def")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++") or "g++")
    args = parser.parse_args()
    check_source()

    shader = (ROOT / "gpu/vk/vk_shader.cpp").read_text(encoding="utf-8")
    cache = (ROOT / "gpu/vk/vk_progcache.cpp").read_text(encoding="utf-8")
    cache_h = (ROOT / "gpu/vk/vk_progcache.h").read_text(encoding="utf-8")
    header = (ROOT / "gpu/vk/vk_shader.h").read_text(encoding="utf-8")
    draw = (ROOT / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    prep = block(draw, "void state_list_prepare(")
    decision = prep[prep.index('static const bool give_back = env_on_or("RX_VK_STATE_GIVE_BACK", 1);'):]
    decision = decision[:decision.index('    if (open_seed')]
    decision = decision.replace("const ProgramsGivenBack back =", "back =")

    structs = "\n".join(block(header, m) + ";" for m in ("struct Stage {", "struct Program {", "struct ProgramsGivenBack {"))
    structs += "\n" + block(cache_h, "struct DiskRecord {") + ";"
    functions = "\n".join(block(shader, m) for m in ("uint64_t answers_hash(", "bool answers_fit("))
    functions += "\n" + block(cache, "void idx_put(")
    functions += "\n" + block(cache_h, "struct Reader {") + ";\n"
    functions += cache[cache.index("void put_bytes("):cache.index("void program_cache_save(")]
    functions += block(cache, "void program_cache_save(") + "\n" + block(cache, "bool program_cache_payload(") + "\n"
    functions += block(cache, "void program_cache_read(") + "\n"
    functions += block(cache, "bool program_cache_variant(") + "\n"
    functions += block(cache, "size_t program_cache_load_some(") + "\n"
    functions += block(cache, "namespace module_remake {") + "\n"
    for m in ("bool program_modules_dropped(", "size_t program_cache_drop_loaded(", "bool give_back_record(",
              "ProgramsGivenBack program_cache_give_back("):
        functions += block(cache, m) + "\n"

    flags = ["-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-D_CRT_SECURE_NO_WARNINGS"]
    with tempfile.TemporaryDirectory(prefix="state-give-back-") as tmp:
        folder = Path(tmp).resolve()
        (folder / "cache_types.inc").write_text(structs, encoding="utf-8")
        (folder / "cache_functions.inc").write_text(functions, encoding="utf-8")
        (folder / "give_back_decision.inc").write_text(decision, encoding="utf-8")
        exe = folder / "state-give-back-test.exe"
        # (the shader store's zstd: the renderer's own, third_party/zbic's single file, compiled as C, as test_spirv_pack.py)
        zbic = ROOT / "third_party/zbic"
        zstd = folder / "zstd.o"
        subprocess.run([args.cxx, "-x", "c", "-O1", "-I" + str(zbic), "-c", str(zbic / "zstd.c"), "-o", str(zstd)], check=True, cwd=folder)
        subprocess.run([args.cxx, *flags, "-I" + str(folder), "-I" + str(ROOT / "tests"), "-I" + str(zbic),
                        str(ROOT / "tests/state_list_give_back_test.cpp"), str(zstd), "-o", str(exe)], check=True, cwd=folder)
        for enabled in (True, False):
            env = os.environ.copy()
            env.pop("RX_VK_STATE_GIVE_BACK", None)
            if not enabled:
                env["RX_VK_STATE_GIVE_BACK"] = "0"
            for with_store in (False, True):
                run_dir = folder / (f"{enabled}-{with_store}")
                run_dir.mkdir()
                cmd = [str(exe), str(run_dir)]
                if with_store:
                    cmd.append(str(folder / "store"))
                subprocess.run(cmd, check=True, timeout=30, env=env)
    print("PASS: the state lists' programs are let go once their pipelines are noted, their records back in the program "
          "cache's list; RX_VK_STATE_GIVE_BACK=0 keeps them")
    return 0


if __name__ == "__main__":
    sys.exit(main())
