"""Every game-free check, from one command (tests/README.md).

    mise run test                      everything: C/C++ (CMake, Ninja, ctest), Python (unittest), Rust and mods (cargo)
    mise run test -- renderer host     only these parts: a C/C++ area (renderer, host ...), cpp, py, rust
    mise run test -- -R present        only checks whose name matches (a regex for C/C++ and nextest, a substring for
                                       Python and cargo test)
    mise run test -- renderer -L gpu   only C/C++ checks with this ctest label; gpu ones need LS_GPU=1
    mise run test -- --changed         only what changed since --base
    mise run test -- --mutants         the must-fail variants: each must fail
    mise run test -- --coverage        line coverage (build/coverage)
    --strict                           a missing tool, a skip not labelled may_skip, a selection of nothing, or a new
                                       file in the checkout is an error (CI)
    --junit FILE                       ctest's JUnit report
    --container                        the same in a container with CI's tools (scripts/linux/checks.sh)
Standard library only.
"""
import argparse
import concurrent.futures
import importlib.util
import json
import mmap
import os
import re
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TESTS = ROOT / "tests"
JOBS = os.cpu_count() or 4
# a ctest summary's "1 - name (Failed)" lines
CTEST_LISTED = r"^\s*\d+ - (\S+) \(([^)]*)\)"
# (the tools' output, read as the UTF-8 they write: cargo, ctest, Ninja and the compilers, git, jj; Windows' code page,
# cp1252, has no character for some of its bytes, and the reader stopped there, leaving no output at all)
TOOL_TEXT = {"encoding": "utf-8", "errors": "replace"}


SAY_LOCK = threading.Lock()   # (the parts run side by side: one's block of lines at a time)


def say(*a):
    with SAY_LOCK:
        print(*a, flush=True)


def which(*names):
    return next((p for p in map(shutil.which, filter(None, names)) if p), None)


def add_bundled_llvm(env, root=ROOT, windows=os.name == "nt"):
    """On Windows, the checkout's own tools/llvm-mingw/bin on env's PATH when clang++ is not on it already"""
    bin_dir = Path(root) / "tools" / "llvm-mingw" / "bin"
    if windows and not shutil.which("clang++", path=env.get("PATH")) and (bin_dir / "clang++.exe").exists():
        env["PATH"] = str(bin_dir) + os.pathsep + env.get("PATH", "")
    return env


def read_lines(path):
    """A file's non-empty lines split at tabs, [] when it can't be read"""
    try:
        return [line.split("\t") for line in Path(path).read_text().splitlines() if line.strip()]
    except OSError:
        return []


def headers(env, name, probe, deps):
    """A headers folder: $env, else tools.lock's (LONGSHOT_HEADERS or tools/headers), else _deps/<deps> (mise run test-deps)"""
    if os.environ.get(env):
        return os.environ[env]
    for base in (os.environ.get("LONGSHOT_HEADERS"), ROOT / "tools" / "headers"):
        d = Path(base or "") / name
        if base and d.is_dir() and any(d.iterdir()):
            inc = sorted(d.iterdir())[-1] / "include"
            if (inc / probe).exists():
                return str(inc)
    inc = ROOT / "_deps" / deps / "include"
    return str(inc) if (inc / probe).exists() else ""


def tools():
    """The tools and headers CMake is given (a missing one skips the checks that need it)"""
    glslang = (str(ROOT / "toolchain" / "glslang" / "bin" / n) for n in ("glslangValidator", "glslang"))
    return {
        "LS_VULKAN_HEADERS": headers("LONGSHOT_VULKAN_HEADERS", "vulkanheaders", "vulkan/vulkan.h", "vulkan-headers"),
        "LS_SPIRV_HEADERS": headers("LONGSHOT_SPIRV_HEADERS", "spirv-headers", "spirv/unified1/spirv.h", "spirv-headers"),
        "LS_GLSLANG": which(*glslang, "glslangValidator", "glslang") or "",
        "LS_SPIRV_VAL": which("spirv-val") or "",
    }


# ---- C and C++ ----

def gpu_on():
    return os.environ.get("LS_GPU") == "1"


def no_gpu():
    return [] if gpu_on() else ["-LE", "^gpu$"]


def cached(build, var):
    """A CMakeCache.txt entry's value, or None"""
    try:
        m = re.search(r"^%s:\w+=(.*)$" % var, (build / "CMakeCache.txt").read_text(), re.M)
    except OSError:
        return None
    return m.group(1) if m else None


def configure(build, strict, coverage):
    """None, or why the build folder can't be used"""
    cmake, ninja = which("cmake"), which("ninja")
    if not cmake or not ninja:
        return "cmake and ninja (mise install)"
    want = "ON" if strict else "OFF"
    found = tools()
    # (LS_PCH=0: no precompiled headers, every compile one ccache can keep (CI: an older ccache keeps none that uses one)
    found["LS_PCH"] = "OFF" if os.environ.get("LS_PCH", "1").lower() in ("0", "off", "false", "no") else "ON"
    # (Ninja reconfigures by itself when a CMakeLists.txt, tests.cmake or cuts.toml changes; a tool or headers found
    # or gone since reconfigure here, so their checks come back)
    if ((build / "build.ninja").exists() and cached(build, "LS_STRICT") == want and not coverage
            and all((cached(build, k) or "") == v for k, v in found.items())):
        args = None
    else:
        args = [cmake, "-S", str(TESTS), "-B", str(build), "-G", "Ninja", "-DLS_STRICT=" + want]
        args += ["-D%s=%s" % kv for kv in found.items()]
        if coverage:
            args += ["-DLS_COVERAGE=ON"]
        if (os.environ.get("CXX") is None or coverage) and which("clang++"):
            args += ["-DCMAKE_CXX_COMPILER=clang++", "-DCMAKE_C_COMPILER=clang"]
        if which("ccache"):
            args += ["-DCMAKE_CXX_COMPILER_LAUNCHER=ccache", "-DCMAKE_C_COMPILER_LAUNCHER=ccache"]
    for cmd in ([args] if args else []) + [[ninja, "-C", str(build), "build.ninja"]]:
        if subprocess.run(cmd, stdout=subprocess.DEVNULL).returncode:
            return "cmake's configure failed (above)"
    return None


