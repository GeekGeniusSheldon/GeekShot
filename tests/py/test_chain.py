# scripts/perf.py chain (scripts/profiling/chain.py) walks a frame back from its present through waits, signals and
# virtual-core grants (HOS_CHAIN, host/hos_chain.c).
import unittest

from tests.py.support import ROOT, tmpdir
from profiling import chain

P, M, W = 0, 1, 2


def write(path, names, recs):
    with open(path, "wb") as f:
        f.write(b"HOSCHAIN1\n" + "".join("thread %d %s\n" % x for x in enumerate(names)).encode())
        f.write(("records %d\n" % len(recs)).encode())
        for t, kind, th, key, lr in recs:
            f.write(chain.REC.pack(t, key, lr, th, kind))


class Chain(unittest.TestCase):
    def test_layout_matches_the_host(self):
        hdr = (ROOT / "host" / "hos.h").read_text(encoding="utf-8")
        self.assertIn("enum { HOS_CHAIN_WAIT = 1, HOS_CHAIN_WOKE, HOS_CHAIN_SIGNAL, HOS_CHAIN_SLEEP, HOS_CHAIN_AWAKE, "
                      "HOS_CHAIN_PRESENT };", hdr)
        self.assertEqual((chain.WAIT, chain.WOKE, chain.SIGNAL, chain.SLEEP, chain.AWAKE, chain.PRESENT), (1, 2, 3, 4, 5, 6))
        src = (ROOT / "host" / "hos_chain.c").read_text(encoding="utf-8")
        self.assertIn('"%s"' % chain.REC.format, src)
        self.assertTrue(chain.REC.size == 32 and "} ChainRec;" in src)
        vc = (ROOT / "host" / "hos_thread.c").read_text(encoding="utf-8")
        self.assertIn("return 1ULL << 63 | (uint64_t)(uintptr_t)t;", vc)
        self.assertEqual(chain.VCORE, 1 << 63)

    def test_unnamed_thread(self):
        path = tmpdir(self) / "chain.bin"
        write(path, ["Presentation", ""], [(0, chain.PRESENT, 0, 0, 0)])
        self.assertEqual(path.read_bytes().split(b"\n")[2], b"thread 1 ")
        names, loaded = chain.load(str(path))
        self.assertEqual(names, {0: "Presentation", 1: "thread-1"})
        self.assertEqual(len(loaded), 1)

    def test_the_path_adds_up_to_the_frame(self):
        Q, E, VC = 0x100, 0x200, chain.VCORE | 0x7000
        W_, K, S = chain.WAIT, chain.WOKE, chain.SIGNAL
        recs = sorted([(0, chain.PRESENT, P, 0, 0),
                       (1000, W_, P, Q, 0x10), (5000, S, M, Q, 0x20), (5100, K, P, Q, 0x10),
                       (1000, W_, M, E, 0x30), (4000, S, W, E, 0x40),
                       (4060, W_, M, VC, 0x30), (4150, S, W, VC, 0x50), (4200, K, M, VC, 0x30),
                       (4250, K, M, E, 0x30),
                       (2000, chain.SLEEP, W, 500, 0x60), (2500, chain.AWAKE, W, 500, 0x60),
                       (9000, chain.PRESENT, P, 1, 0)])
        path = tmpdir(self) / "chain.bin"
        write(path, ["Presentation", "Main", "Worker"], recs)
        names, loaded = chain.load(str(path))
        self.assertEqual(names, {0: "Presentation", 1: "Main", 2: "Worker"})
        blocks, signals, presents = chain.build(loaded)
        acc = chain.Acc()
        chain.walk(P, presents[P][1], presents[P][0], blocks, signals, acc)
        got = dict(acc.by)
        self.assertEqual(got, {(P, "running"): 3900, (P, "signal to running"): 100, (M, "running"): 800,
                               (M, "waiting for a virtual core"): 140, (M, "signal to running"): 60,
                               (W, "running"): 3500, (W, "sleep"): 500})
        self.assertEqual(sum(got.values()), 9000)
        self.assertEqual(acc.cores, {(M, W): 140})
        self.assertEqual(dict(acc.stretches), {(P, "woken at lr 0x10", "the present"): 3900,
                                               (M, "woken at lr 0x30", "signal at lr 0x20"): 940,
                                               (W, "the frame before's present", "signal at lr 0x40"): 4000})
        self.assertEqual(acc.handn, {(P, 0x10, M, 0x20): 1, (M, 0x30, W, 0x40): 1})
