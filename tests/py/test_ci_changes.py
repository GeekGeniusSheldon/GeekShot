# scripts/ci_changes.py, ci.yml's plan job: a run's tier, what an edited event passes through, when a run is superseded,
# what a pull request's files need; and ci.yml's side of the pass marker. The API is a stand-in.
from tests.py.support import ROOT, load
import io
import json
import os
import re
import sys
import tempfile
import unittest
import urllib.error
from unittest import mock

changes = load(ROOT / "scripts" / "ci_changes.py", "ci_changes_under_test")

SERVER = "https://forge.example"
REPO = "Team/Repo"

HEAD = "a" * 40
BASE = "b" * 40
FAST = "CI / Fast (pull_request)"
FULL = "CI / Full (pull_request)"

def status(run, state, description=None, context=FULL, id_=None):
    description = description or {"success": "Successful in 5m", "failure": "Failing after 2m",
                                   "pending": "Has started running"}[state]
    return {"id": id_ if id_ is not None else run * 10, "status": state, "context": context,
            "description": description, "target_url": f"{SERVER}/{REPO}/actions/runs/{run}/jobs/9"}

def run_(number, pr=7, head=HEAD, base=BASE, workflow="ci.yml", event="pull_request", payload=None):
    if payload is None:
        payload = json.dumps({"action": "synchronize", "number": pr, "pull_request": {
            "number": pr, "head": {"sha": head}, "base": {"sha": base, "ref": "main"}}})
    return {"id": 1000 + number, "index_in_repo": number, "workflow_id": workflow, "event": event,
            "commit_sha": head, "event_payload": payload, "status": "success"}

class FakeApi:

    def __init__(self, files=(), fail=False, statuses=(), head=HEAD, base=BASE, fail_statuses=False, runs=None,
                 head_after_files=None, compare=None, base_after_statuses=None):
        self.files, self.fail, self.urls = list(files), fail, []
        self.statuses, self.head, self.base, self.fail_statuses = list(statuses), head, base, fail_statuses
        self.runs, self.head_after_files = runs or {}, head_after_files   # (a push while the files are listed)
        self.compare = compare   # (the compare API's answer, when not the files as one commit's)
        self.base_after_statuses = base_after_statuses   # (main moves on while the statuses are read)

    def __call__(self, req, timeout=None):
        url = req.full_url
        self.urls.append(url)
        if (req.get_header("User-agent") or "Python-urllib").startswith("Python-urllib"):   # (as Cloudflare refuses it)
            raise urllib.error.HTTPError(url, 403, "Forbidden", None, None)
        if self.fail:
            raise OSError("no answer")
        if url == f"{SERVER}/api/v1/repos/{REPO}/pulls/7":
            return io.BytesIO(json.dumps({"head": {"sha": self.head}, "base": {"sha": self.base}}).encode())
        if "/compare/" in url:
            if self.head_after_files:
                self.head = self.head_after_files
            if self.compare is not None:
                return io.BytesIO(json.dumps(self.compare).encode())
            items = [{"filename": f, "status": "modified"} for f in self.files]
            return io.BytesIO(json.dumps({"total_commits": 1, "files": items, "commits": [
                {"sha": HEAD, "parents": [{"sha": BASE}], "files": items}]}).encode())
        if "/actions/runs?run_number=" in url:
            number = int(url.split("run_number=")[1].split("&")[0])
            found = self.runs.get(number, run_(number))
            return io.BytesIO(json.dumps({"total_count": int(found is not None),
                                          "workflow_runs": [found] if found else []}).encode())
        page = int(url.split("page=")[1].split("&")[0])
        limit = int(url.split("limit=")[1].split("&")[0])
        if "/pulls/7/files" in url:
            items = [{"filename": f} for f in self.files]
            if self.head_after_files:
                self.head = self.head_after_files
        elif f"/commits/{HEAD}/statuses" in url:
            if self.fail_statuses:
                raise OSError("no answer")
            if self.base_after_statuses:
                self.base = self.base_after_statuses
            items = self.statuses
        else:
            raise AssertionError(url)
        return io.BytesIO(json.dumps(items[(page - 1) * limit:page * limit]).encode())

class Run:
    def plan(self, *argv, api=None):
        api = api or FakeApi()
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "out")
            with mock.patch.object(changes.urllib.request, "urlopen", api), \
                    mock.patch.dict(os.environ, {"GITHUB_OUTPUT": out}), \
                    mock.patch("sys.stdout", io.StringIO()):
                self.assertEqual(changes.main(list(argv)), 0)
            with open(out, encoding="utf-8") as f:
                return dict(line.split("=", 1) for line in f.read().splitlines())

