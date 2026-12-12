# tests/py: the Python tools' tests (python3 -m unittest tests.py.test_x). Their imports find scripts/ first.
import sys
from pathlib import Path

_SCRIPTS = str(Path(__file__).resolve().parents[2] / "scripts")
if _SCRIPTS not in sys.path:
    sys.path.insert(0, _SCRIPTS)
