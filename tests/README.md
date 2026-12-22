# Tests

Every check is game-free and runs from one command:

```sh
mise run test                    # everything: C/C++, Python, Rust, the mods
mise run test -- renderer host   # some parts: a C/C++ area (renderer, recompiler, host, game, builder), cpp, py, rust
mise run test -- -R present      # checks whose name matches (below)
mise run test -- renderer -L gpu # C/C++ checks with a ctest label (gpu ones only with LS_GPU=1): only their executables
                                 # are built, and with no part named only the C/C++ part runs
mise run test -- --changed       # only what your change reaches
mise run test -- --mutants       # the must-fail variants: each must fail (with areas: only theirs)
mise run test -- --coverage      # which lines the checks run: build/coverage/cpp/index.html, build/coverage/rust/html/index.html
```

`-R` is a regex for C/C++ (ctest's `-R`) and for Rust under nextest (`test(/regex/)`); for Python it is a substring:
a module whose name holds it runs whole, the others with `unittest -k` (a substring of a test's id); the doc tests (and
Rust without nextest) take it as cargo's substring filter. A part where `-R` matches nothing says `none` and is no
failure (Rust too: its count of tests run says so).

Coverage is clang's source coverage for C/C++, in a build folder of its own (`build/tests-coverage`). A cut counts
against the real source's lines, so coverage of `vk_draw.cpp` is the part of it that checks compile and run. A check
linked with `-Wl,--wrap` (`gpu_clock_device`, `fs_save_commit`) runs but is built without coverage: the profile runtime
writes through the calls it wraps. Rust's comes from `cargo llvm-cov` (`build/coverage/rust/html/index.html`). CI keeps the C/C++ report from each push to `main` (the `tests-extra` job).

`tests/test.py` is a thin driver: CMake and Ninja build the C/C++ checks, ctest runs them, `unittest` runs the Python
ones, and cargo runs Rust and the mods' TypeScript tests (through `modtool`) as `mise run rust` does: modtool in a cargo
invocation of its own, then the doc tests of the crates whose sources hold a Rust code block in a doc comment (rustdoc on
every crate took longer than their doc tests). The system mods whose tests time their own CPU (modtool's `COST_TIMED`)
run those tests alone (`.config/nextest.toml`) and their other tests in shards beside the rest. The three parts run at the same time (ctest leaves two CPUs to Python's modules, which mostly wait); the checks labelled `alone` run after them, one at a time, with nothing else running. It ends with a summary table and the list of skipped checks. With `--strict`
(CI) a missing tool, a skipped check not labelled `may_skip`, an area that selects no check, and a run in which no part
selects any check are errors; a `-L` that selects nothing always is.

`--changed` runs, for C/C++, the checks whose executables Ninja relinked, every check labelled `reads` (it reads the
checkout's files as it runs, so no relink shows its change) and the checks failing in that build folder (`failed.txt`:
each run adds the checks that failed and drops those that passed, so a failure stays listed until it passes); for
Python, every module whenever any file changed (it takes seconds); for Rust, the crates CI's `rust` job would test
([scripts/ci_rust_affected.py](../scripts/ci_rust_affected.py): the crates the change is in, the crates whose code names
a changed file that is not Rust, as `api`'s tests read the mods' `mod.toml`, every crate that depends on one of them, and
every crate for `Cargo.lock`, the toolchain or a file in no crate's folder), with `modtool` when a file of `game/mods/`
changed and `repo-checks` always. A crate is named `name@version`, as a registry crate may share its name. A renamed file counts by both its paths. When the changed
files can't be found (no git or jj), everything runs. Run it through the PC's job queue as a `--mode build` job
([developing](../docs/dev/developing.md)).

## Where checks live

A check lives next to the code it checks:

| What | Where | Language |
|---|---|---|
| The renderer | `gpu/vk/tests/<topic>/` | C++ (doctest) |
| The shader recompiler | `gpu/vk/tests/recompiler/` | C++ (doctest) |
| The host | `host/tests/<topic>/` | C/C++ (doctest) |
| The game's and builder's C/C++ | `game/tests/`, `builder/tests/` | C/C++ (doctest) |
| Rust crates | the crate (`#[test]`) | Rust |
| A mod | `game/mods/<mod>/test/` | TypeScript (`longshot mod test`) |
| The Python tools (`scripts/`) | `tests/py/` | Python (`unittest`) |
| Repo-wide rules (doc anchors, switches, third party ...) | `tests/repo` (repo-checks) | Rust |

`tests/` itself only holds what all of them share: `CMakeLists.txt` (the one build graph), `support/` (doctest, shared
stubs, models and data: the SPIR-V cases the renderer and the game side share, the prompts' C oracles), `tools/cuts.py`
and `test.py`; and `py/` (the Python checks), `repo/` (repo-checks) and `pr_description/` (the PR-description checker's
samples).

## A C/C++ check

A check is one `.cpp` (or `.c` + `.cpp`) file built into its own executable, declared in its folder's `tests.cmake`:

```cmake
ls_test(present_pace SOURCES present_pace.cpp)
ls_test(rt_bvh SOURCES rt_bvh.cpp CUTS rt_bvh_build LIBS ls_recompiler NEEDS spirv_val MUTANTS "no refit")
```

```cpp
#include "check.h"
#include "gpu/vk/present_pace.h"   // (paths from the checkout's root)

TEST_CASE("a late frame waits less") {
    CHECK(present_pace::own_thread_wait(10, 0, 0, 16) == 6);
    SUBCASE("on Windows") { ... }
}
```

`ls_test` options: `CUTS`, `MUTANTS`, `LIBS` (`ls_recompiler`, `ls_recompiler_ir`, `ls_recompiler_maxwell`, `ls_sirit`),
`DEFINES`, `FLAGS`, `INCLUDES`, `NEEDS` (`vulkan_headers`, `spirv_headers`, `glslang`, `spirv_val`, `linux`, `windows`,
`unix`), `ARGS`, `ENV`, `LABELS`, `TIMEOUT`, `WARN` (`-Wall -Wextra -Werror`), `OPTIMIZE` and `NO_DOCTEST` (the check's
own `main()`, judged by its exit status). Checks and the libraries they link build at `-O0`, which halves a cold build's
compile; `OPTIMIZE` builds one at `-O1`, for a check whose run is much slower unoptimised (a second or more) or that
needs optimisation to link (a dead branch calling another system's API). A check's own `FLAGS -O..` wins over both.
`LS_PCH=0` builds without precompiled headers (a check that must build without them; ccache keeps either kind). On clang the precompiled headers' functions are compiled once into an object the checks link (`-fpch-codegen`), and
checks link with lld when it is there. doctest itself is compiled once too: `ls_doctest_main` for doctest checks,
`ls_doctest_impl` for a `NO_DOCTEST` check that runs it from its own main (`self_run.h`); the recompiler libraries
have precompiled headers of their own (the eden and fmt headers nearly all their files parse). The labels: `alone` runs it by itself, only for a check whose wall-clock bound or CPU-time reading a loaded CPU would break (keep it rare: every other check runs beside it; a check that races threads asserts orderings or generous bounds and runs with the rest); `gpu`
needs a Vulkan device (`LS_GPU=1`); `may_skip` lets it skip under `--strict`, only for a check that depends on the
machine (a CPU count, a tool's version), with the reason in a comment beside it. `reads` is given by `ls_test` itself to
a check that names a checkout file as it runs: its sources, or the headers of its folder and `support/` they include, use
`source_text.h`, `src_rules.h`, `read_repo_file`, `repo_path` (a shader handed to glslang, a folder walked) or `LS_REPO`,
or its `ARGS` name a file of the checkout (found when CMake configures).

A check that can't run here prints a line starting `SKIP:` and exits at once: ctest shows it as skipped. ctest
judges a `SKIP:` line ahead of the exit status, so it hides every failure of that run: a check that goes on after
leaving one part out (an older tool) prints `NOTE:` instead, and its exit status still reports the rest. A `gpu` check
skips only without `LS_GPU=1`; with it, a missing loader or device prints `UNAVAILABLE:` and fails. `check.h` also
gives `read_repo_file`, `TempDir` (write files there, never in the checkout: under `--strict` a check that leaves a new file in the checkout fails the run), `run_command`, `spirv_valid` and `ScopedEnv`.

Include the code you test. When a function is stuck inside a large source file (`vk_draw.cpp`, `hos_main.c`), the right
fix is to move it into a small header the source and the check both include. Until then, cut it.

## Cuts

A cut is a piece of a source file that a check compiles. It is declared in the `cuts.toml` beside the check:

```toml
[present_image]
source = "gpu/vk/vk_replay.cpp"
block = "static void present_image("            # from here to the } that closes the first { after it
# between = ["start text", "end text"]          # or from start up to end; or parts = [{block = ...}, {between = ...}]
strip = ["tracy"]                               # optional: tracy, static, glsl_cpp, glsl_floats, glsl_rgb
replace = [["vkQueueSubmit(", "fake_submit("]]  # optional: each old text must be in the cut exactly once

[[present_image.mutant]]                        # a must-fail variant: the check must fail on it
name = "the acquire's fence is not waited for"
replace = [["wait_fence(f);", ""]]
# build_fails = true                            # (one meant not to compile; say why in a comment)
```

The check includes it with `#include "cut/present_image.inc"`, and Ninja regenerates it when the source changes. If a
marker is missing or appears twice, the build fails and names the source and the marker. A `between`'s end with a word in
it must also be the only one after its start, so a new one ahead of it can't shorten the cut unseen; a part that means
the first one says `end_first = true` (an end of punctuation and spaces alone, `"\n"` or `";"`, is always the first). Every cut is debt: moving the
function into a header deletes its entry.

## Mutants

A mutant is a broken version of the code that a check must catch. Declare one as a cut's `[[<cut>.mutant]]`, or as
`MUTANTS "what it breaks"` in `ls_test` with a `#if LS_MUTANT == 1` block in the check. `mise run test -- --mutants`
deletes each mutant's executable, builds it and runs it with its check's `ARGS` and `ENV`: it fails if one still passes,
if one does not build, or if one's run times out (300 s), unless the mutant says a hang is its catch: `times_out = true`
in its `[[<cut>.mutant]]`, or a `~` before its name in `MUTANTS`. Any nonzero status catches a mutant,
a crash included. A mutant meant to fail one check in particular opts in to a strict catch by naming the output that
proves it: `output = "<regex>"` in its `[[<cut>.mutant]]`, which its run's stdout and stderr must match (the check prints
it where that check fails; one that matches the empty string proves nothing and is refused). Such a mutant is caught only by a normal exit with a nonzero status and that output: a crash
(a signal, a Windows exception code) proves no check failed and is no catch, nor is a failure without the output. A mutant meant not to compile (a type or a signature
the check pins) says so: `build_fails = true` in its `[[<cut>.mutant]]` with `build_error`, the compiler message it must
fail with (a regex), or a `!` before its name in `MUTANTS`, which must fail with a `static_assert`'s failure; so a cut that fails to generate or an unrelated error is no catch. They are left out of the default run; CI runs them on each push to `main` (the `tests-extra` job).

## A Python check

Python tests only the Python tools in `scripts/` (and the lifter's semantics against Unicorn, `test_lifter_semantics.py`:
about 5 s warm, 10 s with its modules to compile; it lifts and compiles in chunks at once, keeps the objects in the
build folder by their `.ll`'s hash, and runs its cases in a worker process a CPU; and the C/C++ checks' build rules,
`test_pch_ccache.py`: one CMake configure, nothing built, 15 to 30 s). Each module gets `LS_BUILD`, the
build folder, for what it keeps between runs. A check is a `tests/py/test_<tool>.py` of standard `unittest` cases,
run in parallel one module at a time, isolated (`python3 -I`, the checkout put on the path by test.py, so no `PYTHONPATH`
or user site changes what they import):

```sh
python3 -m unittest tests.py.test_job_queue
```

The macOS host checks are not `unittest` modules and `test.py` doesn't run them: each is a script that compiles its C
and assembly fixtures with the system clang and runs them, printing PASS (or SKIP off macOS, or on a macOS too old for
it) and exiting nonzero on a failure. Run them from the checkout's root (`--help` has the rest). On Apple silicon,
`--arch arm64 --arch x86_64` checks both slices, and the x86_64 one needs Rosetta; an Intel Mac can't run the arm64
fixtures, so run them there with `--arch x86_64` only:

```sh
python3 -I -B tests/test_arm64_host.py           # the arm64 host's CPU paths
python3 -I -B tests/test_darwin_host.py          # the Darwin host layer (it runs test_arm64_host.py's checks too)
python3 -I -B tests/test_darwin_fault_context.py # the fault bridge
python3 -I -B tests/test_darwin_waits.py         # the synchronization waits (macOS 14.4 or newer)
```

## Fixing a bug

Write the failing check first: a doctest case, a cut mutant or a Rust `#[test]`, in the folder of the code that broke.
Then fix the code (the [fix-with-test skill](../.claude/skills/fix-with-test/SKILL.md)).
