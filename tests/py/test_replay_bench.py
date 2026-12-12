# scripts/replay_bench.py's comparisons: the census compared, the draws and dispatches that reached Vulkan, the --env
# names it refuses, a side's environment.
import json
import unittest

import replay_bench as rb

BASE = {"pixels": "1", "storage": "s", "stream": "o", "census": {"vkCmdDraw": [10, "a"], "vkCmdPushConstants": [5, "b"]}}

def changed(**kw):
    other = json.loads(json.dumps(BASE))
    for k, v in kw.pop("census", {}).items():
        if v is None:
            del other["census"][k]
        else:
            other["census"][k] = v
    other.update(kw)
    return rb.compare(BASE, other)

class Compare(unittest.TestCase):
    def test_each_difference_named(self):
        self.assertEqual(changed(), [])
        for census, want in (({"vkCmdDraw": [11, "a"]}, "vkCmdDraw: 10 calls vs 11"),
                             ({"vkCmdPushConstants": [5, "c"]}, "vkCmdPushConstants: 5 calls each, with other arguments"),
                             ({"vkCmdDraw": None}, "vkCmdDraw: only in A (10 calls)"),
                             ({"vkCmdBindPipeline": [1, "d"]}, "vkCmdBindPipeline: only in B (1 calls)")):
            self.assertEqual(changed(census=census), [want])
        self.assertEqual(changed(pixels="2"), ["the picture: 1 vs 2"])
        self.assertEqual(changed(storage="t"), ["the storage buffers the dispatches wrote: s vs t"])
        self.assertEqual(changed(stream="p"), ["the same commands in another order"])
        self.assertEqual(changed(stream="p", census={"vkCmdDraw": [11, "a"]}), ["vkCmdDraw: 10 calls vs 11"])

    def test_recorded(self):
        res = {"frames": 4, "draws": 10, "dispatches": 2,
               "census": {"vkCmdDrawIndexed": [40, "a"], "vkCmdDispatch": [8, "b"], "vkCmdBindPipeline": [3, "c"]}}
        self.assertTrue(rb.recorded(res)[1])
        res["census"]["vkCmdDrawIndexed"] = [36, "a"]
        self.assertFalse(rb.recorded(res)[1])
        self.assertIn("9 of 10 draws", rb.recorded(res)[0])
        res["census"]["vkCmdDrawIndexed"], res["census"]["vkCmdDispatch"] = [40, "a"], [12, "b"]
        self.assertFalse(rb.recorded(res)[1])

    def test_env(self):
        self.assertTrue(rb.env_refused(["RX_VK_PART_MAX=1024"]))   # (a SETTING row)
        self.assertTrue(rb.env_refused(["LONGSHOT_SET=a:b=1"]))
        self.assertFalse(rb.env_refused(["RX_VK_ASYNC=1"]))         # (a switch)
        self.assertEqual(rb.child_env({"RX_VK_X": "0", "PATH": "p"}, ["RX_VK_X=1"]), {"PATH": "p", "RX_VK_X": "1"})
        self.assertEqual(rb.child_env({"RX_VK_X": "0", "hos_fps_max": "60"}, []), {})
