# The CI image (scripts/linux/checks.Dockerfile, ci_setup.sh, ci_image.sh): its tools are mise.toml's pins, its
# environment is ci_setup.sh's, and ci.yml's jobs install nothing of their own.
import re
import unittest
from pathlib import Path
from unittest import mock

from tests.py.support import ROOT, run_bash, windows_bash_dirs

DOCKERFILE = (ROOT / "scripts/linux/checks.Dockerfile").read_text(encoding="utf-8")
SETUP = (ROOT / "scripts/linux/ci_setup.sh").read_text(encoding="utf-8")
IMAGE_SH = (ROOT / "scripts/linux/ci_image.sh").read_text(encoding="utf-8")
WORKFLOWS = ROOT / ".forgejo/workflows"
CI = (WORKFLOWS / "ci.yml").read_text(encoding="utf-8")
MISE = (ROOT / "mise.toml").read_text(encoding="utf-8").split("\n[tasks.test-deps]\n")[1].split("\n[")[0]

class BashTests(unittest.TestCase):
    def test_windows_path_skips_wsl_and_prefers_gits_shell_to_its_launcher(self):
        wsl = ["Windows/System32", "Windows/Sysnative", "WindowsApps"]
        self.assertEqual(windows_bash_dirs(wsl), [])
        git = Path("Git with spaces")
        with mock.patch.object(Path, "is_file", autospec=True, side_effect=lambda p: p.name == "git.exe"):
            for name in ("bin", "cmd"):
                folder = git / name
                self.assertEqual(windows_bash_dirs([f'"{folder}', 'part"']), [])
                for entry in (str(folder), f'"{folder}"'):
                    self.assertEqual(windows_bash_dirs([*wsl, entry]), [str(git / "usr" / "bin"), str(folder)])


class VersionTests(unittest.TestCase):
    def same(self, pattern, *texts):
        found = [sorted(set(re.findall(pattern, t))) for t in (SETUP, *texts)]
        self.assertTrue(found[0], pattern)
        for other in found[1:]:
            self.assertEqual(found[0], other, pattern)

    def test_the_pins_are_mises(self):
        self.same(r"(?:zstandard|pillow|numpy|lz4|unicorn)==[\d.]+", MISE)
        self.same(r"KhronosGroup/(\w+-Headers) (?:\\\n *)?([0-9a-f]{40})", MISE)
        for text in (SETUP, MISE, DOCKERFILE):
            self.assertNotIn("glslang", text)
        pre_commit = re.search(r'"pypi:pre-commit" = "([\d.]+)"', (ROOT / "mise.toml").read_text(encoding="utf-8")).group(1)
        self.assertIn("pre-commit==" + pre_commit, SETUP)
        for tool in ("node", "github:rhysd/actionlint", "github:koalaman/shellcheck", "github:gitleaks/gitleaks",
                     "github:nextest-rs/nextest"):
            self.assertIn("lock %s)" % tool, SETUP)   # (mise.lock's file and SHA-256)
        self.assertIn("scripts/ci_rust.sh rustfmt,clippy", SETUP)   # (mise.toml's Rust)

    def test_the_game_free_checks_tools(self):
        for package in ("g++", "clang", "lld", "spirv-tools", "ccache", "libdav1d-dev", "llvm", "libclang-rt-18-dev",
                        "cmake", "jq", "openssl"):
            self.assertRegex(re.sub(r"\\\n\s*", " ", SETUP), r"(?:apt_install|BASE=\()[^\n]*(?<![\w+-])%s(?![\w+-])" % re.escape(package), package)

    def test_the_images_and_their_stages(self):
        for image in ("checks", "lite"):
            parts = run_bash(ROOT / "scripts/linux/ci_setup.sh", "parts", image).stdout.split()
            stage = DOCKERFILE.split("\nFROM base AS %s\n" % image)[1].split("\nFROM ")[0]
            self.assertEqual(re.findall(r"^RUN scripts/linux/ci_setup.sh (\S+)$", stage, re.M), parts, image)
        self.assertIn("--target checks", (ROOT / "scripts/linux/checks.sh").read_text(encoding="utf-8"))
        self.assertIn("id: gitleaks-system", (ROOT / ".pre-commit-config.yaml").read_text(encoding="utf-8"))

    def test_one_base(self):
        self.assertEqual(len(re.findall(r"^FROM ubuntu:24\.04@sha256:[0-9a-f]{64} AS base$", DOCKERFILE, re.M)), 1)

    def test_the_environment_is_ci_setups(self):
        env = run_bash(ROOT / "scripts/linux/ci_setup.sh", "env").stdout.split()
        block = re.search(r"\nENV ((?:.*\\\n)*.*\n)", DOCKERFILE).group(1)
        docker = [w for w in block.replace("\\\n", " ").split() if not w.startswith("HOME=")]
        self.assertEqual(sorted(docker), sorted(env))

    def test_the_inputs(self):
        inputs = run_bash(ROOT / "scripts/linux/ci_image.sh", "inputs").stdout.split()
        for f in inputs:
            self.assertTrue((ROOT / f).is_file(), f)
        for f in ("scripts/ci_rust.sh", "scripts/fetch_commit.sh", "mise.lock", ".pre-commit-config.yaml"):
            self.assertIn(f, inputs)

    def test_ci_installs_nothing_itself(self):
        for gone in ("ci_apt.sh", "run: scripts/ci_rust.sh", "setup-python", "glslang-16", "fetch_commit.sh https", "pip install",
                     "rustup-", "apt-"):
            self.assertNotIn(gone, CI, gone)
        jobs = re.findall(r"\n  ([\w-]+):\n((?:(?:    .*)?\n)+)", CI)
        for name, job in jobs:
            if "container:" in job:
                image = re.search(r"image: \$\{\{ needs\.plan\.outputs\.(\w+) \}\}", job).group(1)
                self.assertIn(image, ("checks", "lite"), name)
                self.assertIn("if: needs.plan.outputs.%s_ready != 'true'\n        run: scripts/linux/ci_setup.sh "
                              "--github-env --image %s" % (image, image), job, name)

    def test_quicks_clippy_is_mises(self):
        rust = (ROOT / "mise.toml").read_text(encoding="utf-8").split("\n[tasks.rust]\n")[1].split("\n[")[0]
        lines = re.findall(r"^cargo clippy .*$", rust, re.M)
        self.assertEqual(len(lines), 2)
        quick = re.search(r"(?ms)^  quick:\n(.*?)(?=^  [\w-]+:\n)", CI).group(1)
        for line in lines:   # (each in a branch of quick's clippy step: the line as mise has it, its failure kept)
            self.assertIn("\n            " + line + " || failed=1\n", quick)
        self.assertNotIn("cargo clippy", re.search(r"(?ms)^  rust:\n(.*?)(?=^  [\w-]+:\n)", CI).group(1))

    def test_ci_pushes_no_image(self):
        self.assertNotIn("secrets.", CI)
        self.assertNotIn("docker", CI.lower().replace("checks.dockerfile", ""))