def pr(*extra, title="feat: a change", action="synchronize"):
    return ["--event", "pull_request", "--action", action, "--title", title, "--server", SERVER, "--repo", REPO,
            "--pr", "7", "--head-sha", HEAD, "--base-sha", BASE, "--run-number", "12", *extra]

class TierTests(unittest.TestCase, Run):
    def test_wip_is_fast_and_ready_is_full(self):
        for title in ("WIP: feat: a change", "[WIP] fix: a bug", "wip: fix: a bug", "WIP:[WIP] fix: a bug",
                      "  WIP: feat: leading spaces", "[wip] fix: a bug"):
            self.assertEqual(self.plan(*pr(title=title))["tier"], "fast", title)
        for title in ("feat: a change", "fix(vk): WIP: not a prefix"):
            self.assertEqual(self.plan(*pr(title=title))["tier"], "full", title)

    def test_a_push_to_main_is_main_and_saves(self):
        out = self.plan("--event", "push", "--ref", "refs/heads/main")
        self.assertEqual((out["tier"], out["save"]), ("main", "true"))
        self.assertEqual((out["code"], out["renderer"], out["fsr4"]), ("true", "true", "true"))
        self.assertEqual(self.plan("--event", "push", "--ref", "refs/heads/other")["save"], "false")

    def test_a_run_by_hand_takes_its_tier_and_never_saves(self):
        for tier in ("fast", "full", "main"):
            out = self.plan("--event", "workflow_dispatch", "--input-tier", tier, "--ref", "refs/heads/main")
            self.assertEqual((out["tier"], out["save"]), (tier, "false"))
        self.assertEqual(self.plan("--event", "workflow_dispatch")["tier"], "full")

    def test_a_pull_request_never_saves(self):
        self.assertEqual(self.plan(*pr())["save"], "false")

class FilesTests(unittest.TestCase, Run):
    def test_the_forge_answers_the_plan(self):
        # (the stand-in refuses Python's own client name, as the forge does: refused, the plan knows neither the pull
        # request nor its files, so it calls the run superseded and runs every job)
        out = self.plan(*pr(), api=FakeApi(files=["README.md"]))
        self.assertEqual((out["superseded"], out["code"]), ("false", "false"))

    def test_docs_only_skips_the_compiling_jobs(self):
        out = self.plan(*pr(), api=FakeApi(files=["docs/dev/x.md", "website/src/a.astro", "README.md"]))
        self.assertEqual((out["code"], out["renderer"], out["fsr4"]), ("false", "false", "false"))
        out = self.plan(*pr(), api=FakeApi(files=["docs/dev/reference/build-events.md"]))
        self.assertEqual(out["code"], "true")

    def test_the_renderer_and_fsr4(self):
        out = self.plan(*pr(), api=FakeApi(files=["gpu/vk/vk_draw.cpp"]))
        self.assertEqual((out["code"], out["renderer"], out["fsr4"]), ("true", "true", "false"))
        for f in ("gpu/vk/vk_fsr4.cpp", "gpu/vk/vk_fsr4.h", "gpu/vk/fsr4_models.cpp", "third_party/fidelityfx/x.h",
                  "tools.lock", "builder/crates/build-compile/src/plan.rs", ".forgejo/workflows/ci.yml"):
            self.assertTrue(changes.needs_fsr4([f]), f)
            self.assertTrue(changes.needs_renderer([f]), f)
        for f in ("gpu/vk/vk_fsr3.cpp", "host/hos_main.c", "docs/dev/reference/ci.md"):
            self.assertFalse(changes.needs_fsr4([f]), f)
        self.assertTrue(changes.needs_fsr4([]))   # (no file: unsure)

    def test_many_files_are_read_page_by_page(self):   # (the files alone: the pull request's list)
        files = ["docs/%d.md" % i for i in range(120)] + ["host/hos_main.c"]
        api = FakeApi(files=files)
        out = self.plan("--server", SERVER, "--repo", REPO, "--pr", "7", api=api)
        self.assertEqual((out["code"], out["renderer"]), ("true", "false"))
        self.assertEqual(sum("/pulls/7/files" in u for u in api.urls), 3)

    def test_a_pull_requests_files_come_from_compare_at_the_exact_commits(self):
        api = FakeApi(files=["docs/dev/x.md"])
        out = self.plan(*pr(), api=api)
        self.assertEqual((out["code"], out["renderer"], out["fsr4"]), ("false", "false", "false"))
        self.assertIn(f"{SERVER}/api/v1/repos/{REPO}/compare/{BASE}...{HEAD}", api.urls)
        self.assertFalse([u for u in api.urls if "/pulls/7/files" in u])   # (never the live list)
        one = {"filename": "docs/a.md", "status": "modified"}
        later = {"filename": "docs/b.md", "status": "renamed", "previous_filename": "host/old.c"}
        compare = {"total_commits": 2, "files": [one], "commits": [
            {"sha": "1" * 40, "parents": [{"sha": BASE}], "files": [{"filename": "gpu/vk/x.cpp"}]},
            {"sha": HEAD, "parents": [{"sha": "1" * 40}], "files": [later]}]}
        out = self.plan(*pr(), api=FakeApi(compare=compare))
        self.assertEqual((out["code"], out["renderer"]), ("true", "true"))

    def test_an_incomplete_compare_runs_everything(self):
        docs = [{"filename": "docs/a.md", "status": "modified"}]
        good = {"sha": HEAD, "parents": [{"sha": BASE}], "files": docs}
        for compare in ({"total_commits": 2, "files": docs, "commits": [good]},   # (truncated)
                        {"total_commits": 1, "files": docs,
                         "commits": [dict(good, parents=[{"sha": BASE}, {"sha": "e" * 40}])]},   # (a merge)
                        {"files": docs}, {"message": "not found"}):
            out = self.plan(*pr(), api=FakeApi(compare=compare))
            self.assertEqual((out["code"], out["renderer"], out["fsr4"]), ("true", "true", "true"), compare)

    def test_an_api_that_does_not_answer_runs_everything(self):
        out = self.plan(*pr(action="edited", title="feat: x"), api=FakeApi(fail=True))
        self.assertEqual((out["code"], out["renderer"], out["fsr4"], out["passthrough"], out["fast"]),
                         ("true", "true", "true", "false", "true"))

    def test_the_files_alone(self):
        out = self.plan("--server", SERVER, "--repo", REPO, "--pr", "7", api=FakeApi(files=["website/a.md"]))
        self.assertEqual(out, {"code": "false", "renderer": "false", "fsr4": "false"})

