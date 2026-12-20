# Shared helpers of tests/py: the repository root (scripts/ on sys.path), a script loaded by its path, a temporary folder.
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def windows_bash_dirs(entries):
    """Windows PATH folders to search for native Bash, skipping WSL launchers."""
    dirs = []
    for entry in entries:
        # os.get_exec_path splits on semicolons. Only unwrap a matching pair of quotes.
        if entry.startswith('"') and entry.endswith('"'):
            entry = entry[1:-1]
        folder = Path(entry)
        if not entry or '"' in entry or folder.name.lower() in ("system32", "sysnative", "windowsapps"):
            continue
        # A Git shim can come first. Git for Windows' bin/bash.exe can leave a child holding the pipes
        # on timeout, so try its own shell before the launcher at each Git directory on PATH.
        if folder.name.lower() in ("bin", "cmd") and (folder / "git.exe").is_file():
            dirs.append(str(folder.parent / "usr" / "bin"))
        dirs.append(entry)
    return dirs


def run_bash(script, *args, env=None, check=True, timeout=30):
    """Run a CI script with native paths. A bare bash on Windows can start WSL before searching PATH."""
    bash = "bash"
    if os.name == "nt":
        dirs = windows_bash_dirs(os.get_exec_path())
        bash = shutil.which("bash.exe", path=os.pathsep.join(dirs))
        if not bash:
            raise FileNotFoundError("The CI script checks need Bash (Git Bash on Windows)")
        env = dict(os.environ if env is None else env)
        env["PATH"] = os.pathsep.join([str(Path(bash).parent), *os.get_exec_path(env)])
    return subprocess.run([bash, script.as_posix(), *args], env=env, capture_output=True, text=True, check=check,
                          timeout=timeout)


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
