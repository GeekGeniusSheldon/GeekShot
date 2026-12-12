# CI's shared build cache (scripts/ci_cache.sh, docs/dev/reference/ci.md, The shared build cache): only ci.yml's checks
# use it, nothing that ships; only a push to main asks to write; the script sets nothing without a token.
from tests.py.support import ROOT
import os
import re
import subprocess
import tempfile
import unittest

WORKFLOWS = ROOT / ".forgejo" / "workflows"
SCRIPT = ROOT / "scripts" / "ci_cache.sh"
SHARED = re.compile(r"RUSTC_WRAPPER|CCACHE_REMOTE_STORAGE|SCCACHE_|ci_cache\.sh|ci-cache\.magicbean\.dev")


def jobs(text):
    """Each top-level job of a workflow's text: name -> its lines."""
    out, name = {}, None
    in_jobs = False
    for line in text.splitlines():
        if line == "jobs:":
            in_jobs = True
            continue
        if in_jobs:
            m = re.match(r"^  ([A-Za-z0-9_-]+):\s*$", line)
            if m:
                name = m.group(1)
                out[name] = []
            elif name and (line.startswith("   ") or not line.strip() or line.lstrip().startswith("#")):
                out[name].append(line)
            elif line and not line.startswith(" "):
                in_jobs = False
    return out


class Workflows(unittest.TestCase):
    def test_nothing_but_ci_uses_the_shared_cache(self):
        for path in sorted(WORKFLOWS.glob("*.yml")):
            if path.name == "ci.yml":
                continue
            with self.subTest(path.name):
                self.assertIsNone(SHARED.search(path.read_text()), f"{path.name} reaches the shared build cache")

    def test_ci_jobs_that_set_it_up_have_their_job_token(self):
        for name, lines in jobs((WORKFLOWS / "ci.yml").read_text()).items():
            body = "\n".join(lines)
            if "ci_cache.sh setup" in body:
                with self.subTest(name):
                    self.assertIn("enable-openid-connect: true", body)
                    # (only a push to main writes: a pull request's run asks for no job token)
                    self.assertIn("CI_CACHE_WRITE: ${{ github.event_name == 'push' && github.ref == 'refs/heads/main' }}", body)

    def test_ci_never_sets_the_wrapper_itself(self):
        # (RUSTC_WRAPPER and the remote storage come from ci_cache.sh only, so no token means none)
        text = (WORKFLOWS / "ci.yml").read_text()
        self.assertNotRegex(text, r"RUSTC_WRAPPER|CCACHE_REMOTE_STORAGE|SCCACHE_WEBDAV")


class Script(unittest.TestCase):
    def run_setup(self, env):
        with tempfile.TemporaryDirectory() as tmp:
            genv, gpath = os.path.join(tmp, "env"), os.path.join(tmp, "path")
            open(genv, "w").close()
            open(gpath, "w").close()
            base = {"PATH": os.environ["PATH"], "RUNNER_TEMP": tmp, "GITHUB_ENV": genv, "GITHUB_PATH": gpath}
            r = subprocess.run(["bash", str(SCRIPT), "setup", "ccache", "sccache"], env={**base, **env},
                               capture_output=True, text=True, timeout=60)
            return r, open(genv).read(), open(gpath).read()

    def test_no_token_sets_nothing_and_succeeds(self):
        r, genv, gpath = self.run_setup({"CI_CACHE_WRITE": "false"})
        self.assertEqual(r.returncode, 0)
        self.assertEqual((genv, gpath), ("", ""))
        self.assertIn("not used", r.stdout)

    def test_stats_without_sccache_is_quiet(self):
        r = subprocess.run(["bash", str(SCRIPT), "stats"], env={"PATH": os.environ["PATH"]}, capture_output=True,
                           text=True, timeout=30)
        self.assertEqual((r.returncode, r.stdout), (0, ""))


if __name__ == "__main__":
    unittest.main()