def selection(a, areas):
    """ctest's selection: the areas, every -L (ctest ANDs them), -R; gpu checks are left out by the callers"""
    f = ["-L", "^(%s)$" % "|".join(areas)] if areas else []
    for label in a.L:
        f += ["-L", "^%s$" % label]
    return f + (["-R", a.R] if a.R else [])


def manifest(build):
    """tests.tsv (tests/CMakeLists.txt): {check: (its Ninja target, its executable)}, known before anything is built
    (ctest's listing leaves out the command of a check not built yet)"""
    return {r[0]: (r[1], Path(r[2])) for r in read_lines(build / "tests.tsv") if len(r) >= 3}


def listed(build, filters):
    """The checks ctest would run: {name: (executable, labels)}"""
    r = subprocess.run([which("ctest"), "--test-dir", str(build), "--show-only=json-v1"] + filters,
                       capture_output=True, **TOOL_TEXT)
    try:
        tests = json.loads(r.stdout)["tests"]
    except (ValueError, KeyError):
        return {}
    man = manifest(build)
    out = {}
    for t in tests:
        props = {p["name"]: p["value"] for p in t.get("properties", [])}
        out[t["name"]] = (man.get(t["name"], (None, None))[1], set(props.get("LABELS", [])))
    return out


def last_failed(build):
    """The checks failing in this build folder: failed.txt, which every run updates for the checks it ran"""
    try:
        return set((build / "failed.txt").read_text().split())
    except OSError:
        return set()


def remember_failures(build, out):
    """failed.txt: a check that failed in this run is added, one that passed or skipped is removed; the checks the run
    left out keep their state (ctest's own LastTestsFailed.log holds only the last run's)"""
    passed = set(re.findall(r"Test\s+#\d+: (\S+) \.+\s+Passed", out))
    after = re.split(r"(?m)^The following tests (?:FAILED|did not run):", out, maxsplit=1)
    done = re.findall(CTEST_LISTED, after[1] if len(after) > 1 else "", re.M)
    failed = {n for n, why in done if why != "Skipped"}
    skipped = {n for n, why in done if why == "Skipped"}
    try:
        (build / "failed.txt").write_text("".join(n + "\n" for n in sorted((last_failed(build) - passed - skipped) | failed)))
    except OSError:
        pass


def executables(build):
    return {p: p.stat().st_mtime_ns for p in (build / "bin").rglob("*") if p.is_file()}