PASSED_ONCE = [status(10, "pending", id_=1), status(10, "success", context=FAST, id_=2), status(10, "success", id_=3),
               status(12, "pending", context=FAST, id_=4), status(12, "pending", id_=5)]

class PassThroughTests(unittest.TestCase, Run):
    def edited(self, marker="true", changes_=None, title="feat: a change", statuses=PASSED_ONCE, **api_kw):
        args = pr("--passed-marker", marker, action="edited", title=title)
        if changes_ is not None:
            args += ["--changes", json.dumps(changes_)]
        api = FakeApi(files=["host/hos_main.c"], statuses=statuses, **api_kw)
        return self.plan(*args, api=api), api

    def ran(self, out):
        return (out["passthrough"], out["passed_in"], out["fast"], out["fast_passed"]) == ("false", "", "true", "")

    def test_a_marker_passes_fast_and_full_through(self):
        out, api = self.edited()   # (pass, then edit)
        self.assertEqual((out["passthrough"], out["passed_in"]), ("true", changes.PASSED))
        self.assertEqual((out["fast"], out["fast_passed"]), ("false", changes.PASSED))
        self.assertEqual((out["tier"], out["superseded"]), ("full", "false"))
        self.assertTrue([u for u in api.urls if f"/commits/{HEAD}/statuses" in u])

    def test_a_newer_failure_runs_for_real(self):
        out, _ = self.edited(statuses=PASSED_ONCE + [status(11, "pending", id_=6), status(11, "failure", id_=7)])
        self.assertTrue(self.ran(out), out)
        out, _ = self.edited(statuses=[status(11, "failure", id_=7)] + PASSED_ONCE)
        self.assertTrue(self.ran(out), out)
        out, _ = self.edited(statuses=[status(9, "failure", id_=0)] + PASSED_ONCE)
        self.assertEqual(out["passthrough"], "true")

    def test_pending_cancelled_and_its_own_are_not_the_newest(self):
        later = [status(11, "pending", id_=6), status(11, "failure", "Has been cancelled", id_=7),
                 status(11, "failure", "Has been cancelled", context=FAST, id_=8), status(12, "failure", id_=9),
                 status(12, "failure", context=FAST, id_=10), status(14, "failure", context="CI / Full (push)", id_=11),
                 status(14, "failure", context="CI / Fast (push)", id_=12)]
        self.assertEqual(self.edited(statuses=PASSED_ONCE + later)[0]["passthrough"], "true")

    def test_a_newer_fast_failure_runs_for_real(self):
        out, _ = self.edited(statuses=PASSED_ONCE + [status(11, "failure", context=FAST, id_=6),
                                                     status(11, "success", id_=7)])
        self.assertTrue(self.ran(out), out)

    def test_another_pull_requests_runs_on_the_head_are_not_ours(self):
        for state in ("success", "failure"):
            newer = [status(11, state, context=FAST, id_=6), status(11, state, id_=7)]
            out, api = self.edited(statuses=PASSED_ONCE + newer, runs={11: run_(11, pr=8)})
            self.assertEqual(out["passthrough"], "true", state)
            self.assertTrue([u for u in api.urls if "run_number=11" in u])
        only = [status(11, "success", context=FAST, id_=6), status(11, "success", id_=7)]
        self.assertTrue(self.ran(self.edited(statuses=only, runs={11: run_(11, pr=8)})[0]))

    def test_this_pull_requests_newer_failure_blocks(self):
        out, _ = self.edited(statuses=PASSED_ONCE + [status(11, "failure", id_=7)], runs={11: run_(11)})
        self.assertTrue(self.ran(out), out)

    def test_another_base_head_workflow_or_event_does_not_count(self):
        for other in (run_(10, base="d" * 40), run_(10, head="c" * 40), run_(10, workflow="website.yml"),
                      run_(10, event="push")):
            self.assertTrue(self.ran(self.edited(runs={10: other})[0]), other)

    def test_an_unresolvable_run_runs_for_real(self):
        for runs in ({10: None}, {10: run_(10, payload="{not json")}):
            self.assertTrue(self.ran(self.edited(runs=runs)[0]), runs)
        bare = [dict(st, target_url="https://elsewhere.example/x") for st in PASSED_ONCE]
        self.assertTrue(self.ran(self.edited(statuses=bare)[0]))

    def test_the_runs_are_asked_by_number_once_each(self):
        _, api = self.edited()
        asked = [u for u in api.urls if "/actions/runs?" in u]
        self.assertEqual(asked, [f"{SERVER}/api/v1/repos/{REPO}/actions/runs?run_number=10&limit=50"])

    def test_a_skipped_full_is_no_pass(self):
        out, _ = self.edited(statuses=PASSED_ONCE + [status(11, "success", "Has been skipped", id_=6)])
        self.assertTrue(self.ran(out), out)

    def test_both_are_needed(self):
        for context in (FAST, FULL):
            only = [st for st in PASSED_ONCE if st["context"] == context]
            self.assertTrue(self.ran(self.edited(statuses=only)[0]), context)

    def test_no_status_or_no_answer_runs_for_real(self):
        for kw in ({"statuses": []}, {"statuses": [status(12, "pending")]}, {"fail_statuses": True}):
            out, _ = self.edited(**kw)
            self.assertTrue(self.ran(out), (kw, out))
        out = self.plan(*pr("--passed-marker", "true", action="edited"), api=FakeApi(fail=True))
        self.assertTrue(self.ran(out), out)

    def test_statuses_are_read_page_by_page(self):
        many = [status(10, "pending", context="other", id_=i) for i in range(1, 120)]
        out, api = self.edited(statuses=many + [status(11, "success", context=FAST, id_=500),
                                                status(11, "success", id_=501)])
        self.assertEqual(out["passthrough"], "true")
        self.assertEqual(sum("/statuses" in u for u in api.urls), 3)

    def test_the_statuses_share_the_deadline(self):
        clock = [0.0]
        with mock.patch.object(changes.time, "monotonic", lambda: clock[0]):
            def slow(req, timeout=None):
                clock[0] += changes.PLAN_SECONDS   # (the file list takes all of it)
                return FakeApi(files=["host/x.c"], statuses=PASSED_ONCE)(req, timeout)
            out = self.plan(*pr("--passed-marker", "true", action="edited"), api=slow)
        self.assertTrue(self.ran(out), out)

    def test_no_marker_runs_for_real(self):
        for out, api in (self.edited("false"), (self.plan(*pr(action="edited")), None)):   # (said, and not said)
            self.assertTrue(self.ran(out), out)
            self.assertFalse(api and [u for u in api.urls if "/statuses" in u])   # (a miss asks for no status)

    def test_only_an_edit_passes_through(self):
        for action in ("synchronize", "opened", "reopened"):
            out = self.plan(*pr("--passed-marker", "true", action=action))
            self.assertEqual((out["passthrough"], out["fast"]), ("false", "true"), action)

    def test_a_base_change_runs_for_real(self):
        for changes_ in ({"ref": {"from": "old"}}, {"base": {"ref": {"from": "old"}}}):
            out, _ = self.edited(changes_=changes_)
            self.assertEqual((out["passthrough"], out["fast"]), ("false", "true"), changes_)
        self.assertEqual(self.edited(changes_={"body": {"from": "old"}})[0]["passthrough"], "true")
        self.assertEqual(self.edited(changes_="not json")[0]["passthrough"], "true")   # (a string: no base said)
        out = self.plan(*pr("--passed-marker", "true", "--changes", "{not json", action="edited"))
        self.assertEqual(out["passthrough"], "false")   # (JSON that doesn't parse: unsure, so a base change)

    def test_a_wip_edit_passes_fast_alone(self):
        out, _ = self.edited(title="WIP: feat: x")
        self.assertEqual((out["tier"], out["passthrough"], out["fast"]), ("fast", "false", "false"))

    def test_other_events_never_pass_through(self):
        out = self.plan("--event", "workflow_dispatch", "--action", "edited", "--passed-marker", "true")
        self.assertEqual((out["passthrough"], out["fast"]), ("false", "true"))

    def test_the_marker_is_true_or_false(self):
        with mock.patch("sys.stderr", io.StringIO()), self.assertRaises(SystemExit):
            changes.main(pr("--passed-marker", "yes", action="edited"))

    def test_the_removed_modes_are_gone(self):
        for flag in ("--wait", "--recheck", "--sha", "--run", "--workflow"):
            with mock.patch("sys.stderr", io.StringIO()), self.assertRaises(SystemExit):
                changes.main([flag, "x", "--event", "push"])

