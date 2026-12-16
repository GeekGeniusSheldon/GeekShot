# scripts/replay_bench.py's comparisons: the census compared, the draws and dispatches that reached Vulkan, the --env
# names it refuses, a side's environment.
import json
import tempfile
import unittest
from pathlib import Path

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


class ApiVersion(unittest.TestCase):
    def test_the_builders_hash_of_the_interfaces_headers(self):
        # (builder/crates/build-compile/src/generated/version.rs's test has the same files and the same value)
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "gpu" / "vk").mkdir(parents=True)
            (root / "game").mkdir()
            api = root / "gpu" / "vk" / "vk_api.h"
            guard = b"#ifndef MKWVK_API_VERSION\r\n#define MKWVK_API_VERSION 0u\r\n#endif\r\n"   # (the header's own form)
            api.write_bytes(b'#include "../../game/caps.h"\r\n#include <stdint.h>\r\n' + guard)
            (root / "game" / "caps.h").write_bytes(b"typedef struct Caps { int a; } Caps;\n")
            self.assertEqual(rb.api_headers(root), ["game/caps.h", "gpu/vk/vk_api.h"])
            self.assertEqual(rb.api_define(root), "-DMKWVK_API_VERSION=0xc8d7ce39u")
            api.write_bytes(b'#include "../../game/caps.h"\n#include <stdint.h>\n' + guard.replace(b"\r\n", b"\n"))
            self.assertEqual(rb.api_define(root), "-DMKWVK_API_VERSION=0xc8d7ce39u")   # (line ends aside)
            (root / "game" / "caps.h").write_bytes(b"typedef struct Caps { int a, b; } Caps;\n")
            self.assertNotEqual(rb.api_define(root), "-DMKWVK_API_VERSION=0xc8d7ce39u")

    def test_a_tree_from_before_the_hash_takes_its_own_number(self):
        # (main before this change: #define MKWVK_API_VERSION 108, no #ifndef; its renderer says 108, its bench must too)
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "gpu" / "vk").mkdir(parents=True)
            (Path(d) / "gpu" / "vk" / "vk_api.h").write_text("#define MKWVK_API_VERSION 108   /* (108, ...) */\n")
            self.assertIsNone(rb.api_define(d))

    def test_the_trees_interface_is_vk_api_h_and_what_it_includes(self):
        self.assertRegex(rb.api_define(rb.ROOT), r"^-DMKWVK_API_VERSION=0x[0-9a-f]{8}u$")   # (this tree: hashed)
        self.assertEqual(rb.api_headers(rb.ROOT)[-1], "gpu/vk/vk_api.h")
        self.assertIn("game/settings_caps.h", rb.api_headers(rb.ROOT))