def run_cpp(a, areas, results, jobs):
    """Build and run the C/C++ checks but those labelled alone; returns what runs those, after every other part"""
    build = ROOT / "build" / "tests-coverage" if a.coverage else Path(a.build)
    t = time.time()

    def result(status, detail):
        results.append(("C/C++", status, time.time() - t, detail))
    why = configure(build, a.strict, a.coverage)
    if why:
        return result("skip" if why.startswith("cmake and") and not a.strict else "FAIL", why)
    if a.mutants:
        return run_mutants(a, build, areas, results, t)
    sel = selection(a, areas)
    chosen = listed(build, sel + no_gpu())
    if not chosen:   # (nothing is built: an empty selection would build every check)
        # (an area that selects nothing fails under --strict, a -L always; a -R that matches no C/C++ check is fine
        # as long as another part ran one: main() judges that)
        return result("FAIL" if a.L or (a.strict and areas) else "none",
                      "no check selected" + ("" if gpu_on() else " (gpu checks run only with LS_GPU=1)"))
    before, failed_before = executables(build), last_failed(build)
    if a.L or a.R:   # (only the chosen checks' executables: `-L gpu` builds no other renderer check)
        man = manifest(build)
        unknown = sorted(n for n in chosen if n not in man)
        if unknown:
            return result("FAIL", "not in tests.tsv (reconfigure): " + ", ".join(unknown[:5]))
        targets = sorted({man[n][0] for n in chosen})
    else:
        targets = ["check-" + x for x in areas] or ["all"]
    r = subprocess.run([which("ninja"), "-C", str(build), "-k", "0"] + (["-j", str(a.jobs)] if a.jobs else []) + targets,
                       stdout=subprocess.PIPE, **TOOL_TEXT)
    if r.returncode:
        if re.search(r"CMake Error|FAILED: build\.ninja", r.stdout):
            say(r.stdout[-20000:])
            return result("FAIL", "cmake's configure failed (above): nothing was rebuilt")
        (build / "ninja.log.txt").write_text(r.stdout, encoding="utf-8")   # (as it was read: TOOL_TEXT)
        say("\n".join(b for b in re.split(r"(?m)^(?=\[\d+/\d+\] )", r.stdout) if "FAILED:" in b)[-60000:])
        results.append(("C/C++ build", "FAIL", time.time() - t, "%d targets failed to build (all of it: %s)"
                        % (len(re.findall(r"^FAILED: ", r.stdout, re.M)), build / "ninja.log.txt")))
    if a.changed:   # (the checks Ninja relinked, those labelled reads, and those the last run failed)
        after = executables(build)
        names = sorted(n for n, (exe, labels) in chosen.items()
                       if (exe in after and before.get(exe) != after[exe]) or "reads" in labels or n in failed_before)
        if not names:
            return result("ok", "nothing changed")
        sel = ["-R", "^(%s)$" % "|".join(map(re.escape, names))]
        chosen = {n: chosen[n] for n in names}
    env = dict(os.environ)
    profiles = build / "profiles"
    if a.coverage:
        shutil.rmtree(profiles, ignore_errors=True)
        env["LLVM_PROFILE_FILE"] = str(profiles / "%p-%m.profraw")
    junit = str(Path(a.junit).resolve()) if a.junit else None
    runs = []

    def ctest(filters, junit):
        cmd = [which("ctest"), "--test-dir", str(build), "--output-on-failure", "--timeout", "600", "--no-tests=ignore"]
        r = subprocess.run(cmd + sel + filters + (["--output-junit", junit] if junit else []),
                           stdout=subprocess.PIPE, env=env, **TOOL_TEXT)
        remember_failures(build, r.stdout)
        say("\n".join(l for l in r.stdout.splitlines() if not re.match(r"\s*\d+/\d+ Test\s+#\d+: .* Passed", l)))
        runs.append(r)
    # (two phases: every check but the alone ones now, beside Python and Rust; the alone ones (a wall-clock bound, a
    # CPU-time reading) one at a time once the other parts are done)
    ctest(["-LE", "^(gpu|alone)$" if not gpu_on() else "^alone$", "-j", str(a.jobs or jobs)], junit)

    def finish():
        alone = [n for n, (_, labels) in chosen.items() if "alone" in labels]
        if alone:
            say("---- the checks labelled alone, one at a time ----")
            ctest(["-L", "^alone$"] + no_gpu() + ["-j", "1"], junit and re.sub(r"(\.xml)?$", "-alone.xml", junit, count=1))
        if a.coverage:
            cpp_coverage(build, profiles, results)
        counts = [m for r in runs for m in [re.search(r"(\d+)% tests passed(?:, (\d+) tests failed)? out of (\d+)", r.stdout)] if m]
        ran = sum(int(m.group(3)) for m in counts)
        failed = sum(int(m.group(2) or 0) for m in counts)
        skipped = sorted({n for r in runs for n, why in re.findall(CTEST_LISTED, r.stdout, re.M) if why == "Skipped"})
        # (a check skips by printing a line that starts SKIP:; under --strict only one labelled may_skip may)
        bad_skips = [n for n in skipped if a.strict and "may_skip" not in chosen.get(n, (None, set()))[1]]
        for n in skipped:
            say("SKIPPED: %s%s" % (n, "  (not labelled may_skip: a failure under --strict)" if n in bad_skips else ""))
        detail = "%d failed of %d, %d skipped" % (failed, ran, len(skipped)) if counts else "ctest: no tests"
        if alone:
            detail += " (%d alone, after the rest)" % len(alone)
        if bad_skips:
            detail += " (%d not allowed to)" % len(bad_skips)
        fail = any(r.returncode for r in runs) or bad_skips or (not ran and (a.L or (a.strict and (areas or a.R))))
        result("FAIL" if fail else "ok", detail)
    return finish


COVERAGE_IGNORE = r"(^|/)(tests|third_party|_deps|build|gen)/|^/usr/"


def instrumented(exe):
    """Whether an executable holds clang's coverage mapping (its __llvm_covmap section)"""
    try:
        with open(exe, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
            return m.find(b"__llvm_covmap") >= 0
    except (OSError, ValueError):
        return False


def cpp_coverage(build, profiles, results):
    """Merge the runs' profiles; a summary per source file of the checkout and an HTML report in build/coverage/cpp"""
    def result(status, detail):
        results.append(("coverage", status, 0, detail))
    profdata, cov = which("llvm-profdata"), which("llvm-cov")
    if not profdata or not cov:
        return result("skip", "llvm-profdata and llvm-cov")
    raws = sorted(str(p) for p in profiles.glob("*.profraw"))
    # (only the executables with coverage: a check linked with -Wl,--wrap is built without it, tests/CMakeLists.txt)
    exes = [str(p) for p in (build / "bin").rglob("*") if p.is_file() and os.access(p, os.X_OK) and instrumented(p)]
    if not raws or not exes:
        return result("FAIL", "no profiles or no executables: nothing ran")
    merged = build / "coverage.profdata"
    out = ROOT / "build" / "coverage" / "cpp"
    html = out.with_name("cpp.new")
    for d in (out, html):   # (never a stale report: a failure below leaves none)
        shutil.rmtree(d, ignore_errors=True)
    common = ["-instr-profile", str(merged), "-ignore-filename-regex", COVERAGE_IGNORE, exes[0]]
    common += [x for e in exes[1:] for x in ("-object", e)]
    steps = [("llvm-profdata merge", [profdata, "merge", "-sparse", "-o", str(merged)] + raws),
             ("llvm-cov show", [cov, "show", "-format=html", "-output-dir", str(html)] + common),
             ("llvm-cov report", [cov, "report", "-summary-only"] + common)]
    for step, cmd in steps:
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, **TOOL_TEXT)
        if r.returncode:
            shutil.rmtree(html, ignore_errors=True)
            say("---- %s ----\n%s" % (step, r.stderr[-8000:]))
            return result("FAIL", "%s failed (exit %d, above)" % (step, r.returncode))
    html.rename(out)
    (out / "summary.txt").write_text(r.stdout, encoding="utf-8")
    total = next((l for l in r.stdout.splitlines() if l.startswith("TOTAL")), "").split()
    if len(total) <= 9:
        return result("FAIL", "llvm-cov's report has no TOTAL line (%s)" % (out / "summary.txt"))
    result("ok", "lines %s, functions %s (%s)" % (total[9], total[6], out / "index.html"))


