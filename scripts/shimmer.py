"""Standalone CLI wrapper for `scripts/devtools/shimmer.py` (`dev.py shimmer`)."""
import os
import sys

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from devtools import shimmer  # noqa: E402

if __name__ == "__main__":
    raise SystemExit(shimmer.main())
