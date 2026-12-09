#!/usr/bin/env python3
"""What a run of ci.yml does (its `plan` job): the tier, whether the run passes through because this pull request has
passed already on its head and base, and which compiling jobs a pull request's files need (docs/dev/reference/ci.md,
The tiers).

  fast   a pull request that is work in progress (WIP: or [WIP] in the title: check_pr_description.py's is_draft, as
         forge.py and pr-description.yml take it): the `Fast` jobs only (lint, third-party, website, quick)
  full   a pull request that is ready, or a run by hand that asks for it: the `Full` jobs too (build, rust,
         windows-compile, renderer, tests)
  main   a push to main, or a run by hand that asks for it: `Full` and what only main runs (the renderer for Windows and
         with AMD FSR 4, the checks that declare RUN_ALL_ALONE, the builder end to end, the checks' timings)

A pull request's `edited` event (forge.py pr ready taking WIP: off, a description edited) runs ci.yml again on the same
commit. Forgejo's payload doesn't say what changed but the base (changes.ref), so ci.yml's plan job looks for this pull
request's pass marker instead: the cache `full-passed-<pull request>-<head>-<base>`, which the `Full` summary saves only
when Fast and Full both ran in full on that head and base and passed (docs/dev/reference/ci.md, An edit runs nothing
twice). The job restores that exact key and hands the answer here (--passed-marker true|false). The marker says
which pull request and base passed, not whether a later run on the same head failed since, so a hit is checked against
the head commit's statuses too (--head-sha, --run-number): the newest finished `CI / Fast (pull_request)` and the
newest finished `CI / Full (pull_request)` of another run, not cancelled, must each be a success that ran (not "Has
been skipped"), counting only the statuses whose run (looked up by its number, actions/runs?run_number=) is ci.yml's
for this pull request's event at this head and base; a run not found is unknown. Both hold: Fast and Full pass through (their
jobs skipped, the summaries succeed saying so; a WIP title still skips Full). Anything else (no marker, an edit of the
base, a newer failure, statuses that don't answer within PLAN_SECONDS, none found) runs the tier for real. An edit never
cancels a run: ci.yml's concurrency queues it behind the pull request's running run, so it plans once that run has ended
(and saved its marker).

A pull request's run whose event is behind the pull request (its head or base, --head-sha and --base-sha, no longer the
pull request's as the API gives them before anything passes through and again after the file list, or the API doesn't
say) is superseded: it passes nothing through (an edit queued while main moved on is not checked against the old
base), runs every check (code, renderer and fsr4 true: its file list may not be its head's) and saves no marker
(superseded=true), since a newer run comes.

The compiling jobs (rust, windows-compile) run unless every changed file is in DOCS_ONLY, a place none of them reads
(their tests and build scripts read host/, gpu/, game/, assets/, third_party/, scripts/, tests/, tools.lock and
docs/dev/reference/build-events.md). The renderer build runs when a changed file is one of RENDERER: what
`compile --only renderer` reads, the builder that compiles it, the tools it compiles with, and the job itself. Its
second compile, with AMD FSR 4, runs on a pull request only when a changed file is one of FSR4. Anything unsure runs
them: a push, a run by hand, an API that does not answer, a pull request of more files than the API lists. A pull
request's run reads its files from the compare API at the event's exact base and head (compare/{base}...{head}: every
commit's files, a superset of the net change), never the pull request's live list, which may be a newer head's; a
compare that may be incomplete (fewer commits than its total_commits, a merge among them) runs everything.

  python3 -I scripts/ci_changes.py --server URL --repo OWNER/NAME --pr N
        code=, renderer= and fsr4=, from the pull request's files
  python3 -I scripts/ci_changes.py --event pull_request|push|workflow_dispatch [--action A] [--title T]
        [--ref REF] [--input-tier fast|full|main] [--changes JSON] [--passed-marker true|false] [--shards N]
        [--head-sha SHA --base-sha SHA --run-number N] [--server URL --repo OWNER/NAME [--pr N]]
        tier=, fast=, fast_passed=, passthrough=, passed_in=, code=, renderer=, fsr4=, save=, superseded= and shards=

Each prints its lines and appends them to $GITHUB_OUTPUT when that is set. Standard library only, with
check_pr_description.py beside it; it reads the pull request, its files and its head's statuses from the API
(FORGEJO_TOKEN when set, else anonymous), all within PLAN_SECONDS, and runs none of the pull request's code. No game data is involved.
"""