class SupersededTests(unittest.TestCase, Run):
    def test_a_run_at_the_pull_requests_head_and_base_is_not_superseded(self):
        api = FakeApi(files=["host/x.c"])
        self.assertEqual(self.plan(*pr(), api=api)["superseded"], "false")
        self.assertTrue(api.urls[-1].endswith("/pulls/7"), api.urls)

    def test_a_moved_head_or_base_is_superseded(self):
        for kw in ({"head": "c" * 40}, {"base": "d" * 40}):
            out = self.plan(*pr(), api=FakeApi(files=["host/x.c"], **kw))
            self.assertEqual((out["superseded"], out["tier"]), ("true", "full"), kw)
            self.assertEqual(out["code"], "true")   # (its checks still run)

    def test_a_superseded_run_skips_nothing_by_its_files(self):
        for kw in ({"head": "c" * 40}, {"base": "d" * 40}, {}):
            api = FakeApi(files=["docs/dev/x.md"], **kw)
            out = self.plan(*pr(*(["--head-sha", ""] if not kw else [])), api=api)
            self.assertEqual((out["superseded"], out["code"], out["renderer"], out["fsr4"], out["save"]),
                             ("true", "true", "true", "true", "false"), kw)
        out = self.plan(*pr(), api=FakeApi(files=["docs/dev/x.md"]))
        self.assertEqual((out["superseded"], out["code"], out["renderer"], out["fsr4"]),
                         ("false", "false", "false", "false"))

    def test_unsure_is_superseded(self):
        self.assertEqual(self.plan(*pr(), api=FakeApi(fail=True))["superseded"], "true")
        argv = [a for a in pr() if a not in ("--head-sha", HEAD)]
        self.assertEqual(self.plan(*argv, api=FakeApi())["superseded"], "true")

    def test_the_live_head_and_base_are_read_before_and_after_the_files(self):
        api = FakeApi(files=["host/x.c"])
        self.plan(*pr(), api=api)
        kinds = ["pr" if u.endswith("/pulls/7") else "files" if "/files" in u else "other" for u in api.urls]
        self.assertEqual((kinds[0], kinds[-1], kinds.count("pr")), ("pr", "pr", 2), api.urls)

    def test_a_head_moved_during_the_file_list_is_superseded(self):
        api = FakeApi(files=["docs/dev/x.md"], statuses=PASSED_ONCE, head_after_files="c" * 40)
        out = self.plan(*pr("--passed-marker", "true", action="edited"), api=api)
        self.assertEqual((out["superseded"], out["passthrough"], out["fast"], out["code"], out["renderer"],
                          out["fsr4"]), ("true", "false", "true", "true", "true", "true"))
        self.assertFalse([u for u in api.urls if "/statuses" in u])

    def test_a_base_advanced_during_the_status_lookup_runs_for_real(self):
        api = FakeApi(files=["docs/dev/x.md"], statuses=PASSED_ONCE, base_after_statuses="d" * 40)
        out = self.plan(*pr("--passed-marker", "true", action="edited"), api=api)
        self.assertEqual((out["superseded"], out["passthrough"], out["fast"], out["code"], out["renderer"]),
                         ("true", "false", "true", "true", "true"))
        self.assertTrue(api.urls[-1].endswith("/pulls/7"), api.urls)   # (read again after the statuses and runs)
        api = FakeApi(files=["docs/dev/x.md"], statuses=PASSED_ONCE)
        self.assertEqual(self.plan(*pr("--passed-marker", "true", action="edited"), api=api)["passthrough"], "true")
        self.assertEqual(sum(u.endswith("/pulls/7") for u in api.urls), 3)

    def test_a_base_advanced_since_the_edit_runs_for_real(self):
        for title in ("feat: x", "WIP: feat: x"):
            api = FakeApi(files=["host/x.c"], statuses=PASSED_ONCE, base="d" * 40)
            out = self.plan(*pr("--passed-marker", "true", action="edited", title=title), api=api)
            self.assertEqual((out["superseded"], out["passthrough"], out["fast"], out["fast_passed"]),
                             ("true", "false", "true", ""), title)
            self.assertFalse([u for u in api.urls if "/statuses" in u or "run_number" in u], title)

    def test_a_wip_run_asks_nothing(self):
        api = FakeApi()
        self.assertEqual(self.plan(*pr(title="WIP: x"), api=api)["superseded"], "false")
        self.assertFalse([u for u in api.urls if u.endswith("/pulls/7")])

