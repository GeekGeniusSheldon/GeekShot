# Shared helpers of tests/py: the repository root (scripts/ on sys.path), a script loaded by its path, a temporary folder.
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def load(path, name=None):
    path = ROOT / path
    spec = importlib.util.spec_from_file_location(name or path.stem, path)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


def tmpdir(test):
    d = Path(tempfile.mkdtemp(prefix="ls-py-"))
    test.addCleanup(shutil.rmtree, d, True)
    return d


def symlink(test, link, target, *, directory=False):
    """Create a real fixture link, skipping only when Windows denies symlink creation."""
    try:
        os.symlink(target, link, target_is_directory=directory)
    except OSError as exc:
        if os.name == "nt" and getattr(exc, "winerror", None) == 1314:
            test.skipTest("creating a symlink requires an unavailable Windows privilege (WinError 1314)")
        raise


def temp_repo(test, files=None):
    d = tmpdir(test)
    for name, text in (files or {}).items():
        (d / name).parent.mkdir(parents=True, exist_ok=True)
        (d / name).write_text(text, encoding="utf-8")
    git = ["git", "-C", str(d), "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false"]
    subprocess.run(git[:3] + ["init", "-q", "-b", "main"], check=True)
    if files:
        subprocess.run(git + ["add", "-A"], check=True)
        subprocess.run(git + ["commit", "-qm", "init"], check=True)
    return d


def block(text, marker):
    return load("tests/tools/cuts.py", "ls_cuts").block(text, marker, "source")[0]


def between(text, start, end):
    return load("tests/tools/cuts.py", "ls_cuts").between(text, start, end, "source")[0]


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")
