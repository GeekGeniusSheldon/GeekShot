"""The libraries the checks link instead of compiling the same sources each: the shader recompiler (Eden's IR, its
passes, its SPIR-V back end and Sirit, 69 sources) was compiled again by every check that runs it, and Sirit alone by
fifteen more. Each library here is its sources (globs under a checkout), its flags and its include folders, built into
<folder>/<key>/lib<name>.a, where the key is the compiler (its --version and -dumpmachine), the flags and the bytes of every
file under the library's source and include folders (and the SPIR-V headers'): a change anywhere there is a new library,
and the same tree with the same compiler finds the one made before, in any checkout. Its objects compile in parallel,
each through tests/check_cache.py when the compile cache is on, so a library one file changed in compiles that file alone.

tests/run_all.py builds the libraries of the checks it runs before it starts them (a test declares them in
RUN_ALL_LIBS, and gets an archive's path from {lib:NAME} in RUN_ALL_ARGS); LONGSHOT_TEST_LIBS=<dir> makes it take them
from <dir> (run_all.py --build-libs --libs-out <dir> made them) where their keys match. A test run alone builds the
one it needs itself (inputs()). Where there is no archiver (ar, llvm-ar) or on Windows, there is no archive: inputs()
gives the library's sources, and the test compiles them as it did before. Standard library only.

    python -I -B tests/check_libs.py [--cxx clang++] [--spirv-headers DIR] [--out DIR] [--jobs N] [name ...]
        (builds them, every library with none named; prints `name path` a line)
"""
import argparse
import concurrent.futures
import functools
import hashlib
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VERSION = "1"   # (a change to how libraries are built or keyed: every one from before is a miss)
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
try:
    import check_cache
except ImportError:
    check_cache = None
finally:
    sys.path.pop(0)

# (each library: its sources (globs under the tree), its flags and its include folders. {tree} is the checkout's root,
# {spirv_headers} the SPIR-V headers' include folder (run_all's tool of that name). The checks that link one compile
# their own fixture with their own flags)
FORCED = ["-include", "algorithm", "-include", "cstdio", "-include", "cstdlib", "-include", "cstring", "-include",
          "functional", "-include", "string", "-include", "vector"]
RECOMPILER_SOURCES = ["gpu/vk/eden/shader_recompiler/backend/spirv/**/*.cpp",
                      "gpu/vk/eden/shader_recompiler/frontend/ir/**/*.cpp",
                      "gpu/vk/eden/shader_recompiler/ir_opt/**/*.cpp",
                      "gpu/vk/sirit/src/**/*.cpp"]
RECOMPILER_FLAGS = ["-std=c++20", "-include", "{tree}/gpu/vk/compat/longshot_env.h", "-O1", "-D_CRT_SECURE_NO_WARNINGS",
                    "-DVK_NO_PROTOTYPES", "-DMKWVK_INCLUDES=2"] + FORCED
RECOMPILER_INCLUDES = ["gpu/vk/compat", "gpu/compat", "gpu/vk/eden", "gpu/third_party/suyu", "gpu/vk/sirit/include",
                       "gpu/vk/sirit/src", "{spirv_headers}"]
LIBS = {
    # (the SPIR-V back end with everything it runs: tests/test_depth_sample_types.py's flags, as the renderer's)
    "recompiler": {"sources": RECOMPILER_SOURCES, "flags": RECOMPILER_FLAGS, "includes": RECOMPILER_INCLUDES},
    # (and the Maxwell front end: tests/native_suatom)
    "recompiler_maxwell": {"sources": RECOMPILER_SOURCES + ["gpu/vk/eden/shader_recompiler/frontend/maxwell/**/*.cpp"],
                           "flags": RECOMPILER_FLAGS, "includes": RECOMPILER_INCLUDES},
    # (Eden's IR alone, for the passes' checks on synthetic IR: no SPIR-V)
    "recompiler_ir": {"sources": ["gpu/vk/eden/shader_recompiler/frontend/ir/*.cpp"],
                      "flags": ["-std=c++20", "-include", "{tree}/gpu/vk/compat/longshot_env.h", "-O1",
                                "-D_CRT_SECURE_NO_WARNINGS", "-DMKWVK_INCLUDES=2"] + FORCED,
                      "includes": ["gpu/vk/compat", "gpu/compat", "gpu/vk/eden", "gpu/third_party/suyu"]},
    # (Sirit, the SPIR-V emitter, for the checks whose fixture writes modules with it)
    "sirit": {"sources": ["gpu/vk/sirit/src/**/*.cpp"], "flags": ["-std=c++20", "-O1", "-D_CRT_SECURE_NO_WARNINGS"],
              "includes": ["gpu/vk/sirit/include", "gpu/vk/sirit/src", "{spirv_headers}"]},
}
KEEP_DAYS = 14   # (prune(): a library unused this long goes)


