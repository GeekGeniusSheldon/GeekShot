# scripts/memtour.py reads the renderer's budget line (gpu/vk/mem_account.h) into its columns, one for exactly the
# pools vk_texture.cpp and vk_memory.cpp register, in their give-back order.
from tests.py.support import ROOT
import importlib.util
import re
import tempfile
import unittest
from pathlib import Path

LINE = ("vk: budget: VRAM 4121 of 7802 MB (4500 MB by the driver, 378 MB unaccounted): textures 3480, target pool 512, "
        "staging 128, others 1; RAM 3188 MB (the process's private memory 18200 MB): imports 2100, captures 512, capture spares "
        "512, staging 64, others 0")

def load_memtour():
    spec = importlib.util.spec_from_file_location("memtour", ROOT / "scripts" / "memtour.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m

def check_memtour(mt, line):
    need = lambda ok, what: ok or _fail(what)
    need(line == LINE, "the fixture's line is\n%s\nnot\n%s" % (line, LINE))
    row = mt.parse_budget("[hos host] " + line + "\r\n")
    need(row is not None and sorted(row) == sorted(mt.BUDGET_COLUMNS), "parse_budget does not give every budget column")
    want = dict.fromkeys(mt.BUDGET_COLUMNS, 0)
    want.update(vram_sum=4121, vram_allowed=7802, vram_driver=4500, vram_unaccounted=378, vram_textures=3480,
                vram_target_pool=512, vram_staging=128, vram_others=1, ram_sum=3188, ram_private=18200, ram_imports=2100,
                ram_captures=512, ram_capture_spares=512, ram_staging=64, ram_others=0)
    need(mt.parse_budget(line.replace("378 MB unaccounted", "unaccounted n/a")) == dict(want, vram_unaccounted=""),
         "a line with no count from the driver does not leave vram_unaccounted empty and read the rest")
    need(row == want, "the line's columns are %s" % {k: v for k, v in row.items() if v != want[k]})
    row = mt.parse_budget("vk: budget: VRAM 4121 of 7802 MB (4000 MB by the driver, -121 MB unaccounted): textures 4000, a new "
                          "pool 120, others 1; RAM 0 MB (the process's private memory 5 MB): none")
    need(row["vram_unaccounted"] == -121 and row["vram_others"] == 121 and row["vram_textures"] == 4000, "a new pool, below zero")
    need(row["ram_sum"] == 0 and row["ram_private"] == 5 and row["ram_others"] == 0 and row["ram_imports"] == 0, "no RAM pool")
    need(mt.parse_budget("vk: VRAM: 4000 MB used of 5249 MB allowed") is None, "another line is taken for the budget's")
    need(mt.COLUMNS[:14] == ["t", "wall", "pid", "rss", "anon", "shmem", "file", "vmswap", "swap_all", "shmem_swapped",
                             "game_total", "memavail", "swapused", "sys_shmem"] and mt.COLUMNS[14:] == mt.BUDGET_COLUMNS,
         "mem.csv's columns from before are not first, in their order")
    with tempfile.TemporaryDirectory(prefix="mem-account-log-") as tmp:
        log = Path(tmp) / "log.txt"
        reader = mt.BudgetLog(log)
        need(reader.newest() == {}, "a log that is not there yet gives columns")
        older = line.replace("VRAM 4121", "VRAM 4000")
        with open(log, "ab") as f:
            f.write(b"vk: memory: working set 1 MB\n" + older.encode() + b"\n" + line.encode()[:40])   # (the newest: half written)
        need(reader.newest().get("vram_sum") == 4000, "the newest whole budget line is not the one read")
        with open(log, "ab") as f:
            f.write(line.encode()[40:] + b"\nvk: textures: decoded ASTC 1 MB\n"
                    b"vk: budget: gave back 300 MB from target pool at 92% of the allowance\n")
        need(mt.parse_budget("vk: budget: gave back 300 MB from target pool at 92% of the allowance") is None,
             "the arbiter's line is taken for the pools'")
        need(reader.newest().get("vram_sum") == 4121, "a line finished since the last look is not read")
        need(reader.newest().get("vram_sum") == 4121, "with nothing new in the log the last line's columns are lost")
        need(mt.BudgetLog(None).newest() == {}, "no log gives columns")

def _fail(what):
    raise AssertionError("memtour: " + what)

class MemAccount(unittest.TestCase):
    def test_memtour_reads_the_line(self):
        check_memtour(load_memtour(), LINE)

    def test_memtour_columns_are_the_registered_pools(self):
        mt = load_memtour()
        vk = ROOT / "gpu" / "vk"
        tex, mem = (vk / "vk_texture.cpp").read_text(encoding="utf-8"), (vk / "vk_memory.cpp").read_text(encoding="utf-8")
        names = [n for t in (tex, mem) for n in re.findall(r'\badd\(\{"([^"]+)",', t)]
        self.assertGreaterEqual(len(names), 10)
        self.assertEqual(len(set(names)), len(names))
        self.assertEqual(set(names), set(mt.BUDGET_VRAM + mt.BUDGET_RAM))
        order = {}
        for t in (tex, mem):
            for m in re.finditer(r"\}, (\d+),\n\s+\[\]\(const Ask& a\) -> uint64_t \{", t):
                order[re.findall(r'\badd\(\{"([^"]+)",', t[:m.start()])[-1]] = int(m[1])
        self.assertEqual(order, {"capture spares": 1, "staging": 2, "blocks free": 3, "target pool": 4})