from __future__ import annotations

import argparse
import fnmatch
import json
import os
import re
import sys
import time
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # (python -I leaves the script's folder off the path)
try:
    from check_pr_description import is_draft
except ImportError:   # (a tree without it: the same prefixes, after the same leading whitespace)
    def is_draft(title, api_draft=False):
        t = (title or "").lstrip().upper()
        return bool(api_draft) or t.startswith(("WIP:", "[WIP]"))

# (what the compiling jobs never read: the site, the docs but the one the builder's tests compare with its codes, the
# other workflows' files, the top-level documents. A file outside these, or one of KEEP, runs them)
DOCS_ONLY = (
    "website/*",
    "docs/*",
    ".forgejo/ISSUE_TEMPLATE/*",
    ".forgejo/pull_request_template.md",
    ".forgejo/workflows/pr-description.yml",
    ".forgejo/workflows/third-party.yml",
    "AGENTS.md",
    "CONTRIBUTING.md",
    "README.md",
    "RELEASING.md",
    "LICENSE",
)
KEEP = ("docs/dev/reference/build-events.md",)
# (what `compile --only renderer` reads: gpu/, the host and game headers it includes, the host files it compiles beside it
# (host/posix/, pgo_rt.c, the MinGW shims), the third-party parts its plan names, the logo and its profile; the builder
# and its Rust, tools.lock's compilers and headers, the CI image's tools; and the job's own files)
RENDERER = (
    "gpu/*",
    "host/*.h",
    "host/posix/*",
    "host/pgo_rt.c",
    "host/mingw_msvc_shims.c",
    "game/*.h",
    "third_party/fidelityfx/*",
    "third_party/fonts/*",
    "third_party/reshade_fx/*",
    "third_party/stb_image/*",
    "third_party/streamline/*",
    "third_party/tracy/*",
    "third_party/xess/*",
    "third_party/zbic/*",
    "assets/longshot.png",
    "assets/longshot-window.png",
    "assets/longshot-window.ico",
    "assets/longshot-desktop.ico",
    "assets/profiles/longshot_vk.profdata.xz",
    "builder/*",
    "Cargo.toml",
    "Cargo.lock",
    "mise.toml",
    "tools.lock",
    "scripts/longshot_builder.py",
    "scripts/linux/ci_setup.sh",
    "scripts/linux/checks.Dockerfile",
    "scripts/ci_changes.py",
    ".forgejo/workflows/ci.yml",
)
# (what the renderer's compile with AMD FSR 4 reads that the one without doesn't, or what decides it: the FSR 4 files,
# the only ones that read LONGSHOT_FSR; AMD's FSR API headers; the compiler's plan; tools.lock's compilers; the job's own
# files. The second compile reuses the first's object store, so it compiles again only what these change)
FSR4 = (
    "gpu/vk/vk_fsr4*",
    "gpu/vk/fsr4_*",
    "third_party/fidelityfx/*",
    "builder/crates/build-compile/*",
    "tools.lock",
    "scripts/ci_changes.py",
    ".forgejo/workflows/ci.yml",
)
PAGE = 50
MAX_PAGES = 60  # (3000 files: past that, run everything)
TIERS = ("fast", "full", "main")
SHARDS = 3
# (what the summaries say of a tier that passed through)
PASSED = "an earlier run of this pull request, on this commit and this base"
PLAN_SECONDS = 150  # (every API call of the plan, well inside the plan job's 5 minutes; past it, unsure)
# (the commit statuses the summaries of a pull request's run post: "<workflow> / <job> (<event>)")
CONTEXTS = ("CI / Fast (pull_request)", "CI / Full (pull_request)")
SKIPPED = "Has been skipped"
CANCELLED = "Has been cancelled"
WORKFLOW = "ci.yml"   # (a run's workflow_id: this workflow's file)
RUN_LINK = re.compile(r"/actions/runs/([0-9]+)(?:/|$)")   # (a status's target_url: its run's number)