class LibError(Exception):
    """A library that could not be built: the message says which source and what the compiler said"""


def jobs():
    """Compilers to run at once: LONGSHOT_CHECK_JOBS (run_all.py gives each check its share of the CPUs), else every CPU"""
    try:
        return max(1, int(os.environ.get("LONGSHOT_CHECK_JOBS", "")))
    except ValueError:
        return os.cpu_count() or 2


def needs(name):
    """The run_all tools a library needs besides a C++ compiler ("spirv_headers")"""
    lib = LIBS[name]
    return ["spirv_headers"] if any("{spirv_headers}" in x for x in lib["includes"] + lib["flags"]) else []


def folders(name):
    """The tree's folders whose files make a library's key: its sources' and its include folders"""
    lib = LIBS[name]
    out = set()
    for pattern in lib["sources"]:
        parts = pattern.split("/")
        out.add("/".join(p for p in parts[:next(i for i, p in enumerate(parts) if "*" in p)]))
    out |= {i for i in lib["includes"] if not i.startswith("{")}
    out |= {f.replace("{tree}/", "").rsplit("/", 1)[0] for f in lib["flags"] if f.startswith("{tree}/")}
    return sorted(out)


def reads(name):
    """Globs of the files a library is made from, for run_all.py --changed (folders() with /** )"""
    return [f + "/**" for f in folders(name)]


def sources(name, tree=ROOT):
    tree = Path(tree)
    return sorted({p for pattern in LIBS[name]["sources"] for p in tree.glob(pattern) if p.is_file()})


def expand(items, tree, spirv_headers):
    out = []
    for x in items:
        x = x.replace("{tree}", str(tree))
        if "{spirv_headers}" in x:
            if not spirv_headers:
                raise LibError("the SPIR-V headers are needed (--spirv-headers)")
            x = x.replace("{spirv_headers}", str(spirv_headers))
        out.append(x)
    return out


def flags(name, tree=ROOT, spirv_headers=None, extra=()):
    """The compile flags of a library's sources: its flags, then -I each include folder"""
    lib = LIBS[name]
    return list(extra) + expand(lib["flags"], tree, spirv_headers) + ["-I" + i for i in expand(
        [i if i.startswith("{") else "{tree}/" + i for i in lib["includes"]], tree, spirv_headers)]


@functools.lru_cache(maxsize=None)
def compiler_identity(cxx):
    """What names a compiler across PCs and checkouts: its --version and its target (a ccache in front says its
    compiler's)"""
    parts = []
    for arg in ("--version", "-dumpmachine"):
        try:
            r = subprocess.run([cxx, arg], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL,
                               timeout=60)
        except (OSError, subprocess.TimeoutExpired):
            return None
        if r.returncode:
            return None
        parts.append(r.stdout.decode("utf-8", "replace").strip())
    return "\n".join(parts)


def hash_folder(h, folder, label):
    """Every file under folder, by its path in it and its bytes"""
    folder = Path(folder)
    if not folder.is_dir():
        h.update(("missing %s\0" % label).encode())
        return
    for path in sorted(p for p in folder.rglob("*") if p.is_file()):
        h.update(("%s/%s\0" % (label, path.relative_to(folder).as_posix())).encode("utf-8", "surrogateescape"))
        with open(path, "rb") as f:
            h.update(hashlib.sha256(f.read()).digest())


def key(name, cxx, spirv_headers=None, tree=ROOT, extra=()):
    """A library's key: the compiler, its flags and the files it is made from (see the docstring); None when the compiler
    does not answer"""
    identity = compiler_identity(cxx)
    if identity is None:
        return None
    lib = LIBS[name]
    h = hashlib.sha256(("\0".join(["v" + VERSION, name, identity] + list(extra) + lib["flags"] + lib["includes"]
                                   + lib["sources"])).encode("utf-8", "surrogateescape"))
    every = folders(name)
    for f in every:
        if not any(f.startswith(o + "/") for o in every):   # (a folder inside another is hashed with it)
            hash_folder(h, Path(tree) / f, f)
    if "spirv_headers" in needs(name):
        if not spirv_headers:
            raise LibError("%s: the SPIR-V headers are needed" % name)
        # (only their spirv/: the headers may be a system's include folder, /usr/include, with everything else in it)
        hash_folder(h, Path(spirv_headers) / "spirv", "{spirv_headers}/spirv")
    for s in sources(name, tree):   # (which of them are sources: the globs over the tree as it is)
        h.update(("src %s\0" % s.relative_to(tree).as_posix()).encode("utf-8", "surrogateescape"))
    return h.hexdigest()[:32]


