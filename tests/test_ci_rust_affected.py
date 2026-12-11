"""scripts/ci_rust_affected.py, the rust job of a ready pull request (.forgejo/workflows/ci.yml): a changed file's
package and every package that depends on it, the packages that name a file that is not Rust, the whole workspace for
what every crate builds with or a file it can't place; and ci.yml's side: main tests every package, modtool apart, the
packages a filterset over the whole workspace's build. cargo is a stand-in: its metadata is made up here.

    python -I -B tests/test_ci_rust_affected.py
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts" / "ci_rust_affected.py"
CI = ROOT / ".forgejo" / "workflows" / "ci.yml"
sys.path.insert(0, str(ROOT / "scripts"))
import ci_rust_affected as ra  # noqa: E402

# (name: (folder, its dependencies (any kind), a member of the workspace))
PACKAGES = {
    "a64": ("builder/crates/a64", [], True),
    "lift": ("builder/crates/lift", ["a64"], True),
    "longshot-builder": ("builder/crates/longshot-builder", ["lift", "release"], True),
    "release": ("builder/crates/release", [], True),
    "guest": ("game/crates/guest", [], True),
    "api": ("game/crates/api", ["guest", "renhdrum"], True),
    "modtool": ("game/crates/modtool", ["api"], True),
    "cloth": ("game/crates/cloth", [], True),
    "longshot-game": ("game/crates/longshot-game", ["api", "cloth"], True),
    "renhdrum": ("game/crates/renhdrum", [], False),   # (a path dependency, not a member)
    "nested": ("game/crates/api/nested", [], True),    # (a package inside another's folder)
}


def metadata(root):
    ids = {n: "path+file://%s/%s#%s@0.1.0" % (root, d, n) for n, (d, _, _) in PACKAGES.items()}
    packages = [{"id": ids[n], "name": n, "source": None, "manifest_path": "%s/%s/Cargo.toml" % (root, d)}
                for n, (d, _, _) in PACKAGES.items()]
    packages.append({"id": "registry+serde", "name": "serde", "source": "registry+https://crates.io",
                     "manifest_path": "/registry/serde/Cargo.toml"})
    nodes = [{"id": ids[n], "deps": [{"pkg": ids[d]} for d in deps] + [{"pkg": "registry+serde"}]}
             for n, (_, deps, _) in PACKAGES.items()]
    return {"packages": packages, "workspace_members": [ids[n] for n, (_, _, m) in PACKAGES.items() if m],
            "resolve": {"nodes": nodes}}


class Affected(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="ci-rust-affected-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        for d, _, _ in PACKAGES.values():
            (self.root / d / "src").mkdir(parents=True, exist_ok=True)
            (self.root / d / "Cargo.toml").write_text("[package]\n", encoding="utf-8")
            (self.root / d / "src" / "lib.rs").write_text("pub fn f() {}\n", encoding="utf-8")
        # (release's include_str! of a script's file, modtool's read of the docs' examples, longshot-game's test fixture)
        (self.root / "builder/crates/release/src/trust.rs").write_text(
            'const K: &str = include_str!("../../../../scripts/release_keys.json");\n', encoding="utf-8")
        (self.root / "game/crates/modtool/src/init.rs").write_text(
            'let examples = root.join("../../../docs/modding/examples");\n', encoding="utf-8")
        (self.root / "game/crates/longshot-game/src/av.rs").write_text(
            '// see the docs/dev notes\nconst F: &str = "tests/fixtures/av1-4.webm";\n', encoding="utf-8")
        self.ws = ra.Workspace(metadata(self.root), self.root)

    def pick(self, *files):
        whole, members, _ = ra.affected(self.ws, list(files))
        return whole, members

    def test_a_crate_and_what_depends_on_it(self):
        self.assertEqual(self.pick("builder/crates/a64/src/lib.rs"), (False, {"a64", "lift", "longshot-builder"}))
        self.assertEqual(self.pick("builder/crates/longshot-builder/src/main.rs"), (False, {"longshot-builder"}))
        self.assertEqual(self.pick("game/crates/guest/src/lib.rs"),
                         (False, {"guest", "api", "modtool", "longshot-game"}))

    def test_the_deepest_folder_owns_a_file(self):
        self.assertEqual(self.pick("game/crates/api/nested/src/lib.rs"), (False, {"nested"}))
        self.assertEqual(self.pick("game/crates/api/src/lib.rs"), (False, {"api", "modtool", "longshot-game"}))

    def test_a_path_dependency_that_is_no_member(self):
        # (renhdrum is tested by nobody itself; its users are)
        self.assertEqual(self.pick("game/crates/renhdrum/src/lib.rs"), (False, {"api", "modtool", "longshot-game"}))

    def test_what_every_crate_builds_with_is_the_whole_workspace(self):
        members = {n for n, (_, _, m) in PACKAGES.items() if m}
        for f in ("Cargo.lock", "Cargo.toml", ".cargo/config.toml", "mise.toml", "rust-toolchain.toml", "tools.lock",
                  ".forgejo/workflows/ci.yml", "scripts/ci_rust_affected.py", "scripts/linux/ci_setup.sh",
                  ".config/nextest.toml"):
            self.assertEqual(self.pick("game/crates/cloth/src/lib.rs", f), (True, members), f)

    def test_a_file_in_no_package_outside_the_soft_places_is_the_whole_workspace(self):
        for f in ("gpu/vk/vk_main.c", "host/posix/main.c", "assets/longshot.png", "third_party/zstd/lib.c",
                  "game/game.h"):
            self.assertTrue(self.pick(f)[0], f)

    def test_docs_tests_and_scripts_affect_only_who_names_them(self):
        self.assertEqual(self.pick("docs/dev/reference/ci.md", "website/index.html", "tests/test_x.py", "README.md",
                                   ".forgejo/workflows/pr-description.yml", "scripts/dev.py"), (False, set()))
        self.assertEqual(self.pick("scripts/release_keys.json"), (False, {"release", "longshot-builder"}))
        self.assertEqual(self.pick("docs/modding/examples/hello/mod.toml"), (False, {"modtool"}))
        self.assertEqual(self.pick("tests/fixtures/av1-4.webm"), (False, {"longshot-game"}))

    def test_a_rust_file_another_package_compiles_as_its_own(self):
        # (build-core's examples take longshot-game's builder_link/files.rs by #[path]; release include!s a .rs)
        (self.root / "builder/crates/a64/src/client.rs").write_text(
            '#[path = "../../../../game/crates/cloth/src/simd.rs"]\nmod simd;\n', encoding="utf-8")
        (self.root / "builder/crates/release/src/gen.rs").write_text(
            'include!(concat!(env!("CARGO_MANIFEST_DIR"), "/../../../game/crates/guest/src/table.rs"));\n',
            encoding="utf-8")
        self.ws = ra.Workspace(metadata(self.root), self.root)
        self.assertEqual(self.pick("game/crates/cloth/src/simd.rs"),
                         (False, {"cloth", "longshot-game", "a64", "lift", "longshot-builder"}))
        self.assertEqual(self.pick("game/crates/guest/src/table.rs"),
                         (False, {"guest", "api", "modtool", "longshot-game", "release", "longshot-builder"}))
        # (a file name in a comment or a plain string is no compile)
        self.assertEqual(self.pick("game/crates/cloth/src/lib.rs"), (False, {"cloth", "longshot-game"}))

    def test_a_folder_named_in_a_comment_is_no_read(self):
        # ("docs/dev notes" in a comment: no string ends at the folder)
        self.assertEqual(self.pick("docs/dev/setup.md"), (False, set()))

    def test_no_files_known_is_the_whole_workspace(self):
        self.assertTrue(self.pick()[0])

    def test_the_outputs(self):
        out = ra.outputs(False, {"modtool", "api", "cloth"})
        self.assertEqual(out, {"whole": "false", "packages": "api cloth", "modtool": "true", "cloth": "true",
                               "filter": "package(=api) | package(=cloth)"})
        self.assertEqual(ra.outputs(False, set())["filter"], "")

    def test_the_command_line(self):
        (self.root / "meta.json").write_text(json.dumps(metadata(self.root)), encoding="utf-8")
        (self.root / "files").write_text("builder/crates/a64/src/lib.rs\ndocs/x.md\n", encoding="utf-8")
        gh = self.root / "gh"
        env = dict(os.environ, GITHUB_OUTPUT=str(gh))
        r = subprocess.run([sys.executable, "-I", str(SCRIPT), "--metadata", str(self.root / "meta.json"), "--root",
                            str(self.root), "--files-from", str(self.root / "files")], capture_output=True, text=True,
                           env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = gh.read_text().splitlines()
        self.assertIn("whole=false", lines)
        self.assertIn("packages=a64 lift longshot-builder", lines)
        self.assertIn("modtool=false", lines)
        # (NUL-separated, as git diff -z writes them: a renamed file's both paths, a name as it is)
        (self.root / "files").write_text("docs/x.md\0game/crates/cloth/src/lib.rs\0docs/caf\u00e9 notes.md\0"
                                         "docs/two\nlines\u2028.md\0", encoding="utf-8")
        gh.unlink()
        r = subprocess.run([sys.executable, "-I", str(SCRIPT), "--metadata", str(self.root / "meta.json"), "--root",
                            str(self.root), "--files-from", str(self.root / "files")], capture_output=True, text=True,
                           env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("packages=cloth longshot-game", gh.read_text().splitlines())
        # (a carriage return in a name, kept as it is: a text-mode read would have made it a newline)
        (self.root / "files").write_bytes(b"docs/x.md\0game/crates/cloth/src/a\r.rs\0")
        r = subprocess.run([sys.executable, "-I", str(SCRIPT), "--metadata", str(self.root / "meta.json"), "--root",
                            str(self.root), "--files-from", str(self.root / "files")], capture_output=True, env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(b"game/crates/cloth/src/a\r.rs: cloth", r.stdout)


class Workflow(unittest.TestCase):
    """ci.yml's rust job: the packages from the merge base on a ready pull request only, modtool apart, a filterset
    over the whole workspace's build, and no clippy (quick's)"""

    def setUp(self):
        text = CI.read_text(encoding="utf-8")
        self.rust = re.search(r"(?ms)^  rust:\n(.*?)(?=^  [\w-]+:\n)", text).group(1)
        self.quick = re.search(r"(?ms)^  quick:\n(.*?)(?=^  [\w-]+:\n)", text).group(1)

    def test_a_cargo_cache_is_written_by_a_run_that_succeeded_alone(self):
        # (a record of source hashes beside a build that failed would date files back that were never built)
        text = CI.read_text(encoding="utf-8")
        steps = re.split(r"(?m)^      - ", text)
        writes = [st for st in steps if "ci_source_times.py record" in st
                  or ("cache/save@" in st and re.search(r"key: cargo-", st))]
        self.assertGreaterEqual(len(writes), 8)
        for st in writes:
            self.assertIn("if: ${{ success() && needs.plan.outputs.save == 'true'", st, st[:200])

    def test_the_release_builders_cache_only_when_it_is_built(self):
        text = CI.read_text(encoding="utf-8")
        build = re.search(r"(?ms)^  build:\n(.*?)(?=^  [\w-]+:\n)", text).group(1)
        self.assertLess(build.index("id: pick"), build.index("id: release-cache"))
        self.assertIn("id: release-cache\n        if: needs.plan.outputs.tier == 'main' || steps.pick.outputs.release == 'true'",
                      build)

    def test_both_paths_of_a_rename(self):
        self.assertIn('git diff --name-only --no-renames -z "$merge_base" HEAD', self.rust)

    def test_only_a_ready_pull_request_narrows(self):
        self.assertIn("AFFECTED: ${{ github.event_name == 'pull_request' && needs.plan.outputs.tier == 'full' }}",
                      self.rust)
        self.assertIn("scripts/ci_merge_base.sh", self.rust)
        self.assertIn("python3 -I scripts/ci_rust_affected.py --files-from", self.rust)

    def test_modtool_apart_and_a_filterset_of_the_workspace(self):
        self.assertIn('cargo nextest run --workspace --exclude modtool --locked --no-fail-fast --no-tests=warn -E "$FILTER"',
                      self.rust)
        self.assertIn('if [ "$MODTOOL" = true ]; then cargo nextest run -p modtool', self.rust)
        self.assertIn("steps.affected.outputs.cloth == 'true'", self.rust)
        self.assertNotIn("cargo nextest run -p ", self.rust.replace("cargo nextest run -p modtool", ""))

    def test_the_workspace_is_checked_once_a_push(self):
        self.assertNotIn("cargo clippy", self.rust)
        self.assertNotIn("cargo check", self.quick)
        self.assertIn("cargo clippy --workspace --exclude modtool --all-targets --locked -- -D warnings", self.quick)
        self.assertIn("cargo clippy -p modtool --all-targets --locked -- -D warnings", self.quick)


if __name__ == "__main__":
    unittest.main()