def matches(files: list[str], patterns: tuple[str, ...]) -> bool:
    """True when any file matches a pattern (and for no file at all: unsure)"""
    return not files or any(fnmatch.fnmatchcase(f, p) for f in files for p in patterns)


def needs_code(files: list[str]) -> bool:
    """True when any changed file may change what rust or windows-compile check (and for no file at all: unsure)."""
    if not files:
        return True
    return any(f in KEEP or not any(fnmatch.fnmatchcase(f, p) for p in DOCS_ONLY) for f in files)


def needs_renderer(files: list[str]) -> bool:
    """True when any changed file may change what `compile --only renderer` builds (and for no file at all: unsure)."""
    return matches(files, RENDERER)


def needs_fsr4(files: list[str]) -> bool:
    """True when any changed file may change the renderer's compile with AMD FSR 4 alone (no file at all: unsure)."""
    return matches(files, FSR4)


class Deadline:
    """A time budget the plan's API calls share"""

    def __init__(self, seconds: float, clock=None):
        self.clock = clock or time.monotonic
        self.end = self.clock() + seconds

    def timeout(self, most: float = 60) -> float:
        """The timeout for the next call, or TimeoutError when the budget is spent"""
        left = self.end - self.clock()
        if left <= 0:
            raise TimeoutError("out of time")
        return min(most, left)


def get_json(url: str, token: str, deadline: Deadline):
    req = urllib.request.Request(url)
    req.add_header("Accept", "application/json")
    if token:
        req.add_header("Authorization", f"token {token}")
    with urllib.request.urlopen(req, timeout=deadline.timeout()) as r:
        return json.load(r)


def pr_files(server: str, repo: str, pr: int, token: str, deadline: Deadline) -> list[str] | None:
    """Every path the pull request changes (renames by both names), or None when the API doesn't say in full."""
    files: list[str] = []
    for page in range(1, MAX_PAGES + 1):
        batch = get_json(f"{server}/api/v1/repos/{repo}/pulls/{pr}/files?limit={PAGE}&page={page}", token, deadline)
        if not batch:
            return files
        for item in batch:
            files.append(item["filename"])
            if item.get("previous_filename"):
                files.append(item["previous_filename"])
        if len(batch) < PAGE:
            return files
    return None


def compare_files(server: str, repo: str, base: str, head: str, token: str, deadline: Deadline) -> list[str] | None:
    """Every path the commits from base to head change, pinned to those exact commits (the API's
    compare/{base}...{head}, not the pull request's live file list, which may already be a newer head's): its files, each commit's files
    together, a superset of the net change (renames by both names). None when it may be incomplete: a commit not
    hexadecimal, fewer commits listed than total_commits, or a merge among them (whose own changes are not listed)."""
    if not all(re.fullmatch(r"[0-9a-fA-F]{7,64}", sha or "") for sha in (base, head)):
        return None
    got = get_json(f"{server}/api/v1/repos/{repo}/compare/{base}...{head}", token, deadline)
    commits, listed = got.get("commits"), got.get("files")
    if not isinstance(commits, list) or not isinstance(listed, list) or got.get("total_commits") != len(commits):
        return None
    if any(len(c.get("parents") or ()) > 1 for c in commits):
        return None
    files: list[str] = []
    for item in listed + [f for c in commits for f in c.get("files") or ()]:
        files.append(item["filename"])
        if item.get("previous_filename"):
            files.append(item["previous_filename"])
    return sorted(set(files))