class WorkflowMarkerTests(unittest.TestCase):

    def setUp(self):
        self.text = (ROOT / ".forgejo" / "workflows" / "ci.yml").read_text(encoding="utf-8")

    def test_restore_and_save_the_same_exact_key(self):
        key = ("key: full-passed-${{ github.event.pull_request.number }}-${{ github.event.pull_request.head.sha }}"
               "-${{ github.event.pull_request.base.sha }}")
        self.assertEqual(self.text.count(key), 2)
        self.assertNotIn("restore-keys", self.text.split("id: marker", 1)[1].split("- name:", 1)[0])
        self.assertIn("PASSED_MARKER: ${{ steps.marker.outputs.cache-hit == 'true' }}", self.text)
        self.assertEqual(self.text.count("path: full-passed\n"), 2)

    def test_the_marker_is_saved_only_after_a_full_pass(self):
        save = self.text.split("- name: Save the pass marker", 1)[1].split("uses:", 1)[0]
        for cond in ("success()", "github.event_name == 'pull_request'", "needs.plan.outputs.tier == 'full'",
                     "needs.plan.outputs.passthrough != 'true'", "needs.plan.outputs.fast == 'true'",
                     "needs.fast.result == 'success'", "needs.plan.outputs.superseded == 'false'"):
            self.assertIn(cond, save)

    def test_the_plan_hands_the_events_head_base_and_run(self):
        for part in ("HEAD_SHA: ${{ github.event.pull_request.head.sha }}",
                     "BASE_SHA: ${{ github.event.pull_request.base.sha }}", "RUN_NUMBER: ${{ github.run_number }}",
                     '--head-sha "$HEAD_SHA" --base-sha "$BASE_SHA"', '--run-number "$RUN_NUMBER"',
                     "superseded: ${{ steps.plan.outputs.superseded }}", "save=false superseded=true"):
            self.assertIn(part, self.text)