# (a build_fails mutant's compiler message when its row names none: a static_assert's failure, clang's or gcc's)
STATIC_ASSERT = r"static assertion failed|static_assert"


def build_errors(log):
    """Ninja's output: {target: the text of its failed steps} (an object's path names its target's CMakeFiles/<t>.dir)"""
    out = {}
    for b in re.split(r"(?m)^(?=\[\d+/\d+\] )", log):
        m = re.search(r"^FAILED: .*?CMakeFiles/([^/\s]+)\.dir/", b, re.M)
        if m:
            out[m.group(1)] = out.get(m.group(1), "") + b
    return out


def tsv_output(field):
    """A mutants.tsv output field as the regex it carries: cuts.py _cmake_output writes the hex of its UTF-8; None for
    none ("-", or "" in a row from before the column), never a pattern: a regex "-" is written as 2d"""
    return bytes.fromhex(field).decode("utf-8") if field not in ("", "-") else None


def run_verdict(returncode, out, want):
    """None when a mutant's run caught it, else why not. A mutant without output (want None) is caught by any
    nonzero status, a crash included, as before. A mutant opts in to a strict catch by naming its output (cuts.toml
    `output`, a regex): then only a normal exit with a nonzero status and that output in its stdout and stderr catch it,
    and a crash never does, as it proves no check failed: on POSIX a negative status (killed by a signal), on Windows an
    NTSTATUS exception code (0xC0000000 and up but 0xFFFFFFFF, an exit(-1); and 0x80000003, a breakpoint)"""
    if returncode == 0:
        return "PASSES"
    if want is None:
        return None
    if returncode < 0:
        return "crashed (signal %d)" % -returncode
    if os.name == "nt" and (0xC0000000 <= returncode < 0xFFFFFFFF or returncode == 0x80000003):
        return "crashed (0x%08X)" % returncode
    if not re.search(want, out):
        return "failed without its output (%s)" % want
    return None


def run_mutants(a, build, areas, results, t):
    """Each mutant must fail its check's run (run_verdict); one that does not build is an error unless it says
    build_fails"""
    # mutants.tsv: target, check, executable, what it breaks, ARGS and ENV ("|"-joined), build_fails, build_error,
    # times_out, output (a row without the later columns takes them as none)
    rows = [r + [""] * (10 - len(r)) for r in read_lines(build / "mutants.tsv") if len(r) >= 4]
    if not gpu_on():   # (a gpu check's mutants need a device too)
        gpu = set(listed(build, ["-L", "^gpu$"]))
        rows = [r for r in rows if r[1] not in gpu]
    if areas:
        rows = [r for r in rows if r[1].split("/")[0] in areas]
    if a.L:   # (only the checks with every label asked for)
        labelled = set(listed(build, [x for label in a.L for x in ("-L", "^%s$" % label)]))
        rows = [r for r in rows if r[1] in labelled]
    if a.R:
        rows = [r for r in rows if re.search(a.R, r[1])]
    checks = sorted({r[1] for r in rows})
    ninja = [which("ninja"), "-C", str(build), "-k", "0"]
    broken, skipped = set(), set()
    # (a mutant counts as caught only beside a check that builds and passes: the check is built and run first)
    if checks:
        subprocess.run(ninja + sorted({"check-" + c.split("/")[0] for c in checks}), stdout=subprocess.DEVNULL)
        r = subprocess.run([which("ctest"), "--test-dir", str(build), "-R", "|".join("^%s$" % re.escape(c) for c in checks),
                            "-j", str(a.jobs or JOBS)], capture_output=True, **TOOL_TEXT)
        for name, why in re.findall(CTEST_LISTED, r.stdout, re.M):
            (skipped if why == "Skipped" else broken).add(name)
    for r in rows:   # (never judge a stale executable)
        Path(r[2]).unlink(missing_ok=True)
    errors = {}
    if rows:
        r = subprocess.run(ninja + (["-j", str(a.jobs)] if a.jobs else []) + [r[0] for r in rows], stdout=subprocess.PIPE,
                           **TOOL_TEXT)
        (build / "mutants.ninja.log").write_text(r.stdout, encoding="utf-8")   # (why one did not build)
        errors = build_errors(r.stdout)

    def judge(row):
        """None when the mutant is caught, else what is wrong"""
        target, check, exe, what, args, envs, build_fails, build_error, times_out, output = row[:10]
        output = tsv_output(output)
        if check in broken:
            return "its check itself does not build or pass"
        if check in skipped:   # (its check can't run on this machine: nothing to judge)
            return "skipped here"
        if not Path(exe).exists():
            if build_fails != "1":
                return "DOES NOT BUILD (fix it, or mark it build_fails)"
            # (it must fail for its reason, never a cut that failed to generate or an unrelated error)
            want = STATIC_ASSERT if build_error in ("", "-") else build_error
            # (on the compiler's error lines only: a note echoes source lines, the wanted text among them)
            said = "\n".join(l for l in errors.get(target, "").splitlines() if re.search(r"\berror: ", l))
            if re.search(want, said):
                return None
            return "DOES NOT BUILD, but not with %r (the compiler's messages: %s)" % (want, build / "mutants.ninja.log")
        if build_fails == "1":
            return "builds, though it is marked build_fails"
        # (what ctest gives every check, ls_paths.h: tests/CMakeLists.txt's ls_paths_env)
        env = {**os.environ, "LS_REPO": str(ROOT), "LS_BUILD": str(build),
               "LS_SPIRV_VAL": cached(build, "LS_SPIRV_VAL") or "", "LS_GLSLANG": cached(build, "LS_GLSLANG") or ""}
        env.update(kv.split("=", 1) for kv in envs.split("|") if "=" in kv)
        try:
            r = subprocess.run([exe] + [x for x in args.split("|") if x], cwd=ROOT, capture_output=True, timeout=300, env=env)
            return run_verdict(r.returncode, (r.stdout + r.stderr).decode("utf-8", "replace"), output)
        except subprocess.TimeoutExpired:   # (a hang is no catch unless the mutant says it may: times_out, ~name)
            return None if times_out == "1" else "TIMES OUT (300 s; times_out = true if that is its catch)"
    with concurrent.futures.ThreadPoolExecutor(a.jobs or JOBS) as pool:
        judged = list(zip(rows, pool.map(judge, rows)))
    # (a cut's mutant is built into every check that includes the cut: caught when one of them fails on it, as a check
    # of one setting may rightly pass on code another setting's check catches, or fail it another way; __m<N> targets
    # are MUTANTS blocks)
    caught_cut = {row[3] for row, problem in judged if problem is None and not re.search(r"__m\d+$", row[0])}
    here = [row for row, problem in judged if problem == "skipped here"]
    run_misses = ("PASSES", "crashed", "failed without its output")
    problems = [(row, problem) for row, problem in judged
                if problem and problem != "skipped here" and not (problem.startswith(run_misses) and row[3] in caught_cut)]
    for row in here:
        say("MUTANT SKIPPED HERE: %s: %s (its check skips on this machine)" % (row[1], row[3]))
    for row, problem in problems:
        say("MUTANT NOT CAUGHT: %s: %s (%s)" % (row[1], row[3], problem))
    unbuilt = sum(1 for _, p in problems if p.startswith("DOES NOT BUILD"))
    if unbuilt:
        say("(the compiler's messages: %s)" % (build / "mutants.ninja.log"))
    results.append(("mutants", "FAIL" if problems else "ok", time.time() - t, "%d of %d caught, %d do not build, %d skipped here"
                    % (len(rows) - len(problems) - len(here), len(rows), unbuilt, len(here))))