def default_folder():
    """Where libraries are kept: libs/ in the compile cache's folder, else work/test-libs in this checkout"""
    base = check_cache.root() if check_cache else None
    return os.path.join(base, "libs") if base else str(ROOT / "work" / "test-libs")


def archive_name(name):
    return "lib%s.a" % name


def find(name, k, folder):
    """The archive of key k in folder, or None"""
    path = os.path.join(folder, k, archive_name(name))
    if os.path.isfile(path):
        try:
            os.utime(os.path.dirname(path))   # (used: prune() keeps it)
        except OSError:
            pass
        return path
    return None


def place(archive, k, folder):
    """An archive found elsewhere (LONGSHOT_TEST_LIBS) copied into folder under its key, as build() leaves one there:
    its path in folder. Whole or not at all (a copy beside it, renamed into place)"""
    dest_dir = os.path.join(folder, k)
    dest = os.path.join(dest_dir, os.path.basename(archive))
    if os.path.abspath(dest) == os.path.abspath(archive) or os.path.isfile(dest):
        return dest
    os.makedirs(dest_dir, exist_ok=True)
    part = dest + ".%d.part" % os.getpid()
    try:
        shutil.copyfile(archive, part)
        os.replace(part, dest)
    except OSError as e:
        raise LibError("%s: not copied into %s: %s" % (os.path.basename(archive), folder, e)) from None
    finally:
        if os.path.exists(part):
            os.remove(part)
    return dest


def archiver(cxx):
    """An ar for the compiler's objects: $AR, else llvm-ar beside the compiler, else PATH's llvm-ar or ar; None without one"""
    if os.environ.get("AR"):
        return shutil.which(os.environ["AR"]) or os.environ["AR"]
    real = shutil.which(cxx)
    for d in {os.path.dirname(real), os.path.dirname(os.path.realpath(real))} if real else ():
        p = shutil.which("llvm-ar", path=d)
        if p:
            return p
    return shutil.which("llvm-ar") or shutil.which("ar")


def available(cxx):
    """Whether libraries can be built here with this compiler: not on Windows (the checks that run there compile their
    sources, with the target flags each gives), and with an archiver"""
    return os.name != "nt" and bool(cxx) and bool(shutil.which(cxx)) and archiver(cxx) is not None


def compile_command(argv):
    """A compile through the compile cache when it is on (tests/check_cache.py), else as it is"""
    base = check_cache.root() if check_cache else None
    if not base:
        return argv
    return [sys.executable, "-I", "-B", check_cache.__file__, "--cache", base,
            "--stats", os.environ.get("LONGSHOT_CHECK_CACHE_STATS", ""), "--"] + argv


def run_bounded(argv, timeout):
    """argv's run, its output in stdout, stopped at timeout seconds (None: none) with every process it started: it runs
    in a session of its own, which is killed whole (the compile cache's wrapper starts the compiler, which a kill of
    the wrapper alone would leave running). A CompletedProcess; returncode 1 and "stopped at the deadline" when
    stopped. POSIX only, as the libraries are (available())"""
    if timeout is not None and timeout <= 0:
        return subprocess.CompletedProcess(argv, 1, b"not run: the deadline had passed\n")
    proc = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                            start_new_session=True)
    try:
        out, _ = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except OSError:
            pass
        proc.communicate()
        return subprocess.CompletedProcess(argv, 1, b"stopped at the deadline\n")
    except BaseException:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except OSError:
            pass
        proc.wait()
        raise
    return subprocess.CompletedProcess(argv, proc.returncode, out)