class WorkflowConcurrencyTests(unittest.TestCase, Run):

    def setUp(self):
        self.text = (ROOT / ".forgejo" / "workflows" / "ci.yml").read_text(encoding="utf-8")

    def test_one_group_per_pull_request(self):
        self.assertEqual(self.text.count("concurrency:"), 1)   # (no job of its own)
        block = self.text.split("\nconcurrency:\n", 1)[1].split("\n\n", 1)[0]
        group = block.split("group:", 1)[1].split("\n", 1)[0].strip()
        self.assertIn("github.event.pull_request.number", group)
        for split in ("action", "changes", "edited", "head", "sha", "title", "run_id", "run_number"):
            self.assertNotIn(split, group)
        cancel = block.split("cancel-in-progress:", 1)[1].split("\n", 1)[0].strip()
        self.assertEqual(cancel,
                         "${{ github.event_name == 'pull_request' && github.event.action != 'edited' }}")

    def test_the_workflow_reads_changes_only_for_the_plan(self):
        uses = [line.strip() for line in self.text.splitlines() if "github.event.changes" in line]
        self.assertEqual(uses, ["CHANGES: ${{ toJSON(github.event.changes) }}"])
        self.assertEqual(self.text.count("$CHANGES"), 1)   # (handed to ci_changes.py alone)

    def test_an_edits_plan_reads_only_the_base_of_its_changes(self):
        base = self.plan(*pr("--passed-marker", "true", action="edited"), api=FakeApi(statuses=PASSED_ONCE))
        for other in ({}, {"title": {"from": "WIP: x"}}, {"body": {"from": "old"}},
                      {"title": {"from": "a"}, "body": {"from": "b"}, "labels": []}):
            out = self.plan(*pr("--passed-marker", "true", "--changes", json.dumps(other), action="edited"),
                            api=FakeApi(statuses=PASSED_ONCE))
            self.assertEqual(out, base, other)
        for moved in ({"ref": {"from": "old"}}, {"base": {"ref": {"from": "old"}}}):
            out = self.plan(*pr("--passed-marker", "true", "--changes", json.dumps(moved), action="edited"),
                            api=FakeApi(statuses=PASSED_ONCE))
            self.assertEqual(out["passthrough"], "false", moved)

class WipTests(unittest.TestCase):
    def test_wip_is_check_pr_descriptions(self):
        sys.path.insert(0, str(ROOT / "scripts"))
        try:
            import check_pr_description
        finally:
            sys.path.pop(0)
        self.assertIs(changes.is_draft.__module__, check_pr_description.is_draft.__module__)

