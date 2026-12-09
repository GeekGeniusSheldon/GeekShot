"""A check's C++ fixture built and linked with a library (tests/check_libs.py): what one compiler call with every source
builds, made one object a source, as many at once as the check may run (LONGSHOT_CHECK_JOBS, which tests/run_all.py
gives each check; else every CPU), then linked. Each object is one a compiler cache can keep. Standard library only.

    sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
    import check_libs, fixture_build
    lib = check_libs.inputs("recompiler", args.cxx, args.headers, given=args.lib)   # [archive], or its sources
    fixture_build.build_fixture(args.cxx, flags, [ROOT / "tests/x_ir.cpp"], exe, libs=lib)

A library given as its sources (no archive here) is compiled with the fixture's flags, as the checks did before.
"""
import concurrent.futures
import subprocess
from pathlib import Path

from check_libs import jobs   # noqa: F401  (the checks' own compiler count, LONGSHOT_CHECK_JOBS)

SOURCES = (".c", ".cc", ".cpp", ".cxx")


def compile_objects(cxx, flags, sources, folder, jobs_=None):
    """Each source compiled with flags into folder, jobs_ at once: the objects' paths. Raises CalledProcessError (the
    compiler's own output already printed) when one does not compile"""
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    objs = [folder / ("%03d-%s.o" % (i, Path(s).stem)) for i, s in enumerate(sources)]
    with concurrent.futures.ThreadPoolExecutor(max(1, jobs_ or jobs())) as pool:
        list(pool.map(lambda job: subprocess.run([cxx, *flags, "-c", str(job[0]), "-o", str(job[1])], check=True),
                      zip(sources, objs)))
    return objs


def build_fixture(cxx, flags, sources, exe, libs=(), jobs_=None, link_flags=()):
    """sources (the fixture's own) compiled with flags, and linked with libs (check_libs.inputs(): archives, or a
    library's sources, compiled here with the same flags) into exe. Raises CalledProcessError when a compile or the link
    fails"""
    exe = Path(exe)
    archives = [str(x) for x in libs if Path(x).suffix.lower() not in SOURCES]
    compiled = [*sources, *(x for x in libs if Path(x).suffix.lower() in SOURCES)]
    objs = compile_objects(cxx, flags, compiled, exe.parent / "obj", jobs_)
    subprocess.run([cxx, *link_flags, *map(str, objs), *archives, "-o", str(exe)], check=True)
    return exe