def build(name, cxx, spirv_headers=None, tree=ROOT, folder=None, jobs_=None, extra=(), deadline=None):
    """The library's archive, built unless one with its key is in folder already: its path. LibError when a source does
    not compile, or the archive is not made, or deadline (a time.monotonic() time: run_all.py's --deadline) passes
    first: no compile starts after it, and a running one is stopped at it"""
    if not available(cxx):
        raise LibError("%s: no libraries here (Windows, or no ar or llvm-ar for %s)" % (name, cxx))
    tree = Path(tree).resolve()
    folder = folder or default_folder()
    k = key(name, cxx, spirv_headers, tree, extra)
    if k is None:
        raise LibError("%s: %s does not answer --version" % (name, cxx))
    made = find(name, k, folder)
    if made:
        return made
    os.makedirs(folder, exist_ok=True)
    part = tempfile.mkdtemp(prefix="%s.%s." % (k[:8], name), dir=folder)
    try:
        f = flags(name, tree, spirv_headers, extra)
        srcs = sources(name, tree)
        if not srcs:
            raise LibError("%s: no sources under %s" % (name, tree))
        objs = [os.path.join(part, s.relative_to(tree).as_posix().replace("/", "_") + ".o") for s in srcs]

        def left():
            return None if deadline is None else deadline - time.monotonic()

        def one(job):
            src, obj = job
            if left() is not None and left() <= 0:
                return src, subprocess.CompletedProcess([], 1, b"not compiled: the deadline had passed\n")
            return src, run_bounded(compile_command([cxx, *f, "-c", str(src), "-o", obj]), left())
        with concurrent.futures.ThreadPoolExecutor(max(1, jobs_ or jobs())) as pool:
            failed = [(s, r) for s, r in pool.map(one, zip(srcs, objs)) if r.returncode]
        if failed and deadline is not None and time.monotonic() >= deadline:
            raise LibError("%s: stopped at the deadline (%d of %d sources not compiled)" % (name, len(failed), len(srcs)))
        if failed:
            src, r = failed[0]
            raise LibError("%s: %s does not compile (%d sources failed):\n%s" % (
                name, src.relative_to(tree).as_posix(), len(failed), r.stdout.decode("utf-8", "replace")))
        archive = os.path.join(part, archive_name(name))
        r = run_bounded([archiver(cxx), "rcs", archive, *objs], left())
        if r.returncode and deadline is not None and time.monotonic() >= deadline:
            raise LibError("%s: stopped at the deadline (the archive not made)" % name)
        if r.returncode or not os.path.isfile(archive):
            raise LibError("%s: %s did not make the archive:\n%s" % (name, archiver(cxx),
                                                                     r.stdout.decode("utf-8", "replace")))
        for o in objs:
            os.remove(o)
        try:
            os.rename(part, os.path.join(folder, k))   # (whole or not at all: one made at the same time stays)
        except OSError:
            pass
        made = find(name, k, folder)
        if not made:
            raise LibError("%s: the archive is not in %s" % (name, folder))
        return made
    finally:
        shutil.rmtree(part, ignore_errors=True)


def inputs(name, cxx, spirv_headers=None, given=None, tree=ROOT, extra=()):
    """What a check links for library name: [the archive] (given, by run_all's {lib:name}, for this checkout's tree; else
    built or found here), or the library's sources where there can be no archive (available()), which the check compiles
    with its own flags as it did before. Stops with SystemExit("FAIL: ...") when the library does not build"""
    tree = Path(tree).resolve()
    if given and tree == ROOT.resolve() and os.path.isfile(given):
        return [str(given)]
    if not available(cxx):
        return [str(s) for s in sources(name, tree)]
    try:
        return [build(name, cxx, spirv_headers, tree, extra=extra)]
    except LibError as e:
        raise SystemExit("FAIL: library %s" % e) from None


def prune(folder=None, days=KEEP_DAYS):
    """Libraries unused for days go, and a build that stopped half way (an hour old). Returns how many are left"""
    folder = folder or default_folder()
    try:
        names = os.listdir(folder)
    except OSError:
        return 0
    left, now = 0, time.time()
    for n in names:
        path = os.path.join(folder, n)
        try:
            if os.path.islink(path) or not os.path.isdir(path):
                continue
            age = now - os.stat(path).st_mtime
        except OSError:
            continue
        if re.fullmatch(r"[0-9a-f]{32}", n):
            if age > days * 86400:
                shutil.rmtree(path, ignore_errors=True)
            else:
                left += 1
        elif re.fullmatch(r"[0-9a-f]{8}\.\w+\.\w+", n) and age > 3600:
            shutil.rmtree(path, ignore_errors=True)
    return left


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("names", nargs="*", help="the libraries (default: all)")
    p.add_argument("--cxx", default=os.environ.get("CXX") or "clang++")
    p.add_argument("--spirv-headers", help="the SPIR-V headers' include folder")
    p.add_argument("--out", help="the folder to keep them in (default: the compile cache's libs/)")
    p.add_argument("--jobs", type=int, default=None)
    a = p.parse_args()
    unknown = sorted(set(a.names) - set(LIBS))
    if unknown:
        p.error("unknown libraries %s (known: %s)" % (", ".join(unknown), ", ".join(sorted(LIBS))))
    status = 0
    for name in a.names or sorted(LIBS):
        try:
            print(name, build(name, a.cxx, a.spirv_headers, folder=a.out, jobs_=a.jobs), flush=True)
        except LibError as e:
            print("FAIL: library %s" % e, file=sys.stderr)
            status = 1
    return status


if __name__ == "__main__":
    sys.exit(main())