class WorkflowCargoCacheTests(unittest.TestCase):

    def setUp(self):
        self.text = (ROOT / ".forgejo" / "workflows" / "ci.yml").read_text(encoding="utf-8")

    def test_an_entry_per_lock_replaced_by_each_save(self):
        # (no commit in the key: forgejo-runner's cache server takes a save to a key it has and its gc keeps the newest
        # of each key, so a runner holds one entry per name, Rust and lock, not one per push to main)
        self.assertNotRegex(self.text, r"key: cargo-.*github\.sha")
        keys = re.findall(r"key: (cargo-[\w-]+?)-\$\{\{ needs\.plan\.outputs\.rust \}\}-(.*)", self.text)
        self.assertTrue(keys)
        for name, rest in keys:
            self.assertEqual(rest, "${{ hashFiles('Cargo.lock') }}", name)
        for name in {n for n, _ in keys}:
            prefix = "%s-${{ needs.plan.outputs.rust }}-" % name
            self.assertIn("restore-keys: |\n            %s\n" % prefix, self.text, name)
        # (a pull request's own entry, on a runner that had none of main's: per Rust and lock too, and restored after
        # the shared prefix, main's build first)
        pr = "cargo-dev-pr${{ github.event.pull_request.number }}-${{ needs.plan.outputs.rust }}-"
        self.assertIn("key: %s${{ hashFiles('Cargo.lock') }}\n" % pr, self.text)
        self.assertNotRegex(self.text, r"key: cargo-dev-pr.*github\.sha")
        shared = "cargo-dev-${{ needs.plan.outputs.rust }}-"
        self.assertIn("            %s\n            %s\n" % (shared, pr), self.text)
        self.assertEqual(self.text.count(pr), self.text.count("            %s\n            %s\n" % (shared, pr)) + 1)
        # (so a save may not wait for a miss: the exact key hits on every run after the first, and the entry would stay
        # the first one saved. quick's clippy save is left to its own pull request)
        for st in self.saves(self.text):
            if "key: cargo-clippy-" not in st and "key: cargo-registry-" not in st:
                self.assertNotIn("cache-hit", st.split("uses:")[0])

    def saves(self, text):
        return [st for st in re.split(r"\n      - ", text) if "cache/save@" in st and "key: cargo-" in st]

    def test_written_only_on_main(self):
        saves = self.saves(self.text)
        self.assertGreaterEqual(len(saves), 4)   # (clippy, release-builder, dev, rust-release)
        for st in saves:
            # (a pull request writes only its own cargo-dev-pr<N>- entry, which main never restores)
            if "github.event_name == 'pull_request'" in st:
                self.assertIn("if: ${{ success() && github.event_name == 'pull_request' && matrix.part == 1 && steps.cargo-cache.outputs.cache-matched-key == '' }}", st)
                self.assertIn("key: cargo-dev-pr${{ github.event.pull_request.number }}-", st)
            else:
                self.assertIn("needs.plan.outputs.save == 'true'", st)
        for restore in re.findall(r"restore-keys: \|\n((?:            .*\n)+)", self.text):
            self.assertNotRegex(restore.split("cargo-dev-pr")[0], r"cargo-dev-pr", "main's keys come first")

    def test_one_cache_of_the_workspaces_dev_builds(self):
        self.assertNotIn("cargo-build-", self.text)
        self.assertNotIn("cargo-rust-${{", self.text)
        self.assertNotIn("cargo-quick-", self.text)
        jobs = dict(re.findall(r"(?ms)^  ([\w-]+):\n(.*?)(?=^  [\w-]+:\n|\Z)", self.text))
        for job in ("build", "rust", "windows-compile", "tests-cpp", "tests-py"):
            self.assertIn("key: cargo-dev-", jobs[job], job)
        self.assertEqual([j for j, body in jobs.items() if any("key: cargo-dev-" in st for st in self.saves(body))],
                         ["rust"])