# ---- what changed ----

def changed_files(base):
    """The files changed since base's fork point with this checkout, and new ones (git; jj in a jj workspace without
    git); a renamed file counts by both its paths. None when they can't be found (then everything runs)"""
    jj, git = which("jj"), which("git")
    if jj and (ROOT / ".jj").exists() and not (ROOT / ".git").exists():
        if "/" in base and "@" not in base:   # (git's remote/branch is jj's branch@remote)
            remote, branch = base.split("/", 1)
            base = "%s@%s" % (branch, remote)
        r = subprocess.run([jj, "diff", "--summary", "--from", "fork_point(%s | @)" % base], cwd=ROOT,
                           capture_output=True, **TOOL_TEXT)
        return jj_paths(r.stdout) if r.returncode == 0 else None
    if not git:
        return None
    mb = subprocess.run([git, "merge-base", "HEAD", base], cwd=ROOT, capture_output=True, **TOOL_TEXT).stdout.strip()
    diff = subprocess.run([git, "diff", "--name-only", "--no-renames", mb or base], cwd=ROOT, capture_output=True,
                          **TOOL_TEXT)
    new = untracked()
    return None if diff.returncode or new is None else set(diff.stdout.split()) | new


def jj_paths(summary):
    """jj diff --summary's paths: both of a rename's or a copy's ("R a/{b => c}/d": a/b/d and a/c/d)"""
    out = set()
    for line in summary.splitlines():
        path = line[2:].strip()
        m = re.fullmatch(r"(.*)\{(.*) => (.*)\}(.*)", path) if line[:1] in "RC" else None
        if m:
            pre, old, new, post = m.groups()
            out |= {re.sub("/+", "/", pre + old + post), re.sub("/+", "/", pre + new + post)}
        elif path:
            out.add(path)
    return out


def untracked():
    """The checkout's untracked files git doesn't ignore, None without git"""
    git = which("git")
    if not git or not (ROOT / ".git").exists():
        return None
    r = subprocess.run([git, "ls-files", "--others", "--exclude-standard", "-z"], cwd=ROOT, capture_output=True,
                       **TOOL_TEXT)
    return set(filter(None, r.stdout.split("\0"))) if r.returncode == 0 else None


# ---- Python: the tools' tests (tests/py, unittest) ----

# (unittest's command line, the checkout first on the path: argv[1] is the checkout, the rest unittest's arguments)
PY_BOOTSTRAP = ("import sys, unittest; sys.path.insert(0, sys.argv[1]); "
                "unittest.main(module=None, argv=['python -m unittest'] + sys.argv[2:])")


