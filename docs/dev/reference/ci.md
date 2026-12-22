# CI

CI is Forgejo Actions (`.forgejo/workflows/`): it runs the checks; [MagicBeanAdmin/Release](https://git.magicbean.dev/MagicBeanAdmin/Release) publishes the releases and
deploys the website. No check needs the game: every one is game-free.

**Run CI's checks yourself:** `mise run ci` runs what CI checks on every change: the pinned test tools (`test-deps`),
every game-free check (`tests/test.py --strict`) and the website's build and checks (`scripts/website_check.sh`).
`mise run test` runs the checks alone, and takes `tests/test.py`'s arguments ([tests/README.md](../../../tests/README.md));
`mise run lint` runs pre-commit and actionlint as the `lint` job does. `mise run test -- --container` runs the checks
in the CI image itself ([below](#the-ci-images)).

## Forgejo Actions

Nothing that publishes a file or a package is made here: [MagicBeanAdmin/Release](https://git.magicbean.dev/MagicBeanAdmin/Release), on runners registered to
that repository alone, builds, signs and publishes the releases ([`longshot.yml`](https://git.magicbean.dev/MagicBeanAdmin/Release/src/branch/main/.forgejo/workflows/longshot.yml),
[releases](releases.md#the-release-workflow)), pushes [the CI images](#the-ci-images) ([`longshot-ci-image.yml`](https://git.magicbean.dev/MagicBeanAdmin/Release/src/branch/main/.forgejo/workflows/longshot-ci-image.yml)) uploads the build
tools ([`longshot-tools.yml`](https://git.magicbean.dev/MagicBeanAdmin/Release/src/branch/main/.forgejo/workflows/longshot-tools.yml), [bumping a tool](releases.md#bumping-a-tool)) and deploys the website
([`longshot-website.yml`](https://git.magicbean.dev/MagicBeanAdmin/Release/src/branch/main/.forgejo/workflows/longshot-website.yml), [its previews](#the-websites-preview)).

| Workflow | When | What it does |
|---|---|---|
| `ci.yml` | Pull request (opened, pushed, reopened, edited), push to `main`, by hand | The checks, in [three tiers](#the-tiers): `Fast` on every push, `Full` once the pull request is ready, the rest on `main` |
| `pr-description.yml` | Pull request (opened, edited, pushed) | The title (a Conventional Commit) and the description against the template (`scripts/check_pr_description.py`), with main's script: no code of the pull request's runs |
| `third-party.yml` | Nightly, by hand | The third-party parts compared with their upstream archives (`check_third_party.py --upstream`); the per-change check is `ci.yml`'s `third-party` |
| `tools-check.yml` | By hand (any branch) | Check tools: the build tools named made twice from their pins (`builder/tools/make.sh --check`) on a check runner, nothing uploaded ([bumping a tool](releases.md#bumping-a-tool)) |
| `vulkan-dlss.yml` | By hand | The Windows Vulkan back end built with NVIDIA's DLSS SDK, NVIDIA Streamline's MIT headers (DLSS Frame Generation, `third_party/streamline`) and AMD FSR 4 |
| `vulkan-fixtures.yml` | By hand | The authored Vulkan fixtures on Mesa's software driver |

### The tiers

The runners are few, so `ci.yml` spends them where they count: a quick answer on every push, the whole set once a pull
request is ready, the most expensive checks only on `main`.

| Tier | When | Jobs |
|---|---|---|
| **Fast** | every pull request event, work in progress too; `main` | `plan`, `lint`, `third-party`, `website`, `quick` |
| **Full** | a pull request that is not WIP; `main` | `build`, `rust` (two parts), `windows-compile`, `tests-cpp` and `tests-py` at once, `renderer` after `build`. A pull request's `rust` runs what it touches ([below](#what-a-pull-request-runs)), `main`'s everything |
| **Main** | a push to `main`; a run by hand with **tier** `main` | Full, and in the same jobs: the renderer for Windows and with AMD FSR 4 on both, the builder end to end; the Rust tests again in release (`rust-release`); every check's must-fail variants and the C/C++ coverage report (`tests-extra`); every cache write |

A run by hand (*Actions > CI > Run workflow*, any branch) takes a **tier**: `fast`, `full` or `main`. `main` is how a
branch tries what only `main` runs; it writes no cache.

### The jobs

| Job | Tier | What it does |
|---|---|---|
| `plan` | every run | What the rest needs ([scripts/ci_changes.py](../../../scripts/ci_changes.py), the base's on a pull request; never the pull request's own): the tier, what [passes through](#an-edit-runs-nothing-twice), whether the compiling jobs, the renderer and its FSR 4 compile are needed ([below](#what-a-pull-request-runs)), whether caches are written; the [CI images](#the-ci-images); mise.toml's Rust |
| `lint` | Fast | pre-commit on the changed files, ShellCheck on `scripts/`, actionlint |
| `third-party` | Fast | `scripts/check_third_party.py` and the guide screenshots' source review |
| `website` | Fast | the website's checks (`scripts/website_check.sh`), its `dist/` kept for the [preview](#the-websites-preview) |
| `quick` | Fast | rustfmt; `cargo clippy --workspace --all-targets -- -D warnings` (modtool in an invocation of its own, as `mise run rust`): cargo check and more, so the workspace is checked once a push and Full has no clippy. On a pull request, only what its files can affect ([scripts/ci_rust_affected.py](../../../scripts/ci_rust_affected.py) `--no-deps`, before any cache is restored): no clippy at all when no package is affected (docs, the website, the Python tools, the C/C++ checks), modtool's invocation only when modtool is; when the workspace's runs it is the whole invocation (`--workspace --exclude modtool`), never `-p`, so it checks against `main`'s cached build (modtool's is `-p modtool`). When the tier is Fast alone (a WIP pull request, or a manual run with tier `fast`), the Python tools' tests but the lifter semantics check (each module in a process of its own), started in the background before clippy and shown after it, with the shared build cache and the `rust` job's cargo cache when no clippy runs, since they build Rust too; the other tiers leave them to `tests-py`, which runs every module. `cargo-clippy` is saved on `main` when clippy passed, whatever rustfmt said |
| `build` | Full, when `renderer` runs (or `main`) | what the later jobs would each build, [built once](#the-build-artifact): the generated shaders, `longshot-builder` (dev; release too on `main`), crash's `record_child`. Only `renderer` and `main`'s `tests-extra` take the artifact, so a pull request that runs no `renderer` builds none |
| `rust` | Full, when code changes | two jobs at once (a matrix, `Rust 1/2` and `Rust 2/2`), each from the same caches. Part 1: the generated files compared (`schema-gen --check`, `ffi-gen --check`), `cargo nextest run` (with clang, lld and llvm-mc) and `cargo test --doc`: on a ready pull request the packages its files affect ([scripts/ci_rust_affected.py](../../../scripts/ci_rust_affected.py)), on `main` all; on `main`, the synthetic game end to end from the same build (`LONGSHOT_E2E=1`: the image's clang, which targets AArch64, and lld, or it fails); the cloth's kernels at older CPU levels; `main`'s cargo caches saved (modtool's tests built for them too), so two saves never race. Part 2: modtool's tests (`cargo nextest run -p modtool`), when modtool is affected (on a pull request it asks first, from `cargo metadata --no-deps`, and skips its caches and setup when modtool isn't): its own build, so each part compiles only its own tests' crates. Logs: `rust-<part>-logs-<commit>` |
| `rust-release` | Main, when code changes | the tests and doc tests again in cargo's release build (`cargo nextest run --release`, `cargo test --release --doc`): what only an optimized build shows, the system mods' script CPU ceilings among it. A job of its own, 90 minutes: with `rust`'s it did not fit in one job's time |
| `windows-compile` | Full, when code changes | every unit of `host/`, `game/` and `gpu/` a player's Windows build compiles, with its flags, `-fsyntax-only` with llvm-mingw (`check_host_compile.py --dirs host,game,gpu`) |
| `renderer` | Full, when the renderer changes | the renderer built alone (`longshot-builder dev compile --only renderer`, the build job's builder, tools.lock's compilers) for Linux, and again with AMD FSR 4 when the change touches it; on `main`, for Linux and Windows, each without and with AMD FSR 4, one after another |
| `tests-cpp` | Full | not after `build`: [the checks' programs](#the-checks-programs) it runs built first (`record_child`), from its own checkout; then `tests/test.py cpp --strict` ([tests/README.md](../../../tests/README.md)): every C/C++ check (CMake, Ninja through ccache, ctest, its JUnit report); then `repo-checks` (the repo-wide rules), whatever the pull request changed, docs alone too. Logs: `tests-cpp-logs-<commit>` |
| `tests-py` | Full | beside `tests-cpp`: the programs its checks run built first (`longshot-builder`, build-core's examples, the ReShade preprocessor); then `tests/test.py py --strict`: the Python tools' tests, the lifter semantics check among them (its compiled modules cached as `lifter-semantics-<clang>-<the lifter's sources>`, written by a push to `main`, older entries restored). Logs: `tests-py-logs-<commit>` |
| `tests-extra` | Main | after `build`, beside `tests-cpp` and `tests-py`: every check's must-fail variants (`tests/test.py --mutants --strict`) and the C/C++ coverage report (`--coverage`, the artifact `coverage-<commit>`, 14 days); reads `tests-cpp`' compiler cache, writes none |
| `Fast`, `Full` | every run | the summaries, `main`'s [required checks](#required-checks) |

### Gating: WIP, Fast and Full

A pull request whose title starts with `WIP:` or `[WIP]` (in any case, after any leading spaces: the prefixes of
`check_pr_description.py`'s `is_draft` and `strip_wip`, which `forge.py` and `pr-description.yml` use too) runs Fast
alone; `Full` shows as skipped, which Forgejo counts as passed. That is fine: Forgejo itself refuses to merge a WIP pull
request (its merge check, `ErrIsWorkInProgress`), so a skipped `Full` never lets one in. Taking `WIP:` off
(`forge.py pr ready`) is an `edited` event: it runs Full on the same commit. A new push runs Fast, and Full when the
pull request is ready.

`Fast` and `Full` are jobs of their own that run whatever happened (`if: always()`). Each fails when a job of its tier
failed or was cancelled, or the plan failed; `Full` also fails when a job the plan wanted was skipped. A job the plan
didn't want (`rust` for a change of docs alone, `renderer` for a change that touches no renderer file) is skipped and
fine.

### An edit runs nothing twice

`ci.yml` runs on `edited`: a title, a description or the base changed. Forgejo's event says which only for the base
(`changes.ref`); a title's or a description's edit carries no `changes`, so taking `WIP:` off looks like any other edit.
So a pull request's run leaves a **pass marker** when it has passed, and an edit's run looks for it:

- **Saved:** when a pull request's run (not WIP, not itself a pass-through, not superseded) ran Fast and Full in full
  and both succeeded: every Fast job a success, and every Full job the plan wanted a success (one it didn't want, such
  as `rust` for a change of docs alone, skipped). A run is superseded when its `plan` finds the pull request's head or
  base (`GET /repos/{repo}/pulls/{n}`, read before anything passes through, again after the file list, and once more
  just before a pass-through, after the statuses and their runs) no longer the event's any time, or can't read them:
  it passes nothing through (an edit queued while `main` moved on is checked against the live base, not the old one),
  it still runs its checks, every one (its file list may be newer than its head, so nothing is skipped by it: `code`,
  `renderer` and `fsr4` all run), and a newer run comes, so it saves nothing. The `Full` summary then saves a tiny
  cache, `full-passed-<pull request>-<head commit>-<base commit>`, the base as the event names it
  (`pull_request.base.sha`). It holds one line, the run's number, that nothing reads.
- **Looked for:** an `edited` run's `plan` restores that exact key (`actions/cache/restore`, no `restore-keys`, and only
  its `cache-hit`, which is set for the exact key alone, counts) and hands the answer to `ci_changes.py`
  (`--passed-marker true|false`).
- **Checked against the head's statuses:** a marker says which pull request and base passed, not that no later run on
  the same head and base failed since. So on a hit `ci_changes.py` reads the head commit's statuses
  (`GET /repos/{repo}/commits/{sha}/statuses`, every page) and takes those of `CI / Fast (pull_request)` and
  `CI / Full (pull_request)`, leaving out the pending and running ones, the cancelled ones and this run's own. A
  status is the commit's, and another pull request (or this one on another base) may share the head, so each status's
  run is looked up by the number in its link (`GET /repos/{repo}/actions/runs?run_number=<n>`) and kept only when it is
  a run of `ci.yml` (`workflow_id`) on a `pull_request` event whose payload (`event_payload`) names this pull request,
  this head and this event's base. The newest kept of each must be a success that ran (not "Has been skipped"):
  another pull request's newer pass doesn't count, nor does its newer failure block. A status whose run can't be found
  or read is unknown, and the tier runs. The marker gives the pull request and the base, the statuses how recent the
  pass is.
- **Passed through** when both hold: the Fast and Full jobs are skipped and the summaries succeed with "passed in an
  earlier run of this pull request, on this commit and this base". A WIP title still runs no Full.
- **Anything else runs the tier for real:** no marker (that head and base never passed in full, the run failed, was
  cancelled or was WIP, or the marker is on another runner: [each runner keeps its own cache](#caches)); a newer
  finished Fast or Full of this pull request on the head and base that failed or was skipped; statuses or their runs
  the API doesn't give within the plan's 150 s, or none of this pull request's found; and a base change (`changes.ref`), whatever passed. A new base commit is a new key too, so a pull request whose base moved on
  since it passed runs again on an edit.
- When the base's `scripts/ci_changes.py` has none of this yet (`--head-sha`), `plan` decides in the step itself,
  conservatively: the tier from the title as above, every job, nothing passed through, no marker saved. The pull request's own script
  never runs there: that step has the job's token.

A status alone wouldn't do: a commit's statuses are the commit's, not the pull request's, so a pass there may be
another pull request's at the same head, or one on another base. The marker is the pull request's own (see
[Caches](#caches) for why no other run can write it), and each status is matched to its run's event, so a
pass-through needs both.

**Concurrency:** one group per pull request (or ref, per event), every event of it: an edit and a push share it, and
only a `pull_request` event that isn't an edit cancels (`tests/py/test_ci_changes.py` holds `ci.yml` to this, and an edit's
plan to reading no more of its `changes` than the base). A push cancels whatever runs for
the pull request, its head superseded. An edit cancels nothing: it queues behind the running run (Forgejo keeps one
pending run per group), and plans once that run has ended, so a description edited right after `forge.py pr ready`
waits for that Full, which saves its marker, and then passes it through. Runs of `main` are never cancelled, they queue.

### Required checks

`main` requires the summaries `Fast` and `Full` (*Settings > Branches*, `main`'s protection, *Enable status check*;
admins may override). Forgejo names a job's status `<workflow> / <job> (<event>)`: a pull request's runs post
`CI / Fast (pull_request)` and `CI / Full (pull_request)` (an edit's run posts the same contexts, so its pass-through
succeeds rather than being skipped), a push to `main` `... (push)`, a run by hand `... (workflow_dispatch)`. The
protection's *Status check patterns* are glob patterns matched against those contexts; enter exactly these two:

```
CI / Fast (*)
CI / Full (*)
```

They match every event's context of the two jobs and nothing else (not another workflow's, not a job whose name only
starts with `Fast`); a run by hand's status on a pull request's head commit matches too, so a failed one there can
hold the merge. A pattern without a wildcard, such as `CI / Full`, matches no context and leaves the pull request
waiting for a check that never comes. Tooling's `forge.py pr merge` refuses a pull request whose checks failed or are
pending. A WIP pull request's `Full` is skipped, which Forgejo counts as passed, but Forgejo refuses to merge a WIP pull
request.

### The build artifact

The `build` job builds what the later jobs would each build, and keeps it as the artifact `build-<commit>` for a day
(one tar file, so the programs keep their modes: [scripts/ci_build_artifact.sh](../../../scripts/ci_build_artifact.sh)):

| In the artifact | The later jobs find it at |
|---|---|
| `longshot-builder`, cargo's dev build | `LONGSHOT_BUILDER` (`renderer`, `tests-extra`) |
| `longshot-builder`, the release build: on `main` | `LONGSHOT_BUILDER_RELEASE`, set only when it is there |
| crash's `record_child` example | `LONGSHOT_RECORD_CHILD` (`host/tests/crash`) |
| `gen/shaders/`, the outputs its `STAMP` names, `toolchain/` (tools.lock's glslang and shaderc) | where `scripts/ci_shaders.sh` made them; glslang on `PATH` |

The checks read those variables before they fall back to cargo, so a local run is unchanged. `renderer` and
`tests-extra` take it; `tests-cpp` and `tests-py` do not wait for it ([below](#the-checks-programs)).

### The checks' programs

The `tests-cpp` and `tests-py` jobs start with the plan, beside `build`, not after it: each restores the `cargo-dev`
cache, generates the shaders as `rust` does (`scripts/ci_shaders.sh`) and builds the programs its own checks run in one
step before them (`ci_test_programs.sh cpp`: `record_child`; `ci_test_programs.sh py`: the rest), from its own checkout ([scripts/ci_test_programs.sh](../../../scripts/ci_test_programs.sh)), so nothing it runs is
another commit's, and the Python modules running at once wait on no cargo lock:

| Built | The checks find it at |
|---|---|
| `longshot-builder`, cargo's dev build | `LONGSHOT_BUILDER` (the lifter semantics check) |
| crash's `record_child` example | `LONGSHOT_RECORD_CHILD` (`host/tests/crash`) |
| build-core's `files_serve_linux` (dev) and `files_client_linux` (dev and the `game` profile) | `LONGSHOT_BUILD_CORE_EXAMPLES`, the target folder (`test_builder_integration`) |
| build-compile's `reshade_preprocessor`, release, in `target/checks` (apart from the release builder's `target/release`) | `LONGSHOT_RESHADE_PREPROCESSOR` (`scripts/reshade/check_fx.py`, `test_reshade_fx`) |

Unset, each check builds its program with cargo as before. `rust` runs the same script on `main` before it saves
`cargo-dev`, so a pull request's `tests-cpp` and `tests-py` compile only what it changed.

### Runners

Every job runs on Linux; there is no Windows runner. Windows files are cross-compiled with llvm-mingw's Linux build and
started under Wine. The labels the workflows ask for, all on the image `docker://ghcr.io/catthehacker/ubuntu:act-24.04`:

| Label | For |
|---|---|
| `ci` | every check, short ones too (`plan`, `lint`, `third-party`, the summaries, the title and description). No secrets: a runner anyone in the team lends can carry these |

Register a runner with `forgejo-runner register --instance https://git.magicbean.dev --token <token> --labels ...` from
MagicBeanDev's *Settings > Actions > Runners*, and run `forgejo-runner daemon`. **A runner lent by someone else gets
`ci` only.** The label is ours, not the runner's OS: any x86-64 Linux with Docker can carry it, mapped to the image above
(`ci:docker://ghcr.io/catthehacker/ubuntu:act-24.04`). Until 2026-12-09 it was `ubuntu-latest` and `ubuntu-24.04`; the
short jobs had a `quick` label and a runner of their own on the server until 2026-11-30. A Full run has up to seven
jobs at once (`build`, `rust`'s two parts, `windows-compile`, `tests-cpp` and `tests-py`, then `renderer`); a runner's `capacity` (its config) says how many of them it takes at a time.

### Caches

Each runner keeps its own cache (forgejo-runner's, on its disk): `ci.yml`'s jobs read it on every run and write it only
on a push to `main` (the plan's `save`; a run by hand writes nothing). forgejo-runner 13 keeps a pull request's writes to
that pull request (its write isolation key, the pull request's ref `refs/pull/<n>/head`: an entry written with it is
found only by runs with the same key, while every run also finds the entries written with none, by pushes and runs by
hand), so a pull request can't put anything there that another pull request's run reads. A pull request writes two
entries of its own: its pass marker (below) and, on a runner that restored none of `main`'s, its `cargo-dev-pr<N>-`
(the table below). The jobs that sign or publish a release read
no cache at all; the jobs that build a release read only [their own](#the-releases-cache).

**The pass marker.** A pull request's `Full` summary saves `full-passed-<pull request>-<head>-<base>`
once its run passed Fast and Full in full ([An edit runs nothing twice](#an-edit-runs-nothing-twice)). It holds no build
output, nothing any job runs or reads but `plan`'s check that it is there, and the write isolation key keeps it to that
pull request: no other pull request's run finds it, so none can forge one for another, and the key's head and base keep
it to the commit and base that passed. Could a pull request's author make one without passing? Yes, but only for their
own pull request, and that is no new power: on `pull_request` the workflow file is the pull request's own (`ci.yml` at
its head), so a pull request can rewrite its own CI anyway, to save the marker or to make `Full` pass outright. What
keeps it honest is the same as for any change to `ci.yml`: the review, and the base's planner, which decides the tiers
(a pull request's own `ci_changes.py` never runs). The worst a forged marker does is skip its own pull request's Full on
an edit, saying so in that run. Pushes and runs by hand could write the same key with no isolation, but those are people
who may write to the repository, and no workflow here does.

| Cache (key) | What it holds | Who reads it |
|---|---|---|
| `git-base` | main's tree, a bare repository at depth 1, with a copy of [scripts/ci_git_base.sh](../../../scripts/ci_git_base.sh) | every job that builds, and `website`: before `actions/checkout`, the copy's `seed` makes the workspace borrow its objects, so the fetch takes only what the commit adds (a lent runner fetched the whole tree, 26 MB, through Cloudflare in 2 to 4.5 minutes: now seconds). After the checkout every object is copied in and checked against its name (`git fsck`). Written by `build` |
| `cargo-<name>-<Rust>-<Cargo.lock>`: `cargo-dev`, `cargo-clippy`, `cargo-release-builder`, `cargo-rust-release` | cargo's registry crates (`/opt/cargo/registry`, the image's `CARGO_HOME`) and target folder, the workspace's own crates too. A checkout makes every file new, so [scripts/ci_source_times.py](../../../scripts/ci_source_times.py) records each file's SHA-256 before the save and dates the unchanged ones back after a restore, as [the release's cache](#the-releases-cache) does: cargo compiles again only the crates whose files changed. [scripts/ci_cargo_prune.py](../../../scripts/ci_cargo_prune.py) drops tests' scratch and incremental state and keeps the workspace's crates. Written by every push to `main` whose job succeeded (a failed build or test writes none, so no record says a file was built when it was not; `cargo-clippy` needs only its clippy step to have passed, so a rustfmt failure on `main` still writes it), even when it restored that same key: one entry per Rust and lock, which each push to `main` replaces (forgejo-runner's cache server takes a save to a key it has, `find` answers with the newest, and its hourly gc deletes the older ones of a key; a key with the commit in it kept one multi-GB entry per push for a week and filled a runner's disk). Every run restores that entry, else `main`'s newest for the same Rust (a new lock), so a pull request compiles only what changed since `main`'s last run | `cargo-dev`, the workspace's dev builds: written by `rust`'s part 1 (and, on a runner that restored none, a pull request's own `cargo-dev-pr<N>-<Rust>-<Cargo.lock>`, which only that pull request restores, after `main`'s) (its tests' builds and, on `main`, modtool's tests and the build and tests jobs' programs, scripts/ci_test_programs.sh, the ReShade preprocessor's release build in `target/checks`), read by `build`, `windows-compile`, `rust`'s part 2, `tests-cpp` and `tests-py`. `cargo-clippy`: `quick`. `cargo-release-builder` (`target/release` alone): `build`, restored only when the run builds the release builder (`main`, or a picked check runs it: the pick comes first), then dated back with both records at once (a file only when both builds have it as it is). `cargo-rust-release`: `rust-release` |
| `<llvm-mingw>-archive`, `windows-tools-downloads-<tools.lock>` | the downloads, each checked by its size and SHA-256 when taken, written when missing | `windows-compile`; `renderer` (Windows, `main`) reads `<llvm-mingw>-archive` |
| `renderer-tools-downloads-linux-x64-<tools.lock>` | tools.lock's archives the renderer compiles with (linux-x64's llvm, sysroot and headers; Windows' headers are the same archive), each checked by its size and SHA-256 when taken, written when missing | `renderer` |
| `renderer-store-<system>-<renderer files>` | the renderer's compiled objects (`dev compile --store`), each by its key: its compiler, flags, source and headers (build-compile's store.rs), so an object of another tree is the one this compile would make. Written by a push to `main` whose renderer files have no entry yet, from an empty store, so an entry holds one tree's objects; a pull request restores the newest | `renderer` (Windows' on `main` only) |
| `ccache-tests-<compilers>-<main or pr<N>>-<date>-<run>` | ccache's objects of the C/C++ checks and their libraries. Each runner keeps its own caches: a run restores its pull request's newest, else `main`'s, and saves its own whenever more than a fifth of its compiles missed (the counts zeroed after the restore), so every runner warms its own. The first level: [the shared build cache](#the-shared-build-cache) is asked on a miss here (its ccache's version is in `<compilers>`) | `tests-cpp`, `tests-extra` (read only) |
| `ccache-windows-compile-<llvm-mingw>-<host/, game/, gpu/, tools.lock>` | ccache's results of the `-fsyntax-only` compiles for Windows (`check_host_compile.py --launcher ccache`; `CCACHE_BASEDIR` the checkout and the work folder in it, the compiler checked by llvm-mingw's name, so the commands are the same every run); the nearest older key is restored | `windows-compile` |
| `full-passed-<pull request>-<head>-<base>` | a pull request's pass marker, one line (above): written by that pull request's `Full` summary, not by `main` | `plan` of that pull request's `edited` runs, the exact key alone |

A runner's cache is its own, so a job that restores nothing (a new runner, or `main`'s first run after a lock changed)
builds from the start, as a local build would: a cache is warm only on the runners that ran `main`'s jobs. A runner's
owner can point its `cache.external_server` (forgejo-runner's config) at one cache server the runners share, so that
every runner finds what any of them saved; that is the runners' setup, not `ci.yml`'s. The tools themselves are no cache: they are [the CI images](#the-ci-images).
`ci.yml`'s jobs run with `CARGO_INCREMENTAL=0` and `CARGO_PROFILE_DEV_DEBUG=0`: incremental state is only ever written in
CI, and the dev builds link faster without debug info (a failing test still names its file and line).

### The shared build cache

`ci-cache.magicbean.dev` is one build cache for every runner: a Cloudflare Worker over R2 (its source and rules are
magicbean-infra's `ci-cache/`), serving ccache's HTTP remote storage and sccache's WebDAV. A compile any runner did is
a download on the others, so a new runner, or one that missed `main`'s last run, is warm too. The per-runner caches
above stay as they are and come first; this one is asked on their misses. [scripts/ci_cache.sh](../../../scripts/ci_cache.sh)
sets it up in each job that compiles: `quick`, `build`, `rust`, `rust-release` and `windows-compile` (sccache as
`RUSTC_WRAPPER`), `tests-cpp` (sccache, and ccache for the C/C++ checks), `tests-py` (sccache), `tests-extra` (ccache). Its pinned downloads:
sccache, and ccache 4.14 with its HTTPS storage helper (`ccache-storage-http-go`), since the image's ccache 4.9 has no
HTTPS. Each job prints sccache's statistics at its end (ccache's are in its own statistics step).

- **Who writes.** A push to `main` only, with its job's Forgejo OIDC token (`enable-openid-connect: true`; audience
  `ci-cache.magicbean.dev`, fetched right before the compiles, valid about an hour), which the Worker checks. Pull
  requests all come from forks, and Forgejo gives a fork's run no job token, so no pull request writes.
- **Who reads.** Every run, with its runner's token, `LONGSHOT_CI_CACHE_TOKEN` in the runner's `config.yml`
  (`runner.envs`; a runner owner asks an admin for one). Runner tokens only read; a fork's run gets no secret, so
  `ci.yml` uses none. A pull request's first run is warm from `main`'s compiles on any runner, its re-runs from its
  runner's own caches too.
- **Without a token**, or when the cache doesn't answer, the job says so in a notice and builds with its runner's own
  caches, as before. A failing cache never fails a build: ccache's errors are misses, and sccache runs with
  `SCCACHE_IGNORE_SERVER_IO_ERROR=1`. ccache waits seconds at most on a slow cache; sccache has no request timeout of
  its own, so a cache that accepts connections and then hangs would hold Rust compiles until the job's timeout. The
  job token lasts about an hour: a longer job (`rust-release` cold) stops writing near its end, and the next push to
  `main` fills in the rest.
- **Secrets.** Tokens are masked in the logs and never in a URL: ccache reads its token from a netrc file under
  `$RUNNER_TEMP`, so its log (uploaded with the job's logs) holds none. sccache's is the job's environment variable
  `SCCACHE_WEBDAV_PASSWORD`: a pull request's runs have only the runner's read-only token there.
- **Every crate written.** sccache sees only what cargo compiles: a crate cargo finds already built in a runner's
  `target` never reaches the shared cache. So `main`'s `rust` job, when it writes the cache, restores no `target` (only
  cargo's downloads, a cache entry of their own per `Cargo.lock`) and compiles everything, a hit or a write each; the
  `target` it saves is whole as before. sccache shares rustc's cacheable compiles only: linking binaries and test
  executables, and building and running build scripts and proc-macros, still run in every job.
- **Cleanup.** The bucket's lifecycle rule drops every object after 30 days; `main`'s pushes write again what is
  still used.
- **Paths.** sccache keys a Rust compile on its absolute paths; [scripts/ci_fixed_path.sh](../../../scripts/ci_fixed_path.sh)
  puts every checkout at one path, so every runner's keys match. ccache hashes relative to `CCACHE_BASEDIR`, so an
  object fits a checkout at any path. A precompiled header does not (it holds absolute paths): the checks build each one
  outside ccache, in a target of its own (`ls_pch_only`, [tests/CMakeLists.txt](../../../tests/CMakeLists.txt)), and a
  file that uses one hits only what a checkout at the same path compiled.
- **Not for what ships.** Releases, nightlies and deploys never use it: only `ci.yml`'s checks set it up
  (`tests/py/test_ci_cache.py` checks the other workflows don't).

### The CI images

Every `ci.yml` job that needs more than Python runs in one of two images (`container: image:`), so no job installs
anything:

| Image | Jobs | Parts (layers) | Size |
|---|---|---|---|
| `git.magicbean.dev/magicbeandev/longshot-ci-checks:<tag>` | `quick`, `build`, `rust`, `rust-release`, `windows-compile`, `renderer`, `tests-cpp`, `tests-py`, `tests-extra` | `system` (g++, clang, lld, llvm-mc, the sanitizer runtimes, spirv-tools, ccache, cmake, libdav1d, libvulkan-dev: 943 MB), `python` (the tests' packages, pre-commit: 181 MB), `headers` (the SPIR-V and Vulkan headers), `node` (138 MB), `tools` (actionlint, ShellCheck, gitleaks: 37 MB), `rust` (mise.toml's Rust, minimal, rustfmt and clippy: 667 MB; mise.toml's cargo-nextest: 37 MB) | 2.1 GB |
| `git.magicbean.dev/magicbeandev/longshot-ci-lite:<tag>` | `lint`, `website` | `system-lite` (git, curl, Python: 128 MB), `python`, `node`, `tools`, `hooks` (pre-commit's hooks fetched: 63 MB) | 0.6 GB |

(Sizes unpacked, on the 78 MB Ubuntu base. `node` is in both: the actions run in it.)
[scripts/linux/ci_setup.sh](../../../scripts/linux/ci_setup.sh) installs every part, the one list, each removing its
own caches (apt's lists, docs and translations, pip's); [scripts/linux/checks.Dockerfile](../../../scripts/linux/checks.Dockerfile)
has a stage per image and a `RUN` per part on its pinned Ubuntu 24.04, and `mise run test -- --container` builds
`checks` locally (`scripts/linux/checks.sh`). Every download is pinned: the distribution's signed lists for apt,
mise.lock's files and SHA-256 for Node, actionlint, ShellCheck, gitleaks and cargo-nextest, [scripts/ci_rust.sh](../../../scripts/ci_rust.sh)'s
pinned rustup for Rust. gitleaks is mise.toml's prebuilt release, run by pre-commit's `gitleaks-system` hook: the
`golang` hook built it with a Go toolchain it downloaded, 300 MB.

- **A tag is its inputs' hash** ([scripts/linux/ci_image.sh](../../../scripts/linux/ci_image.sh) `tag NAME`: the
  image's name, the Dockerfile, `ci_setup.sh`, `ci_image.sh`, `ci_rust.sh`, `fetch_commit.sh`, `mise.toml`'s
  `[tools]` table (the one part of it an image is made from: a task's or a comment's edit keeps `main`'s image),
  `mise.lock`, `.pre-commit-config.yaml`). `ci.yml`'s `plan` job hashes the commit's inputs and asks the registry
  for both tags, anonymously (the organization is public: no credentials are needed to pull).
- **A change to the inputs checks itself without pushing.** Its tags are not in the registry yet, so its jobs run on
  the runners' own image (`ghcr.io/catthehacker/ubuntu:act-24.04`, Ubuntu 24.04 with Node) and run their image's
  parts first (`ci_setup.sh --github-env --image <name>`): the pull request's own tools, a few minutes more a job. A
  push to `main` of such a change does the same until the images are pushed.
- **Only main's images are pushed**, by MagicBeanAdmin/Release's [`longshot-ci-image.yml`](https://git.magicbean.dev/MagicBeanAdmin/Release/src/branch/main/.forgejo/workflows/longshot-ci-image.yml): after a push to `main` (and hourly) it builds the
  images whose tags the registry lacks, from `main`, and by hand it does the same or, with **publish** off, builds them
  all and pushes nothing. The runners give a job no Docker, so it is not `docker build`: `build` runs the image's parts
  in a job container of the Dockerfile's base and keeps each part's folders as a layer of its own, made the same way
  every time (sorted, no times, no owners), so a part whose files didn't change is the same layer and a runner pulls
  only the ones that did; `push`, which runs nothing of this repository's, stacks them on that base with crane
  (go-containerregistry, pinned by SHA-256), sets the images' environment (`ci_setup.sh env`), and pushes with Release's
  `PACKAGES_TOKEN` (`write:package`) over the LAN (Cloudflare cuts uploads at 100 MB). A pull request's code never runs
  there and gets no such token, and a tag in the registry is never pushed again: a pull request can't replace the
  images main's runs use. What it reads here: `ci_setup.sh` (`--image`, `parts`, `paths`, `env`), `ci_image.sh`
  (`tag`, `image`) and the Dockerfile's `FROM ubuntu:24.04@sha256:... AS base` line.

### The release's cache

The release builds ([`longshot.yml`](https://git.magicbean.dev/MagicBeanAdmin/Release/src/branch/main/.forgejo/workflows/longshot.yml)) keep two caches per platform on their own runners, written by no other
repository's jobs: the downloads (the pinned Rust's archives, the `.crate` files, tools.lock's archives, llvm-mingw),
each checked by its SHA-256 every time it is used, and cargo's target folders (the shipped builder's and
`longshot-packager`'s compiles, `liblongshot_rs.a`'s, RenHDrum's and the generated shaders' tools'), which are not
checked again. Cargo takes a workspace crate's files' times for whether it changed, and a checkout makes every file
new, so the build records each tracked file's SHA-256 in the target folder (`scripts/ci_source_times.py record`) and
dates unchanged files back after a restore (`apply`). The generated shaders (`gen/shaders/` and the outputs its `STAMP`
names) are written anew in each run and watched by build scripts (`game/crates/api`'s), so they are recorded and dated
the same way: without it, api and every crate above it, the builder too, compile again on each run. A stable restores
and saves the downloads alone: no target folder ([releases](releases.md)). `ci.yml`'s cargo caches do the same.

### What a pull request runs

`plan` reads the pull request's changed files from the API ([scripts/ci_changes.py](../../../scripts/ci_changes.py)):
the compare at the event's exact base and head (`GET /repos/{repo}/compare/{base}...{head}`, every commit's files, a
superset of the net change), never the pull request's live list, which may be a newer head's. A compare that may be
incomplete (fewer commits than its `total_commits`, a merge among them) runs everything. It skips `rust` and `windows-compile` when every one of them is in a place those jobs never read: `website/`,
`docs/` (but `docs/dev/reference/build-events.md`, which the builder's tests compare with its codes), the
other workflows' files and the top-level documents. The Rust workspace's tests and build scripts read `host/`, `gpu/`,
`game/`, `assets/`, `third_party/`, `scripts/`, `tests/` and `tools.lock`, so any other change runs them all. Anything
unsure runs them too: a push to `main`, a run by hand, an API that doesn't answer. `renderer` runs only when a changed
file is one `compile --only renderer` reads, or what builds it (`ci_changes.py`'s `RENDERER`: `gpu/`, the host and game
headers and the host files the renderer compiles, its third-party parts, its logo and profile, `builder/`, the Rust
pins, `tools.lock`, the CI image's tools, and its job's own files); its compile with AMD FSR 4 only when a changed file
is one of `FSR4` (`gpu/vk/vk_fsr4*`, `gpu/vk/fsr4_*`, `third_party/fidelityfx/`, build-compile, `tools.lock`, its job's
own files). Anything unsure runs them too. `build` runs with `renderer` (or on `main`). `lint`, `third-party`, `quick`, `tests-cpp`, `tests-py` and the website's checks
run whatever the files (the checks and the site read files from all over the repository); `quick`'s clippy, though, only
for the Rust packages the files affect (the `quick` row above).

**What `rust` runs of a ready pull request.** `main` runs everything; a ready pull request's Full runs what its files
can break, from the merge base with its base ([scripts/ci_merge_base.sh](../../../scripts/ci_merge_base.sh); not found
in 2000 commits, everything). `tests-cpp` and `tests-py` run every check every time: with ccache and Ninja it is minutes, and a check
can read files it doesn't name.

- `rust`: [scripts/ci_rust_affected.py](../../../scripts/ci_rust_affected.py) maps each changed file to the local package
  whose folder holds it (from `cargo metadata`), adds the packages whose Rust names a changed file that is not Rust (an
  `include_str!` of `scripts/release_keys.json`, a test's fixture, `docs/modding/examples`) and those that compile a
  changed Rust file of another's as their own (a `#[path = "..."]` or an `include!`: build-core's files clients take
  longshot-game's `builder_link/files.rs`), then every package that depends on those, by any kind of dependency. A
  renamed file counts by both its paths (`git diff --no-renames`), as it does for `tests/test.py --changed` (git's
  `--no-renames`; with jj, both sides of `jj diff --summary`'s renames). `Cargo.lock`, the workspace's `Cargo.toml`, `.cargo/`, the Rust
  (`mise.toml`), `tools.lock`, `ci.yml` and the CI scripts, or a file in no package's folder outside `docs/`, `website/`,
  `tests/`, `scripts/`, `gpu/`, `host/` and the top-level documents (`game/`, `assets/`, `third_party/`, `builder/rt/`,
  ...), make it the whole workspace. Under `gpu/` and `host/` a file selects the packages that name it and those
  whose tests walk its folder whole (the script's `READS`, found by reading every `include_str!`, `include_bytes!`,
  build script and test that opens the checkout's files): build-compile (every source and header but a `tests/`
  folder's: its plans and the version's fingerprint), build-driver (`gpu/vk/` but `tests/`), game-sites (the `.c` and
  `.cpp` of `host/` and `gpu/vk/` but `tests/`), sysmod-widescreen (`gpu/vk/`'s own `.cpp` and `.h`), game-files
  (`host/`'s headers); and `tests/support/oracles/`, build-assets. So a C/C++ check, its `cuts.toml` or `tests.cmake`
  (`gpu/vk/tests/`, `host/tests/`, `tests/`), the Python tests and the docs select none; `gpu/vk/switches.def` selects
  build-core (its build script) and the rest that name or walk it. repo-checks, which reads the whole checkout, is
  `tests-cpp`'s on every pull request. A new walker of `gpu/` or `host/` goes into `READS`.
  The packages are a nextest filterset over the whole workspace's build (`-E 'package(=a) | ...'`), not `-p`: `-p`
  unifies features over fewer packages, which builds the dependencies anew, past the cache, and with features `main`
  never tested; the workspace's build is the cached one, so a package not tested costs nothing. modtool runs in its own
  invocation, part 2's, when it is affected; the cloth's kernels at older CPU levels when cloth is; the doc tests (34) whole.

**The workspace compiled once a push.** `quick`'s clippy is the one check of the workspace (cargo check is part of
it); Full's `rust` has none. The dev builds' cache is one, `cargo-dev`, written by `rust` (part 1) on `main` with what `build`,
`tests-cpp` and `tests-py` build too (scripts/ci_test_programs.sh), so on a pull request each job compiles only the crates changed
since `main`'s newest run. `build` keeps its own builds rather than moving them into `rust` after its tests: `renderer`
starts when `build` ends, a few minutes, not after the workspace's tests; with a warm cache what the two jobs both compile is
only the pull request's own crates, and a cold one (a new lock) is `main`'s, once.

### The website's preview

A pull request that changes the site's sources (`website/`, `docs/`, `CONTRIBUTING.md`) gets a preview of the built site,
a version of the Worker with the alias `pr-<number>`, and the link is posted on it. The site is built once, by `ci.yml`'s
`website` job (`pull_request`, no secrets, Fast: a WIP pull request has it too), which keeps `dist/` as the artifact
`website-dist-<head commit>`. The upload is MagicBeanAdmin/Release's [`longshot-website-preview.yml`](https://git.magicbean.dev/MagicBeanAdmin/Release/src/branch/main/.forgejo/workflows/longshot-website-preview.yml):
Release's workflows never run on a pull request, so MagicBeanDev/Infra's `release-trigger` starts it from the pull
request's webhook, with its number and head commit, once that artifact is kept. It is for a pull request from a branch
of Longshot on every push, or for a fork's when a maintainer adds the label `preview` after reading it (the label approves
the commit the pull request is at, and comes off after the run, so a later push needs it again). Release asks the forge
for the pull request as it is then (open, to main, that commit, changing what the site reads, the label), takes only the
artifact of `ci.yml`'s `pull_request` run at that commit, as files (a link, an absolute name or `..` is refused, the
number and size are capped), and uploads it beside main's `wrangler.jsonc` and Worker script with its own pinned
Wrangler. Nothing of the pull request is checked out or run where the Cloudflare token is; a change to the Worker itself
shows in its preview only once merged. If the `website` job failed or was cancelled, there is no preview; an `edited`
run that passed Fast through builds no site, and the code run's artifact stays the one.

### The website's deploy

[`longshot-website.yml`](https://git.magicbean.dev/MagicBeanAdmin/Release/src/branch/main/.forgejo/workflows/longshot-website.yml) builds the site from main (`scripts/website_check.sh`: `npm ci`, the Astro build
and its checks) in a job with no secrets, and deploys that `dist/` in another, the only one with the Cloudflare token,
which runs nothing of this repository. It runs after a push to `main` (release-trigger) and every hour, for the
progress data the build collects.

### Secrets

None is kept here. The signing key, the packages token and the Cloudflare token are ordinary secrets of
[MagicBeanAdmin/Release](https://git.magicbean.dev/MagicBeanAdmin/Release), whose runners are registered to that repository alone and whose workflows run only on a
schedule or by hand, so no job of a branch or a pull request here reaches them. The jobs here run with the job's own
token (`forgejo.token`), which on a push may write to the repository (releases, tags): none of the jobs that run a pull
request's code is given more. `plan` uses it to read the pull request's files.

Lend runners only to people you'd trust that far.

## Before you push

Run `mise run lint` and `mise run test` and say so in the pull request. CI's runs and logs are in the repository's
*Actions* tab ([CONTRIBUTING.md](../../../CONTRIBUTING.md#ci)). Open a pull request as WIP while you work: each push gets
the Fast checks; `forge.py pr ready` starts Full.