def run_of(server: str, repo: str, number: str, token: str, deadline: Deadline) -> dict:
    """The run whose number is number (its index_in_repo, the runs/<n> of a status's link): the API's
    actions/runs?run_number=, its answer checked. LookupError when the API doesn't find it."""
    got = get_json(f"{server}/api/v1/repos/{repo}/actions/runs?run_number={number}&limit={PAGE}", token, deadline)
    for run in (got or {}).get("workflow_runs") or ():
        if str(run.get("index_in_repo")) == str(number):
            return run
    raise LookupError(f"run {number} not found")


def ours(run: dict, pr: int, head: str, base: str) -> bool:
    """Whether run is a run of ci.yml for this pull request's event at head and base (its event payload's number, head
    and base): a status is the commit's, and another pull request (or this one on another base) may share the head.
    LookupError when its payload doesn't parse"""
    if run.get("workflow_id") != WORKFLOW or run.get("event") != "pull_request":
        return False
    try:
        payload = json.loads(run.get("event_payload") or "")
    except ValueError as e:
        raise LookupError(f"run {run.get('index_in_repo')}'s event payload: {e}") from None
    pull = (payload or {}).get("pull_request") or {}
    return (str(payload.get("number", pull.get("number"))) == str(pr)
            and (pull.get("head") or {}).get("sha") == head and (pull.get("base") or {}).get("sha") == base)


def passed_last(server: str, repo: str, pr: int, head: str, base: str, run: str, token: str,
                deadline: Deadline) -> bool:
    """Whether the newest finished Fast and the newest finished Full of another run of this pull request on the commit
    head and the base are each a success that ran: their statuses of CONTEXTS, every page, not this run's own (run: its
    number, the runs/<n> of the status's link), not pending (running, waiting) and not cancelled, each status's run
    (run_of) of ci.yml for this pull request's event at head and base (ours; another's is passed over, newest first).
    False when either has none, or the API doesn't say in full; a run it can't find raises (unsure)."""
    if not re.fullmatch(r"[0-9a-fA-F]{7,64}", head or ""):
        return False
    own = re.compile(r"/actions/runs/%s(/|$)" % re.escape(run)) if run else None
    finished: dict[str, list] = {c: [] for c in CONTEXTS}
    for page in range(1, MAX_PAGES + 1):
        batch = get_json(f"{server}/api/v1/repos/{repo}/commits/{head}/statuses?limit={PAGE}&page={page}", token,
                         deadline)
        for st in batch or ():
            state = st.get("status") or st.get("state") or ""
            if st.get("context") not in finished or state == "pending":
                continue
            if (st.get("description") or "").startswith(CANCELLED):
                continue
            if own and own.search(st.get("target_url") or ""):
                continue
            finished[st["context"]].append(st)
        if not batch or len(batch) < PAGE:
            break
    else:
        return False   # (more statuses than the pages read: unsure)
    runs: dict[str, bool] = {}
    for statuses in finished.values():
        for st in sorted(statuses, key=lambda st: (st.get("id") or 0, st.get("updated_at") or ""), reverse=True):
            found = RUN_LINK.search(st.get("target_url") or "")
            if not found:
                raise LookupError(f"a status without its run: {st.get('target_url')!r}")
            number = found.group(1)
            if number not in runs:
                runs[number] = ours(run_of(server, repo, number, token, deadline), pr, head, base)
            if not runs[number]:
                continue   # (another pull request's, or another base's: not ours to count)
            state = st.get("status") or st.get("state")
            if state != "success" or (st.get("description") or "").startswith(SKIPPED):
                return False
            break
        else:
            return False   # (none of ours)
    return True