class WorkflowTestProgramsTests(unittest.TestCase):
    """The tests job starts with the plan, not after the build job: it builds the checks' programs itself, once, from
    its own checkout (scripts/ci_test_programs.sh), and main's rust job builds the same for the cargo cache"""

    def setUp(self):
        self.text = (ROOT / ".forgejo" / "workflows" / "ci.yml").read_text(encoding="utf-8")
        self.jobs = dict(re.findall(r"(?ms)^  ([\w-]+):\n(.*?)(?=^  [\w-]+:\n|\Z)", self.text))
        self.script = (ROOT / "scripts" / "ci_test_programs.sh").read_text(encoding="utf-8")

    def test_tests_needs_only_the_plan(self):
        self.assertNotIn("tests", self.jobs)   # (two jobs, a part of tests/test.py each)
        for job, part in (("tests-cpp", "cpp"), ("tests-py", "py")):
            tests = self.jobs[job]
            self.assertIn("\n    needs: plan\n", tests)
            self.assertNotIn("build-${{ github.sha }}", tests)
            self.assertNotIn("ci_build_artifact.sh", tests)
            steps = re.findall(r"\n      - name: (.*)", tests)
            order = [next(i for i, st in enumerate(steps) if st.startswith(n)) for n in
                     ("Restore the workspace's cargo cache", "The generated shaders", "The checks' programs", "Every check")]
            self.assertEqual(order, sorted(order), steps)
            self.assertIn("run: scripts/ci_test_programs.sh --github-env %s\n" % part, tests)
            self.assertIn("python3 -I -B tests/test.py %s --strict" % part, tests)
            self.assertIn("name: %s-logs-${{ github.sha }}" % job, tests)
        # (each with only its own: ccache and repo-checks for C/C++, the lifter semantics check's modules for Python)
        cpp, py = self.jobs["tests-cpp"], self.jobs["tests-py"]
        for n in ("CCACHE_DIR", "ccache -z", "cargo test -p repo-checks", "--junit"):
            self.assertIn(n, cpp)
            self.assertNotIn(n, py)
        self.assertIn("lifter-semantics", py)
        self.assertNotIn("lifter-semantics", cpp)

    def test_main_caches_what_the_tests_build(self):
        step = next(st for st in re.split(r"\n      - ", self.jobs["rust"]) if "for the cache" in st)
        self.assertIn("run: scripts/ci_test_programs.sh\n", step + "\n")
        self.assertIn("needs.plan.outputs.save == 'true'", step)

    def test_full_still_waits_for_build_and_tests(self):
        needs = re.search(r"\n    needs: \[(.*)\]", self.jobs["full"]).group(1).split(", ")
        for job in ("build", "rust", "tests-cpp", "tests-py", "renderer", "tests-extra"):
            self.assertIn(job, needs)
        for job in ("rust", "tests-cpp", "tests-py"):   # (and each counts in its summary)
            self.assertIn("%s=${{ needs.%s.result }}=" % (job, job), self.jobs["full"])

    def test_every_variable_is_read_by_its_check(self):
        readers = {
            "LONGSHOT_BUILDER": "tests/py/test_lifter_semantics.py",
            "LONGSHOT_RECORD_CHILD": "host/tests/crash/record.cpp",
            "LONGSHOT_BUILD_CORE_EXAMPLES": "tests/py/test_builder_integration.py",
            "LONGSHOT_RESHADE_PREPROCESSOR": "scripts/reshade/check_fx.py",
        }
        for var, reader in readers.items():
            self.assertIn('"%s=$PWD/' % var, self.script, var)
            self.assertIn(var, (ROOT / reader).read_text(encoding="utf-8"), reader)
        # (build-core's examples as test_builder_integration builds them itself, every profile it reads)
        self.assertIn("--example files_serve_linux --example files_client_linux", self.script)
        self.assertIn("--profile game --example files_client_linux", self.script)
        self.assertIn("--release --example reshade_preprocessor --target-dir target/checks", self.script)


class CiImageTagTests(unittest.TestCase):
    """An image's tag hashes mise.toml's [tools] table, not the whole file: a task's edit keeps main's image, a pin's
    change (the Rust's among them) makes a new one"""

    def tag(self, mise):
        import shutil
        from tests.py.support import run_bash, tmpdir
        d = tmpdir(self)
        inputs = run_bash(ROOT / "scripts/linux/ci_image.sh", "inputs").stdout.split()
        for f in inputs:
            (d / f).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(ROOT / f, d / f)
        (d / "mise.toml").write_text(mise, encoding="utf-8")
        return run_bash(d / "scripts/linux/ci_image.sh", "tag", "checks").stdout.strip()

    def test_tasks_do_not_change_the_tag(self):
        mise = (ROOT / "mise.toml").read_text(encoding="utf-8")
        self.assertIn("\n[tools]\n", mise)
        base = self.tag(mise)
        self.assertRegex(base, r"^[0-9a-f]{16}$")
        self.assertEqual(self.tag(mise.replace("\n[tasks.rust]\n", "\n[tasks.rust]\n# (a comment)\n", 1)), base)
        self.assertEqual(self.tag(mise + "\n[tasks.new]\nrun = 'true'\n"), base)
        rust = re.search(r'^rust = \{ version = "([0-9.]+)"', mise, re.M)
        self.assertTrue(rust)
        self.assertNotEqual(self.tag(mise.replace(rust.group(0), rust.group(0).replace(rust.group(1), "0.0.1"))), base)
        self.assertNotEqual(self.tag(mise.replace("\n[tools]\n", "\n[tools]\nnew-tool = \"1\"\n", 1)), base)
