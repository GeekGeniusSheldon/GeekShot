# scripts/perf.py names a profile's frames from the game folder the profile was written in (profiling/folder.py).
import os
import unittest
from unittest import mock

from tests.py.support import tmpdir
from profiling import folder


class DefaultMaps(unittest.TestCase):
    def test_the_game_folder_above_the_profile(self):
        with mock.patch.dict(os.environ):
            os.environ.pop("RX_MAPS", None)
            game = tmpdir(self) / "rt-x"
            prof = game / "diagnostics" / "logs" / "profile-20261129-002536"
            prof.mkdir(parents=True)
            self.assertIsNone(folder.default_maps(str(prof)))
            (game / "longshot-game").write_bytes(b"")
            self.assertEqual(folder.default_maps(str(prof)), str(game))
            copied = game / "copy" / "profile-1"
            copied.mkdir(parents=True)
            self.assertEqual(folder.default_maps(str(copied)), str(game))
