"""Nothing of the mod API's own takes the player to a map: only a mod's `world.travel` asks the game for a map change.

Dev mode used to reload the map after a change to its files, entering it through an entrance, which started a story
cutscene (Longshot #3148). The game's map change is asked by `game_core::travel`'s `ask_teleport` and `ask_age`, so the
API's sources may call them in the world service alone; dev mode has no game-free run that could show it. The crate's
unit tests (each `tests.rs`, a `#[cfg(test)] mod tests;`) are not the API's own and may ask, as loader's does to see that
nothing else asked in between.
python -I -B tests/test_no_map_reload.py
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
API = ROOT / "game/crates/api/src"
ASKS = re.compile(r"\bask_(teleport|age)\b")
ALLOWED = {"services/world.rs"}   # (world.travel and world.setAge: a mod's own ask)


def main():
    asked = {}
    for path in sorted(API.rglob("*.rs")):
        name = path.relative_to(API).as_posix()
        if path.name == "tests.rs":   # (a unit test of the crate's, built only with cfg(test))
            continue
        code = "\n".join(line.split("//")[0] for line in path.read_text(encoding="utf-8").split("\n"))
        if ASKS.search(code):
            asked[name] = len(ASKS.findall(code))
    if not ALLOWED <= set(asked):
        raise SystemExit("the world service no longer asks for a map change: this check reads nothing")
    extra = sorted(set(asked) - ALLOWED)
    if extra:
        raise SystemExit("a map change is asked outside world.travel: " + ", ".join(extra))
    print("OK: only %s asks for a map change" % ", ".join(sorted(ALLOWED)))


if __name__ == "__main__":
    main()