def superseded(server: str, repo: str, pr: int, head: str, base: str, token: str, deadline: Deadline) -> bool:
    """Whether the pull request has moved on from the event's head or base (the API's pull request now), or is unsure"""
    if not head or not base:
        return True
    live = get_json(f"{server}/api/v1/repos/{repo}/pulls/{pr}", token, deadline)
    return (live.get("head") or {}).get("sha") != head or (live.get("base") or {}).get("sha") != base


def decide(args: argparse.Namespace, files: list[str] | None, still_passed=lambda: False,
           moved_on=lambda: True, still_live=lambda: False) -> dict[str, str]:
    """The outputs, from the event, the pull request's files (None: unknown), the pass marker (--passed-marker), whether
    the head's newest finished Fast and Full of another run passed (still_passed(), asked only on a marker hit of a run
    not superseded) and whether the pull request moved on from the event (moved_on(), asked first, of a ready pull
    request's run or an edit with its marker: a moved one passes nothing through, skips nothing and saves no marker),
    and once more just before a pass-through, after the statuses (still_live(): the pull request still at the event's
    head and base; when not, superseded too)"""
    out = {"tier": "full", "fast": "true", "fast_passed": "", "passthrough": "false", "passed_in": "", "code": "true",
           "renderer": "true", "fsr4": "true", "save": "false", "superseded": "false"}
    if args.event == "push":
        out["tier"] = "main"
        out["save"] = str(args.ref == "refs/heads/main").lower()
    elif args.event == "workflow_dispatch":
        out["tier"] = args.input_tier if args.input_tier in TIERS else "full"
    elif args.event == "pull_request":
        out["tier"] = "fast" if is_draft(args.title) else "full"
        marked = args.action == "edited" and args.passed_marker == "true"
        # (first: a pull request whose head or base is no longer the event's (main moved on while an edit queued, a push
        # during the file list) passes nothing through, skips nothing by its files and saves no marker)
        moved = (out["tier"] == "full" or marked) and moved_on()
        if files is not None and not moved:
            out["code"] = str(needs_code(files)).lower()
            out["renderer"] = str(needs_renderer(files)).lower()
            out["fsr4"] = str(needs_fsr4(files)).lower()
        if moved:
            out["superseded"] = "true"
        elif marked and not base_changed(args.changes) and still_passed():
            if still_live():
                out["fast"], out["fast_passed"] = "false", PASSED
                if out["tier"] != "fast":
                    out["passthrough"], out["passed_in"] = "true", PASSED
            else:   # (moved on during the statuses' lookup)
                out["superseded"] = "true"
                out["code"] = out["renderer"] = out["fsr4"] = "true"
    else:
        raise SystemExit(f"ci_changes: no tier for the event {args.event!r}")
    shards = max(1, args.shards)
    out["shards"] = json.dumps([f"{k}/{shards}" for k in range(1, shards + 1)])
    return out