def run_py(a, results, jobs):
    t = time.time()
    if a.changed and changed_files(a.base) == set():   # (any change runs it all: seconds, and it reads every kind of file)
        return results.append(("Python", "ok", 0, "nothing changed"))
    # (the slowest modules first, by the last run's times, so the longest one is not started last)
    times_file = Path(a.build) / "py-times.json"
    try:
        last = json.loads(times_file.read_text())
    except (OSError, ValueError):
        last = {}
    files = sorted(sorted((TESTS / "py").glob("test_*.py")), key=lambda f: -last.get(f.stem, 1e9))

    def one(f):
        # (isolated, -I: no PYTHONPATH, user site or current folder decides what the checks import)
        args = [sys.executable, "-I", "-B", "-c", PY_BOOTSTRAP, str(ROOT), "-q", "tests.py." + f.stem]
        if a.R and a.R not in f.stem:   # (-R names a module, else unittest -k: a substring of a test's id)
            args += ["-k", a.R]
        s = time.time()
        # (LS_BUILD: the build folder, where a check may keep what it made)
        # (as text in the system's code page, which the module writes in under python -I; a byte it can't map, replaced)
        r = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, errors="replace",
                           env={**os.environ, "LS_BUILD": a.build})
        return f.stem, r.returncode, r.stdout + r.stderr, time.time() - s
    bad, ran, now = [], 0, {}
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for name, code, out, secs in pool.map(one, files):
            if a.R and code == 5:   # (unittest's "no tests ran": -k selected none of this module's)
                continue
            ran += 1
            last[name] = now[name] = round(secs, 2)
            if code:
                bad.append(name)
                say("---- %s ----\n%s" % (name, out[-8000:]))
    if not a.R:
        try:
            times_file.parent.mkdir(parents=True, exist_ok=True)
            times_file.write_text(json.dumps(last, indent=0, sort_keys=True))
        except OSError:
            pass
    if not ran:
        return results.append(("Python", "none", time.time() - t, "no test selected"))
    took = time.time() - t
    if took > 30:   # (where a slow run went: the modules that took longest)
        say("Python's slowest: " + ", ".join("%s %.0f s" % kv for kv in sorted(now.items(), key=lambda kv: -kv[1])[:6]))
    results.append(("Python", "FAIL" if bad else "ok", took,
                    "%d of %d modules failed" % (len(bad), ran) if bad else "%d modules" % ran))


# ---- Rust and the mods' tests (cargo; modtool runs every mod's test/) ----

def run_rust(a, results):
    """As mise.toml's rust task: modtool in a cargo invocation of its own (one invocation would unify its features into
    the game's crates), and the doc tests"""
    t = time.time()

    def result(name, status, detail):
        results.append((name, status, time.time() - t, detail))
    cargo = which("cargo")
    if not cargo:
        return result("Rust", "FAIL" if a.strict else "skip", "cargo (mise install)")
    r = subprocess.run([cargo, "metadata", "--format-version", "1", "--locked"], cwd=ROOT, capture_output=True,
                       **TOOL_TEXT)
    if r.returncode:   # (a dependency edited without its lock, a manifest that does not parse: cargo says which)
        say("---- cargo metadata ----\n" + (r.stderr or r.stdout)[-8000:])
        return result("Rust", "FAIL", "cargo metadata --locked failed (above)")
    meta = json.loads(r.stdout)
    crates = changed_crates(meta, changed_files(a.base)) if a.changed else None
    if crates == []:
        return result("Rust", "ok", "nothing changed")
    # (name@version: a workspace crate may share its name with a registry crate in the lock)
    ws = set(meta["workspace_members"])
    members = [p for p in meta["packages"] if p["id"] in ws]
    spec = {p["name"]: "%s@%s" % (p["name"], p["version"]) for p in members}
    rest = sorted(c for c in (spec if crates is None else crates) if c != "modtool")
    if crates is None:
        groups = [["--workspace", "--exclude", "modtool"], ["-p", "modtool"]]
    else:
        groups = ([[x for c in rest for x in ("-p", spec[c])]] if rest else []) + ([["-p", "modtool"]] if "modtool" in crates else [])
    if a.coverage:
        if not which("cargo-llvm-cov"):
            return result("Rust cov", "skip", "cargo-llvm-cov (mise install)")
        out = ROOT / "build" / "coverage" / "rust"
        shutil.rmtree(out, ignore_errors=True)   # (never a stale report)
        subprocess.run([cargo, "llvm-cov", "clean", "--workspace"], cwd=ROOT)
        codes = [subprocess.run([cargo, "llvm-cov", "--no-report", "--locked"] + g, cwd=ROOT).returncode for g in groups]
        codes.append(subprocess.run([cargo, "llvm-cov", "report", "--html", "--output-dir", str(out)], cwd=ROOT).returncode)
        return result("Rust cov", "FAIL" if any(codes) else "ok", str(out / "html" / "index.html"))
    nextest = which("cargo-nextest")
    # (nextest's profile fast, .config/nextest.toml: a debug build's, the timed tests beside the rest)
    run = [cargo, *(["nextest", "run", "--profile", "fast"] if nextest else ["test"]), "--locked", "--no-fail-fast"]
    # (a filter that matches none of a group's tests is no failure: --no-tests=warn; the count says whether any ran)
    filt = (["--no-tests=warn", "-E", "test(/%s/)" % a.R] if nextest else ["--", a.R]) if a.R else []
    cmds = [run + g + filt for g in groups]
    # (crash's redaction timing check, a wall-clock bound: the other cargo runs' processes beside it would load the
    # machine, so it is left out of the workspace's run and runs in the suite's alone phase, once every part has ended:
    # timed_alone below. nextest's -E filters add up, so one expression)
    alone = []
    if nextest and "crash" in rest:
        timing = "package(crash) & test(=redact::tests::a_hundred_thousand_lines_a_second_are_cheap)"
        mine = "test(/%s/)" % a.R if a.R else "all()"
        cmds[0] = run + groups[0] + ["--no-tests=warn", "-E", "(%s) & not (%s)" % (mine, timing)]
        alone = [run + ["-p", spec["crash"], "--no-tests=warn", "-E", "(%s) & (%s)" % (mine, timing)]]
    # (nextest runs no doc tests; only the crates that may hold one: rustdoc on every crate took longer than the tests)
    docs = [x for p in members if p["name"] in rest and has_doc_tests_in(p) for x in ("-p", spec[p["name"]])]
    if docs:
        cmds.append([cargo, "test", "--doc", "--locked", "--no-fail-fast"] + docs + (["--", a.R] if a.R else []))
    bad, ran = [], 0
    # (side by side: the workspace's tests, modtool's and the doc tests each leave cores idle at their ends, and a warm
    # build takes cargo's lock for moments only)
    with concurrent.futures.ThreadPoolExecutor(len(cmds) or 1) as pool:
        for c, (code, n) in zip(cmds, pool.map(lambda c: cargo_run(c, together=len(cmds) > 1), cmds)):
            ran += n
            if code:
                bad.append(" ".join(c[1:]))
    # (longshot-game's build script uses `content` with default-features = false: the formats alone, no host-sys. A
    # module always built may not name one behind `runtime` (layers, merge, restbl, texts): #3762 did, and every build
    # from source stopped in that build script (#3769). The tests above build it with `runtime`; this builds it without.)
    if not a.R and (crates is None or "content" in crates):
        c = [cargo, "check", "-p", spec["content"], "--no-default-features", "--lib", "--locked"]
        say("---- " + " ".join(c[1:]) + " ----")
        if subprocess.run(c, cwd=ROOT).returncode:
            bad.append(" ".join(c[1:]))
        cmds.append(c)
    if bad:
        result("Rust", "FAIL", "failed: " + "; ".join(bad))
    elif not ran:   # (-R matched no test)
        result("Rust", "none", "no test selected")
    else:
        result("Rust", "ok", "%d tests in %d cargo runs" % (ran, len(cmds)))

    def timed_alone():   # (main's alone phase: nothing else runs now)
        t1, bad1, n1 = time.time(), [], 0
        for c in alone:
            code, n = cargo_run(c)
            n1 += n
            if code:
                bad1.append(" ".join(c[1:]))
        # (none when -R left it out: a strict run that selects no test still fails)
        status = "FAIL" if bad1 else "ok" if n1 else "none"
        results.append(("Rust alone", status, time.time() - t1,
                        "failed: " + "; ".join(bad1) if bad1 else "%d test, the crash timing check" % n1 if n1
                        else "no test selected"))
    return timed_alone if alone else None


