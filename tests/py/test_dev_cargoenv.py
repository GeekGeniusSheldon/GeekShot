# scripts/devtools/cargoenv.py: a build job's cargo gets its checkout's own target folder under the shared root and the
# PC's sccache, and nothing its environment sets already; LONGSHOT_SCCACHE=0 turns the cache off.
import os
import tempfile
import unittest

from devtools import cargoenv

class CargoEnv(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.env = {"LONGSHOT_CARGO_TARGET_ROOT": os.path.join(self.d, "shared"), "PATH": ""}

    def test_one_folder_per_checkout(self):
        a = cargoenv.target_dir(os.path.join(self.d, "ws-a"), self.env)
        b = cargoenv.target_dir(os.path.join(self.d, "ws-b"), self.env)
        self.assertNotEqual(a, b)
        self.assertEqual(os.path.dirname(a), os.path.join(self.d, "shared"))
        self.assertEqual(a, cargoenv.target_dir(os.path.join(self.d, "ws-a"), self.env))

    def test_defaults_keep_what_is_set(self):
        tree = os.path.join(self.d, "ws")
        env = dict(self.env, LONGSHOT_SCCACHE="/x/sccache")
        got = cargoenv.defaults(tree, env)
        self.assertEqual(got["CARGO_TARGET_DIR"], cargoenv.target_dir(tree, env))
        self.assertEqual((got["RUSTC_WRAPPER"], got["CARGO_INCREMENTAL"]), ("/x/sccache", "0"))
        self.assertEqual(cargoenv.defaults(tree, dict(env, CARGO_TARGET_DIR="/mine", RUSTC_WRAPPER="w")), {})

    def test_sccache_off(self):
        got = cargoenv.defaults(os.path.join(self.d, "ws"), dict(self.env, LONGSHOT_SCCACHE="0"))
        self.assertNotIn("RUSTC_WRAPPER", got)

    def test_checkout(self):
        tree = os.path.join(self.d, "ws")
        os.makedirs(os.path.join(tree, ".jj"))
        os.makedirs(os.path.join(tree, "a", "b"))
        open(os.path.join(tree, "Cargo.toml"), "w").close()
        self.assertEqual(cargoenv.checkout(os.path.join(tree, "a", "b")), tree)
        self.assertIsNone(cargoenv.checkout(self.d))