def base_changed(changes: str) -> bool:
    """Whether an edited event's changes (JSON) change the base: Forgejo's changes.ref (GitHub's changes.base). JSON
    that doesn't parse: unsure, so yes"""
    try:
        parsed = json.loads(changes or "null")
    except ValueError:
        return True
    return isinstance(parsed, dict) and bool(parsed.get("ref") or parsed.get("base"))


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0], allow_abbrev=False)
    ap.add_argument("--server")
    ap.add_argument("--repo")
    ap.add_argument("--pr", type=int)
    ap.add_argument("--event", help="the run's event (github.event_name): the tiers' mode")
    ap.add_argument("--action", default="", help="a pull request event's action (opened, synchronize, edited...)")
    ap.add_argument("--title", default="", help="the pull request's title")
    ap.add_argument("--ref", default="", help="the pushed ref")
    ap.add_argument("--input-tier", default="", help="a run by hand's tier")
    ap.add_argument("--changes", default="", help="an edited event's changes, as JSON (github.event.changes)")
    ap.add_argument("--passed-marker", choices=("true", "false"), default="false",
                    help="whether ci.yml restored the pull request's pass marker of its head and base (an edit)")
    ap.add_argument("--head-sha", default="", help="the event's head commit (github.event.pull_request.head.sha)")
    ap.add_argument("--base-sha", default="", help="the event's base commit (github.event.pull_request.base.sha)")
    ap.add_argument("--run-number", default="", help="this run's number (github.run_number): its own statuses")
    ap.add_argument("--shards", type=int, default=SHARDS, help="the tests job's parts (default %d)" % SHARDS)
    args = ap.parse_args(argv)
    token = os.environ.get("FORGEJO_TOKEN", "")
    server = (args.server or "").rstrip("/")
    if not args.event and not (server and args.repo and args.pr is not None):
        ap.error("--event, or --server, --repo and --pr")

    files = None
    deadline = Deadline(PLAN_SECONDS)
    have_pr = bool(server and args.repo and args.pr is not None)

    def live_moved() -> bool:
        """Whether the pull request's head or base now (the API's) is not the event's, or is unknown"""
        try:
            return not have_pr or superseded(server, args.repo, args.pr, args.head_sha, args.base_sha, token, deadline)
        except Exception as e:  # (any failure: unsure, so the tier runs and no marker)
            print(f"::warning::ci_changes: the pull request's head and base are unknown ({e}): the tier runs, "
                  "no marker")
            return True

    # (a ready pull request's run, or an edit with its marker: the live head and base are read before the file list
    # and again after it, so the files are provably the event's head's and no pass-through rests on a moved base)
    check = args.event == "pull_request" and (not is_draft(args.title)
                                              or (args.action == "edited" and args.passed_marker == "true"))
    moved = check and live_moved()
    if have_pr and args.event in (None, "pull_request"):
        try:
            if args.event:   # (the event's exact commits)
                files = compare_files(server, args.repo, args.base_sha, args.head_sha, token, deadline)
            else:
                files = pr_files(server, args.repo, args.pr, token, deadline)
        except Exception as e:  # (any failure: unsure, so everything runs)
            print(f"::warning::ci_changes: the pull request's files are unknown ({e}): every job runs")
        if files is not None:
            print(f"ci_changes: {len(files)} paths")
        else:
            print("::warning::ci_changes: the change's files are not known in full: every job runs")
    moved = moved or (check and live_moved())

    if not args.event:   # (the files alone)
        known = files is not None
        out = {"code": str(not known or needs_code(files)).lower(),
               "renderer": str(not known or needs_renderer(files)).lower(),
               "fsr4": str(not known or needs_fsr4(files)).lower()}
    else:
        def still_passed() -> bool:
            try:
                ok = have_pr and passed_last(server, args.repo, args.pr, args.head_sha, args.base_sha,
                                             args.run_number, token, deadline)
            except Exception as e:  # (any failure: unsure, so the tier runs)
                print(f"::warning::ci_changes: the head's statuses are unknown ({e}): the tier runs")
                return False
            if not ok:
                print("ci_changes: the head's newest finished Fast and Full are not both a pass: the tier runs")
            return ok

        out = decide(args, files, still_passed, lambda: moved, lambda: not live_moved())
        if out["superseded"] == "true":
            print("ci_changes: the pull request has moved on from this event (or is unknown): nothing passes "
                  "through or is skipped, no pass marker is saved")
        print(f"ci_changes: tier {out['tier']}"
              + (f"; Fast passed in {out['fast_passed']}" if out["fast_passed"] else "")
              + (f"; Full passed in {out['passed_in']}" if out["passed_in"] else ""))
    lines = [f"{k}={v}" for k, v in out.items()]
    print("\n".join(lines))
    path = os.environ.get("GITHUB_OUTPUT")
    if path:
        with open(path, "a", encoding="utf-8") as f:
            f.write("".join(line + "\n" for line in lines))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