def cargo_run(cmd, together=False):
    """Run a cargo test or nextest command: (exit status, the tests it ran). Its output is shown as it comes, or, run
    together with others (together), whole once it ends, so two runs' lines don't mix"""
    p = subprocess.Popen(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **TOOL_TEXT)
    ran, kept = 0, []
    for line in p.stdout:
        if together:
            kept.append(line)
        else:
            sys.stdout.write(line)
        m = re.search(r"Summary \[.*?\]\s+(\d+) tests? run", line)   # (nextest's)
        if m:
            ran += int(m.group(1))
        m = re.search(r"test result: \w+\. (\d+) passed; (\d+) failed", line)   # (cargo test's, per binary)
        if m:
            ran += int(m.group(1)) + int(m.group(2))
    code = p.wait()
    if together:
        with SAY_LOCK:
            sys.stdout.write("---- %s ----\n%s" % (" ".join(cmd[1:]), "".join(kept)))
    sys.stdout.flush()
    return code, ran


RUST_FENCE_WORDS = {"rust", "ignore", "should_panic", "no_run", "compile_fail", "test_harness", "standalone_crate",
                    "allow_fail"}


def has_doc_tests(text):
    """Whether a Rust file may hold a doc test: a Rust code block in a /// or //! comment (a fence with no language,
    or Rust's own words alone), or a doc this does not read line by line (#[doc = ...], /** */, /*! */), taken as one"""
    if re.search(r"#!?\[\s*doc\s*=|/\*\*[^*/]|/\*!", text):
        return True
    fence = None
    for line in text.splitlines():
        m = re.match(r"\s*//[/!](.*)$", line)
        f = m and re.match(r"\s*(`{3,}|~{3,})(.*)$", m.group(1))
        if not f:
            continue
        if fence is None:
            fence = f.group(1)
            words = [w for w in re.split(r"[\s,]+", f.group(2).strip().strip("{}").strip()) if w]
            if all(w in RUST_FENCE_WORDS or w.startswith(("edition", "ignore-", ".")) for w in words):
                return True
        elif f.group(1)[0] == fence[0] and len(f.group(1)) >= len(fence) and not f.group(2).strip():
            fence = None
    return False


def has_doc_tests_in(package):
    """Whether a crate's library sources may hold a doc test (`cargo test --doc` runs rustdoc on every crate it is given)"""
    dirs = {Path(t["src_path"]).parent for t in package["targets"] if {"lib", "rlib", "proc-macro"} & set(t["kind"])}
    return any(has_doc_tests(f.read_text(errors="replace")) for d in dirs for f in d.rglob("*.rs"))


def changed_crates(meta, changed):
    """The crates CI's rust job would test for these files (scripts/ci_rust_affected.py), modtool when a file of
    game/mods/ changed, repo-checks whenever anything changed (its rules read the whole checkout); None for every
    crate (no list of changed files, or a change that reaches the whole workspace)"""
    if changed is None:
        return None
    if not changed:
        return []
    spec = importlib.util.spec_from_file_location("ci_rust_affected", ROOT / "scripts" / "ci_rust_affected.py")
    ci = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = ci   # (its dataclasses look the module up)
    spec.loader.exec_module(ci)
    whole, members, _ = ci.affected(ci.Workspace(meta, ROOT), sorted(changed))
    if whole:
        return None
    if any(f.startswith("game/mods/") for f in changed):   # (modtool runs the mods' tests)
        members.add("modtool")
    return sorted(members | {"repo-checks"})


def main():
    # (what the tools said is shown as it is: a character the console's or a pipe's code page can't hold is written as
    # an escape, never an error that ends the part printing it)
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="backslashreplace")
    if "--container" in sys.argv[1:]:
        args = [x for x in sys.argv[1:] if x != "--container"]
        return subprocess.run([str(ROOT / "scripts" / "linux" / "checks.sh")] + args).returncode
    try:   # (no core files: a check that crashes on purpose (a fault guard, a death case) left them in the checkout
        import resource   # where the kernel's core_pattern names a plain file, and --strict counts them as leftovers)
        resource.setrlimit(resource.RLIMIT_CORE, (0, resource.getrlimit(resource.RLIMIT_CORE)[1]))
    except (ImportError, ValueError, OSError):
        pass
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("parts", nargs="*", help="C/C++ areas (tests/CMakeLists.txt LS_AREAS), cpp, py, rust")
    p.add_argument("-R", help="only checks whose name matches: a regex for C/C++ and nextest, a substring for Python")
    p.add_argument("-L", action="append", default=[], metavar="LABEL",
                   help="only C/C++ checks with this ctest label (again for more: all of them); only the C/C++ part "
                        "runs unless parts are named")
    p.add_argument("--changed", action="store_true", help="only what changed since --base (tests/README.md)")
    p.add_argument("--base", default="origin/main", help="--changed's base for Python and Rust (default origin/main)")
    p.add_argument("--mutants", action="store_true", help="the must-fail variants: each must fail")
    p.add_argument("--coverage", action="store_true", help="line coverage, into build/coverage")
    p.add_argument("--strict", action="store_true", help="a missing tool, a disallowed skip or an empty selection fails")
    p.add_argument("--junit", metavar="FILE", help="ctest's JUnit report")
    p.add_argument("--jobs", "-j", type=int)
    p.add_argument("--build", default=str(ROOT / "build" / "tests"))
    a = p.parse_args()
    # (ccache hashes paths under the checkout relative to the build folder: a cache made in a checkout at one path hits
    # in another, CI's runners. Every compile below is a child of this process)
    os.environ["CCACHE_BASEDIR"] = str(ROOT)
    add_bundled_llvm(os.environ)
    a.build = str(Path(a.build).resolve())   # (absolute, as tests.tsv's executables: --changed compares the two)
    areas = re.findall(r"^\s+(\w+)=\S+$", (TESTS / "CMakeLists.txt").read_text(), re.M)   # (its LS_AREAS)
    unknown = [x for x in a.parts if x not in areas + ["cpp", "py", "rust"]]
    if unknown:
        p.error("no part %s (parts: %s, cpp, py, rust)" % (", ".join(unknown), ", ".join(areas)))
    wanted = set(a.parts) or ({"cpp"} if a.L else {"cpp", "py", "rust"})   # (-L: labels are C/C++'s alone)
    cpp_areas = [x for x in a.parts if x in areas]
    cpp = "cpp" in wanted or bool(cpp_areas)
    results, t = [], time.time()
    before = untracked()
    if a.mutants:
        run_cpp(a, cpp_areas, results, JOBS)
    else:
        # (the parts run at once, each given its share of the CPUs: Python's modules mostly wait, so ctest keeps most)
        parts = []
        if cpp:
            parts.append(lambda: run_cpp(a, cpp_areas, results, max(2, JOBS - 2) if "py" in wanted else JOBS))
        if "py" in wanted:
            parts.append(lambda: run_py(a, results, a.jobs or (max(4, JOBS // 3) if cpp else JOBS)))
        if "rust" in wanted:
            parts.append(lambda: run_rust(a, results))
        with concurrent.futures.ThreadPoolExecutor(len(parts) or 1) as pool:
            later = [f.result() for f in [pool.submit(part) for part in parts]]
        for finish in filter(callable, later):   # (the alone checks: nothing else runs now)
            finish()
        order = ["C/C++ build", "C/C++", "coverage", "Python", "Rust", "Rust alone", "Rust cov"]
        results.sort(key=lambda r: order.index(r[0]) if r[0] in order else len(order))
    left = sorted(untracked() - before) if before is not None else []
    if left:   # (a check wrote into the checkout: it must use TempDir or the build folder)
        results.append(("leftovers", "FAIL" if a.strict else "warn", 0, "new files in the checkout: " + ", ".join(left[:10])))
    if a.strict and results and all(s == "none" for _, s, _, _ in results):
        results.append(("selection", "FAIL", 0, "no part selected any check"))
    say("\n%-12s %-5s %8s" % ("part", "", "seconds"))
    for name, status, secs, detail in results:
        say("%-12s %-5s %8.1f  %s" % (name, status, secs, detail))
    say("%-12s %-5s %8.1f" % ("total", "", time.time() - t))
    return 1 if any(s == "FAIL" for _, s, _, _ in results) else 0


if __name__ == "__main__":
    sys.exit(main())
