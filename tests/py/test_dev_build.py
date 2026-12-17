# dev.py's build commands (scripts/devtools/build.py: base, rt, game, vk, env, bases, builder) on both systems, with
# no build, no network and no game.
from tests.py import support
from tests.py.support import ROOT, tmpdir
import contextlib
import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

SCRIPT = os.path.join(ROOT, "scripts", "devtools", "build.py")
from devtools import build as db, common, jobqueue, packs, procs

def load(name, path):
    return support.load(path, name)

TOOLS_RS = os.path.join(ROOT, "builder", "crates", "build-driver", "src", "tools", "mod.rs")

def installed(test, tree=None):
    ran = []

    def run(cmd, **kw):
        ran.append(cmd)
        return subprocess.CompletedProcess(cmd, 0, "", "")
    with mock.patch.object(packs, "cargo", return_value="game-cargo"), \
            mock.patch.object(packs, "dev_cargo", return_value="cargo"), mock.patch.object(packs.subprocess, "run", run), \
            mock.patch.dict(os.environ):
        for name in ("LONGSHOT_GLSLANG", "SHADERC_LIB_DIR"):
            os.environ.pop(name, None)
        env = db.toolchain() if tree is None else db.toolchain(tree)
    test.assertEqual(ran[0][:7], ["cargo", "run", "-q", "--release", "--locked", "-p", "build-tools"])
    return env, ran[0][8:]

def lock_key(system):
    with open(os.path.join(ROOT, "tools.lock"), encoding="utf-8") as f:
        lines = [l for l in f if l.startswith("tool ") and " %s " % system in l]
    return hashlib.sha1("".join(lines).encode()).hexdigest()[:12]

class OnSystem(unittest.TestCase):
    windows = False

    def setUp(self):
        self.tmp = str(tmpdir(self))
        p = mock.patch.object(common, "WINDOWS", self.windows)
        p.start()
        self.addCleanup(p.stop)
        env = {k: v for k, v in os.environ.items() if not k.startswith(("LONGSHOT_", "XDG_"))}
        env.update(XDG_CACHE_HOME=os.path.join(self.tmp, "xdg"), XDG_CONFIG_HOME=os.path.join(self.tmp, "config"),
                   XDG_DATA_HOME=os.path.join(self.tmp, "data"), LOCALAPPDATA=os.path.join(self.tmp, "local"),
                   APPDATA=os.path.join(self.tmp, "roaming"))
        e = mock.patch.dict(os.environ, env, clear=True)
        e.start()
        self.addCleanup(e.stop)

class Linux(OnSystem):
    windows = False

    def test_folders(self):
        home, x = os.path.join(self.tmp, "data", "longshot-dev"), os.path.join(self.tmp, "xdg")
        self.assertEqual(common.dev_home(), home)
        self.assertEqual(db.base_dir("0123456789abcdef"), os.path.join(home, "bases", "0123456789ab"))
        self.assertEqual(packs.store(), os.path.join(home, "store"))
        self.assertEqual(jobqueue.state_dir(dict(jobqueue.DEFAULTS)), os.path.join(home, "queue"))
        self.assertEqual(common.config_file(db.CONFIG), os.path.join(home, "config", "dev_build.json"))
        old = {"bases": os.path.join(x, "longshot-dev", "bases"), "queue": os.path.join(x, "longshot-queue")}
        for p in old.values():
            os.makedirs(p)
        os.makedirs(os.path.join(self.tmp, "config", "longshot"))
        with open(os.path.join(self.tmp, "config", "longshot", db.CONFIG), "w") as f:
            f.write('{"fsr": true}')
        self.assertEqual(db.base_dir("0123456789abcdef"), os.path.join(old["bases"], "0123456789ab"))
        self.assertEqual(jobqueue.state_dir(dict(jobqueue.DEFAULTS)), old["queue"])
        self.assertEqual(db.config(), {"fsr": True})
        self.assertEqual(common.dev_path("work"), os.path.join(home, "work"))   # (no old place)
        os.environ["LONGSHOT_STORE"] = "/elsewhere"
        self.assertEqual(packs.store(), "/elsewhere")
        os.environ["LONGSHOT_DEV_HOME"] = "rel/home"   # (taken as it is: the folder of bases/ and builder/, as before)
        self.assertEqual(common.dev_home(), "rel/home")
        self.assertEqual(db.base_dir("0123456789abcdef"), os.path.join("rel/home", "bases", "0123456789ab"))
        self.assertEqual(db.own_dir(), os.path.join(db.ROOT, "build-linux"))
        self.assertEqual(db.renderer_name(), "longshot_vk.so")
        self.assertEqual(db.game_roots(), [os.path.expanduser(os.path.join("~", "Games"))])

    def test_tools_lock_linux_lines(self):
        self.assertEqual(db.system(), "linux-x64")
        self.assertEqual(packs.tools_lock_key(db.ROOT), lock_key("linux-x64"))
        self.assertEqual(packs.tools_dir(db.ROOT), os.path.join(common.dev_home(), "tools-store", lock_key("linux-x64")))

    def test_another_tree_s_tools_lock(self):
        other = os.path.join(self.tmp, "other")
        os.makedirs(other)
        with open(os.path.join(db.ROOT, "tools.lock"), encoding="utf-8") as f:
            lines = [l for l in f if l.startswith("tool ") and " linux-x64 " in l]
        lines[0] = lines[0].replace(lines[0].split()[2], lines[0].split()[2] + "-other", 1)
        with open(os.path.join(other, "tools.lock"), "w", encoding="utf-8") as f:
            f.write("".join(lines))
        self.assertNotEqual(packs.tools_lock_key(other), packs.tools_lock_key(db.ROOT))
        for d in db.tool_dirs(other).values():
            os.makedirs(d)
        env, cmd = installed(self, other)
        self.assertEqual((cmd[1], cmd[3]), (packs.tools_dir(other), os.path.join(other, "tools.lock")))
        self.assertEqual(env["LONGSHOT_LLVM"], db.tool_dirs(other)["llvm"])
        with open(SCRIPT, encoding="utf-8") as f:
            self.assertIn("env = environment(quiet=True, tree=tree)", f.read())

    def test_an_older_tree_without_the_openxr_loader(self):
        # (`dev.py builder --tree` of a tree from before tools.lock named openxr: its tools, and no LONGSHOT_OPENXR)
        old = os.path.join(self.tmp, "old")
        os.makedirs(old)
        with open(os.path.join(db.ROOT, "tools.lock"), encoding="utf-8") as f:
            lines = [l for l in f if l.startswith("tool ") and " linux-x64 " in l and l.split()[1] != "openxr"]
        with open(os.path.join(old, "tools.lock"), "w", encoding="utf-8") as f:
            f.write("".join(lines))
        for name, d in db.tool_dirs(old).items():
            if name != "openxr":
                os.makedirs(d)
        env, cmd = installed(self, old)
        self.assertNotIn("openxr", cmd[cmd.index("--only") + 1:])
        self.assertNotIn("LONGSHOT_OPENXR", env)
        self.assertEqual(env["LONGSHOT_SDL2"], db.tool_dirs(old)["sdl"])

    def test_rx_target_from_dev_build_json_is_the_build_s(self):
        # (RX_TARGET=windows set in dev_build.json's "env", not in this environment: the build's target all the same,
        # so no Linux loader folder; a LONGSHOT_OPENXR named here or there is kept)
        for d in db.tool_dirs().values():
            os.makedirs(d)
        conf = common.config_file(db.CONFIG)
        os.makedirs(os.path.dirname(conf), exist_ok=True)

        def build_env(config, here=None):
            with open(conf, "w", encoding="utf-8") as f:
                json.dump({"env": config}, f)
            ok = subprocess.CompletedProcess([], 0, "", "")
            with mock.patch.dict(os.environ, here or {}), mock.patch.object(packs, "cargo", return_value="game-cargo"), \
                    mock.patch.object(packs, "dev_cargo", return_value="cargo"), \
                    mock.patch.object(packs.subprocess, "run", lambda *a, **k: ok), \
                    mock.patch.object(db, "not_on_ram", lambda *a: None):
                for k in ("RX_TARGET", "LONGSHOT_OPENXR"):
                    if k not in (here or {}):
                        os.environ.pop(k, None)
                return db.environment(quiet=True), db.cross(), db.renderer_name(), common.work_dir(db.ROOT)

        env, cross, vk, work = build_env({"RX_TARGET": "windows"})
        self.assertTrue(cross)
        self.assertEqual(vk, "longshot_vk.dll")
        self.assertEqual(os.path.basename(os.path.dirname(work)), "work-windows", "the Windows build's work folder")
        self.assertEqual(env["RX_TARGET"], "windows")
        self.assertNotIn("LONGSHOT_OPENXR", env)
        self.assertNotIn("LONGSHOT_FFMPEG", env, "Linux's FFmpeg is no Windows game's")
        self.assertEqual(env["LONGSHOT_SDL2"], db.tool_dirs()["sdl"])
        env, _, _, _ = build_env({"RX_TARGET": "windows", "LONGSHOT_OPENXR": "/own/openxr"})
        self.assertEqual(env["LONGSHOT_OPENXR"], "/own/openxr")
        env, _, _, _ = build_env({"RX_TARGET": "windows"}, {"LONGSHOT_OPENXR": "/mine/openxr"})
        self.assertEqual(env["LONGSHOT_OPENXR"], "/mine/openxr")
        env, cross, vk, work = build_env({"RX_TARGET": "windows"}, {"RX_TARGET": "linux"})
        self.assertFalse(cross, "this environment's RX_TARGET wins, as environment() applies them")
        self.assertEqual(vk, "longshot_vk.so")
        self.assertEqual(os.path.basename(os.path.dirname(work)), "work")
        self.assertEqual(env["LONGSHOT_OPENXR"], db.tool_dirs()["openxr"])
        self.assertEqual(env["LONGSHOT_FFMPEG"], db.tool_dirs()["ffmpeg"])
        env, cross, _, _ = build_env({"LONGSHOT_OPENXR": "/own/openxr", "X": None})
        self.assertFalse(cross)
        self.assertEqual(env["LONGSHOT_OPENXR"], "/own/openxr", "dev_build.json's over the tool's default")
        self.assertNotIn("X", env, "a null in dev_build.json sets nothing")
        _, cross, _, _ = build_env({"RX_TARGET": "Windows"})
        self.assertTrue(cross, "any case, as longshot-builder reads it")
        _, cross, _, _ = build_env({"RX_TARGET": "windows "})
        self.assertFalse(cross, "nothing trimmed, as longshot-builder reads it")

    def test_a_windows_build_on_linux_takes_no_linux_openxr_loader(self):
        # (RX_TARGET=windows: Linux's libopenxr_loader.so.1 is no Windows game's; Windows' comes with its own tools)
        for d in db.tool_dirs().values():
            os.makedirs(d)
        with mock.patch.dict(os.environ, {"RX_TARGET": "windows"}):
            env, _ = installed(self)
        self.assertNotIn("LONGSHOT_OPENXR", env)
        env, _ = installed(self)
        self.assertEqual(env["LONGSHOT_OPENXR"], db.tool_dirs()["openxr"])

    def test_toolchain_env(self):
        dirs = db.tool_dirs()
        for d in dirs.values():
            os.makedirs(d)
        env, cmd = installed(self)
        self.assertEqual(cmd[:6], ["install", packs.tools_dir(db.ROOT), "--lock", os.path.join(db.ROOT, "tools.lock"), "--system",
                                   "linux-x64"])
        self.assertEqual(cmd[cmd.index("--only") + 1:], ["ffmpeg", "glslang", "headers", "llvm", "llvm-ar", "openxr", "sdl",
                                                         "shaderc", "sysroot"])
        chain = os.path.join(packs.tools_dir(db.ROOT), "toolchain")
        self.assertEqual(env, {"LONGSHOT_OWN_TOOLS": "1", "LONGSHOT_LLVM": dirs["llvm"], "LONGSHOT_SYSROOT": dirs["sysroot"],
                               "LONGSHOT_FFMPEG": dirs["ffmpeg"], "LONGSHOT_SDL2": dirs["sdl"], "LONGSHOT_OPENXR": dirs["openxr"],
                               "LONGSHOT_HEADERS": dirs["headers"], "LONGSHOT_SHADERC": os.path.join(chain, "shaderc"),
                               "LONGSHOT_GLSLANG": os.path.join(chain, "glslang", "bin", "glslangValidator" + packs.EXE)})
        with open(TOOLS_RS, encoding="utf-8") as f:
            rs = f.read()
        for name, var in db.TOOL_ENV["linux-x64"].items():
            self.assertIn('("linux-x64", "%s", "%s")' % (name, var), rs)

    def test_the_game(self):
        games = os.path.join(self.tmp, "Games")
        os.makedirs(os.path.join(games, "the game [NUP]"))
        nup = os.path.join(games, "the game [NUP]", "game.nup")
        open(nup, "wb").close()
        with mock.patch.object(db, "game_roots", return_value=[games]):
            self.assertEqual(db.game_source({}), nup)
            dump = os.path.join(self.tmp, "dump")
            for d in ("romfs", "exefs"):
                os.makedirs(os.path.join(dump, d))
            self.assertEqual(db.game_source({"game": dump}), dump)
            os.environ["LONGSHOT_DEV_GAME"] = nup
            self.assertEqual(db.game_source({"game": dump}), nup)
            os.environ["LONGSHOT_DEV_GAME"] = self.tmp
            with self.assertRaises(SystemExit):
                db.game_source({})
            del os.environ["LONGSHOT_DEV_GAME"]
            nx = os.path.join(games, "game.NX")
            open(nx, "wb").close()
            if os.name != "nt":
                os.symlink("missing", os.path.join(games, "broken.nx"))
            os.utime(nup, (1, 1))
            self.assertEqual(db.game_source({}), nup)
            self.assertEqual(db.game_source({"game": nx}), nx)
            os.remove(nup)
            self.assertEqual(db.game_source({}), nx)
            os.remove(nx)
            with self.assertRaises(SystemExit):
                db.game_source({})

    def test_upscalers(self):
        with mock.patch.object(db, "config", return_value={}):
            self.assertEqual(db.upscalers({}), "none")
            self.assertEqual(db.upscalers({"LONGSHOT_NGX_SDK": "/sdk"}, fsr=True), "dlss,fsr4")
        with mock.patch.object(db, "config", return_value={"fsr": True}):
            self.assertEqual(db.upscalers({}), "fsr4")

    def test_ngx_and_shell(self):
        ngx, lib = db.ngx_sdk()
        self.assertEqual(ngx, os.path.join(common.dev_home(), "sdk", "ngx-linux"))   # (scripts/fetch.py dlss's default)
        self.assertEqual(lib, "libnvsdk_ngx.a")
        self.assertEqual(db.shell_line("A", "b c'd"), "export A='b c'\"'\"'d'")

    def test_vk_keeps_the_exported_jobs(self):
        ran = []
        class Queued(Exception):
            pass
        def queued(name, mode, cmd, env, cwd=None):
            ran.append((cmd, env))
            raise Queued
        os.environ.update(LONGSHOT_JOB="4242", LONGSHOT_JOB_NAME="outer", LONGSHOT_JOB_MODE="build", LONGSHOT_JOBS="14")
        with mock.patch.object(db, "own_dir", return_value=self.tmp), mock.patch.object(db, "not_on_ram"), \
                mock.patch.object(db, "config", return_value={}), mock.patch.object(db, "toolchain", return_value={}), \
                mock.patch.object(db, "queued", queued), self.assertRaises(Queued):
            db.cmd_vk(mock.Mock())
        cmd, env = ran[-1]
        self.assertEqual(env.get("LONGSHOT_JOBS"), "14")
        for name in ("LONGSHOT_JOB", "LONGSHOT_JOB_NAME", "LONGSHOT_JOB_MODE"):
            self.assertNotIn(name, env)
        self.assertEqual(env.get("LONGSHOT_CACHE"), common.dev_path("builder-cache"))
        self.assertNotIn("LONGSHOT_DATA", env)

    def test_the_queue_only_when_usable_and_wanted(self):
        os.environ["LONGSHOT_QUEUE_DIR"] = os.path.join(self.tmp, "queue-tickets")
        self.assertIsNone(packs.why_direct(dict(os.environ)))
        farm = dict(os.environ, LONGSHOT_BUILD="/farm/longshot-builder", LONGSHOT_STORE="/farm/store",
                    LONGSHOT_CACHE="/farm/cache", LONGSHOT_BUILD_JSON="1")
        self.assertIn("Test Farm", packs.why_direct(farm))
        self.assertEqual(packs.why_direct(dict(os.environ, LONGSHOT_QUEUE="0")), "LONGSHOT_QUEUE=0")
        self.assertEqual(packs.why_direct(dict(os.environ, LONGSHOT_JOB="7")), "inside a job")
        with mock.patch.object(packs, "NO_QUEUE", True):
            self.assertEqual(packs.why_direct(dict(os.environ)), "--no-queue")
        with mock.patch.object(jobqueue, "writable", return_value=False):
            self.assertIn("can't be written", packs.why_direct(dict(os.environ)))
        for environ, queued in ((farm, False), (dict(os.environ), True)):
            with mock.patch.object(jobqueue, "run", return_value=0) as run, \
                    mock.patch.object(packs.subprocess, "call", return_value=0) as call, \
                    contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(packs.build_job("lb", ["x"], environ, self.tmp, "d"), 0)
            self.assertEqual((run.called, call.called), (queued, not queued))
        os.environ["LONGSHOT_QUEUE_DIR"] = os.path.join(self.tmp, "a-file", "tickets")
        with open(os.path.join(self.tmp, "a-file"), "w"):
            pass
        self.assertFalse(jobqueue.writable())

    def test_vk_inside_a_job_never_queues_its_builder(self):
        os.environ.update(LONGSHOT_JOB="4242", LONGSHOT_JOB_NAME="grsp-v1", LONGSHOT_JOB_MODE="build",
                          LONGSHOT_QUEUE_DIR=os.path.join(self.tmp, "queue-tickets"))
        ran = []
        class Ran(Exception):
            pass
        def call(cmd, cwd=None, env=None, **k):
            ran.append(env)
            raise Ran
        with mock.patch.object(db, "own_dir", return_value=self.tmp), mock.patch.object(db, "not_on_ram"), \
                mock.patch.object(db, "config", return_value={}), mock.patch.object(db, "toolchain", return_value={}), \
                mock.patch.object(jobqueue, "write_ticket", side_effect=AssertionError("a ticket inside a job")), \
                mock.patch.object(jobqueue.subprocess, "call", call), contextlib.redirect_stderr(io.StringIO()), \
                self.assertRaises(Ran):
            db.cmd_vk(mock.Mock())
        self.assertEqual((ran[-1].get("LONGSHOT_JOB"), ran[-1].get("LONGSHOT_JOB_NAME")), ("4242", "grsp-v1"))
        with mock.patch.dict(os.environ, ran[-1], clear=True), mock.patch.object(db, "config", return_value={}), \
                mock.patch.object(db, "toolchain", return_value={}), mock.patch.object(db, "not_on_ram"):
            env = db.environment(quiet=True)
            for k in jobqueue.JOB_MARKERS:
                self.assertNotIn(k, env)
            self.assertEqual(packs.why_direct(env), "inside a job")
            self.assertEqual(env.get("LONGSHOT_JOB_NAME"), "grsp-v1")

    def test_a_job_above_with_no_marker_left(self):
        host = mock.patch.object(common, "WINDOWS", os.name == "nt")
        host.start()
        self.addCleanup(host.stop)
        qdir = os.path.join(self.tmp, "queue-tickets")
        os.environ["LONGSHOT_QUEUE_DIR"] = qdir
        self.assertIsNone(packs.why_direct(dict(os.environ)))
        parent = os.getppid()
        jobqueue.write_ticket(qdir, {"name": "grsp-v1", "pid": parent, "start": procs.proc_start(parent), "ns": procs.pidns(),
                                     "mode": "build", "gpu": None, "cpu": "heavy", "prio": "normal", "t": 0,
                                     "state": "active", "ready": True, "idle": False, "group": "", "cmd": "sh v.sh", "cwd": "/"})
        env = dict(os.environ)
        self.assertEqual(packs.why_direct(env), "inside a job")
        self.assertEqual((env["LONGSHOT_JOB"], env["LONGSHOT_JOB_NAME"]), (str(parent), "grsp-v1"))
        with mock.patch.object(jobqueue, "run", side_effect=AssertionError("queued inside a job")), \
                mock.patch.object(packs.subprocess, "call", return_value=0) as call, \
                contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(packs.build_job("lb", ["x"], dict(os.environ), self.tmp, "d"), 0)
        self.assertEqual(call.call_args.kwargs["env"]["LONGSHOT_JOB_NAME"], "grsp-v1")

    def test_a_work_folder_per_checkout(self):
        a, b = os.path.join(self.tmp, "one", "Longshot"), os.path.join(self.tmp, "two", "Longshot")
        self.assertNotEqual(common.work_dir(a), common.work_dir(b))
        self.assertEqual(os.path.dirname(common.work_dir(a)), os.path.join(common.dev_home(), "work"))
        self.assertTrue(os.path.basename(common.work_dir(a)).startswith("Longshot-"))
        self.assertEqual(os.path.dirname(common.work_dir(a, windows=True)), os.path.join(common.dev_home(), "work-windows"))

class Windows(OnSystem):
    windows = True

    def test_folders(self):
        local = os.path.join(self.tmp, "local")
        home = os.path.normpath(os.path.join(local, "longshot-dev"))
        self.assertEqual(common.dev_home(), home)
        self.assertEqual(packs.store(), os.path.join(home, "store"))
        self.assertEqual(jobqueue.state_dir(dict(jobqueue.DEFAULTS)), os.path.join(home, "queue"))
        self.assertEqual(common.config_file(db.CONFIG), os.path.join(home, "config", "dev_build.json"))
        os.makedirs(os.path.join(local, "Longshot", "dev", "bases"))
        os.makedirs(os.path.join(self.tmp, "roaming", "Longshot"))
        open(os.path.join(self.tmp, "roaming", "Longshot", db.CONFIG), "w").close()
        self.assertEqual(db.base_dir("0123456789abcdef"), os.path.join(local, "Longshot", "dev", "bases", "0123456789ab"))
        self.assertEqual(common.config_file(db.CONFIG), os.path.join(self.tmp, "roaming", "Longshot", "dev_build.json"))
        self.assertEqual(db.own_dir(), os.path.join(db.ROOT, "build-windows"))
        self.assertEqual(db.renderer_name(), "longshot_vk.dll")
        self.assertIn(os.path.expanduser(os.path.join("~", "Games", "Longshot")), db.game_roots())

    def test_cross_built_renderer_is_the_dll(self):
        from unittest import mock
        with mock.patch.object(db.common, "WINDOWS", False), mock.patch.dict(os.environ, {"RX_TARGET": "windows"}):
            self.assertEqual(db.renderer_name(), "longshot_vk.dll")

    def test_build_windows_ignored(self):
        with open(os.path.join(ROOT, ".gitignore"), encoding="utf-8") as f:
            self.assertIn("build-windows/", f.read().split())

    def test_tools_lock_windows_lines(self):
        self.assertEqual(db.system(), "windows-x64")
        self.assertEqual(packs.tools_lock_key(db.ROOT), lock_key("windows-x64"))
        self.assertNotEqual(packs.tools_lock_key(db.ROOT), lock_key("linux-x64"))
        dirs = db.tool_dirs()
        with open(os.path.join(ROOT, "tools.lock"), encoding="utf-8") as f:
            names = [l.split()[1] for l in f if l.startswith("tool ") and l.split()[3] == "windows-x64"
                     and l.split()[6].startswith("tools/")]
        for name in names:   # (each line's dest is tools/<name> or toolchain/<name>: build-tools' lock.rs)
            self.assertEqual(dirs[name], os.path.join(packs.tools_dir(db.ROOT), "tools", name))
        self.assertEqual(sorted(db.TOOL_ENV["windows-x64"]), sorted(names))
        with open(TOOLS_RS, encoding="utf-8") as f:
            rs = f.read()
        for name, var in db.TOOL_ENV["windows-x64"].items():
            self.assertIn('("windows-x64", "%s", "%s")' % (name, var), rs)

    def test_windows_toolchain_env(self):
        dirs = db.tool_dirs()
        for d in dirs.values():
            os.makedirs(d)
        env, cmd = installed(self)
        self.assertIn("windows-x64", cmd)
        self.assertEqual({k: env[k] for k in ("LONGSHOT_OWN_TOOLS", *db.TOOL_ENV["windows-x64"].values())},
                         {"LONGSHOT_OWN_TOOLS": "1", "LONGSHOT_MINGW": dirs["llvm-mingw"], "LONGSHOT_HEADERS": dirs["headers"],
                          "LONGSHOT_FFMPEG": dirs["ffmpeg"], "LONGSHOT_SDL_DIR": dirs["sdl"],
                          "LONGSHOT_OPENXR": dirs["openxr"]})

    def test_ngx_and_shell(self):
        ngx, lib = db.ngx_sdk()
        self.assertEqual(ngx, os.path.join(common.dev_home(), "sdk", "ngx-windows"))
        with open(os.path.join(ROOT, "builder", "crates", "build-compile", "src", "packages.rs"), encoding="utf-8") as f:
            self.assertIn('"%s"' % lib, f.read())
        self.assertEqual(db.shell_line("A", r"C:\x y\it's"), r"$env:A = 'C:\x y\it''s'")

    def test_dll_exports(self):
        text = ("\nThe Data Directory\n\nExport Table:\n DLL name: longshot_vk.dll\n Ordinal base: 1\n"
                " Ordinal      RVA  Name\n       1 0x27cf70  mkwvk_close_asked\n       2 0x27cff0  mkwvk_init\n\n"
                "The Import Tables:\n  lookup 0x1 time 0x0 fwd 0x0 name 0x2 addr 0x3\n")
        self.assertEqual(db.dll_exports(text), {"mkwvk_close_asked", "mkwvk_init"})
        self.assertEqual(db.dll_exports(text.replace("mkwvk_init", "other")), {"mkwvk_close_asked", "other"})
        with open(os.path.join(ROOT, "host", "rx_backend.c"), encoding="utf-8") as f:
            host = f.read()
        for name in db.RENDERER_EXPORTS:
            self.assertIn('GetProcAddress(m, "%s")' % name, host)

class Both(unittest.TestCase):
    def test_packs_of_a_checkout(self):
        d = os.path.join("some", "checkout")
        self.assertEqual(db.packs_cmd(d, "rt", "b", "r"),
                         [sys.executable, "-I", os.path.join(d, "scripts", "dev.py"), "packs", "rt", "b", "r"])

    def test_commands(self):
        dev = load("dev_for_build_test", os.path.join(ROOT, "scripts", "dev.py"))
        p = dev.parser()
        for argv, func in ((["base"], db.cmd_base), (["base", "main"], db.cmd_base), (["rt"], db.cmd_rt),
                           (["rt", "--empty"], db.cmd_rt), (["builder"], db.cmd_builder), (["game", "--quick", "--fsr"], db.cmd_game),
                           (["vk"], db.cmd_vk), (["env"], db.cmd_env), (["bases"], db.cmd_bases)):
            self.assertIs(p.parse_args(argv).func, func, argv)
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            p.parse_args(["game", "--quick", "--timing"])   # (a -O1 build is never measured)
        a = p.parse_args(["packs", "base", "b", "--game", "g.nup", "--tree", "t", "--seed", "s", "--upscaler", "fsr4"])
        self.assertEqual((a.what, a.dir, a.game, a.tree, a.seed, a.upscaler), ("base", "b", "g.nup", "t", "s", "fsr4"))
        a = p.parse_args(["builder", "--tree", "t"])
        self.assertEqual((a.tree, a.takes_command), ("t", True))
        self.assertTrue(p.parse_args(["packs", "--no-queue", "rt", "b", "g"]).no_queue)
        self.assertFalse(p.parse_args(["packs", "rt", "b", "g"]).no_queue)
        for gone in (["pack"], ["packs", "run"], ["packs", "head", "--game", "g"]):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                p.parse_args(gone)
        a = p.parse_args(["packs", "pack", "b", "pr", "--tree", "t"])
        self.assertEqual((a.what, a.dir, a.name, a.tree), ("pack", "b", "pr", "t"))
        for packs_given in ([], ["pr"]):
            a = p.parse_args(["packs", "rt", "b", "g"] + packs_given)
            self.assertEqual((a.what, a.dir, a.runtime, a.packs), ("rt", "b", "g", packs_given))
        self.assertEqual(p.parse_args(["packs", "warm", "b", "--run", "x {runtime}"]).run, ["x {runtime}"])
        for argv in (["base", "b", "--game", "g"], ["pack", "b", "pr"], ["rt", "b", "g"], ["warm", "b", "--run", "x"]):
            self.assertIs(p.parse_args(["packs"] + argv).func, packs.command, argv)

    def test_no_refusal(self):
        with open(SCRIPT, encoding="utf-8") as f:
            self.assertNotIn("Linux only", f.read())

    def test_base_lock(self):
        d = str(tmpdir(self))
        with db.base_lock(os.path.join(d, "bases", "abc")) as l:
            self.assertTrue(l.path.endswith(os.path.join("bases", "abc.lock")))
        with db.base_lock(os.path.join(d, "bases", "abc") + os.sep):   # (again, after it was let go)
            pass

    def test_no_base_lock_held_while_a_slot_is_waited_for(self):
        d = str(tmpdir(self))
        base = os.path.join(d, "bases", "abc")
        os.makedirs(base)
        def free():
            try:
                with common.Lock(base + ".lock", wait=False):
                    return True
            except BlockingIOError:
                return False
        queued = []
        def run(name, mode, cmd, **kw):
            queued.append((free(), cmd))
            return 0
        made = {"commit": "abc", "game": "g", "work": "w"}
        stands = [(jobqueue, "run", {"new": run}), (packs, "why_direct", {"return_value": None}),
                  (db, "base_for", {"return_value": base}), (db, "base_dir", {"return_value": base}),
                  (db, "resolve", {"return_value": "abc"}), (db, "own_dir", {"return_value": d}), (db, "not_on_ram", {}),
                  (db, "environment", {"return_value": {}}), (db, "config", {"return_value": {}}),
                  (db, "game_source", {"return_value": "g"}), (db, "upscalers", {"return_value": "none"}),
                  (db, "distance", {"return_value": 0}), (db, "runtime_stamp", {"return_value": "s"}), (db, "made_from", {}),
                  (db, "jj_repo", {"return_value": True}), (db, "out", {}), (db.subprocess, "run", {}),
                  (common, "work_dir", {"return_value": d}), (packs, "read_base", {"return_value": made}),
                  (packs, "builder", {"return_value": "b"}), (packs, "seed_work", {"return_value": None}),
                  (packs, "build_args", {"return_value": []})]
        patches = [mock.patch.object(owner, name, **how) for owner, name, how in stands]
        for patch in patches:
            patch.start()
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                db.cmd_rt(mock.Mock(empty=False, re=False))
                db.cmd_rt(mock.Mock(empty=True, re=False))
                db.cmd_base(mock.Mock(rev="abc"))
        finally:
            for patch in reversed(patches):
                patch.stop()
        self.assertEqual([was_free for was_free, _ in queued], [True] * 4, "the base lock held while a job was queued")
        dev = os.path.join(ROOT, "scripts", "dev.py")
        for _, cmd in queued[:3]:   # (rt's build, its shaders' preparation, rt --empty's copy: each takes the lock itself)
            self.assertEqual(cmd[:6], [sys.executable, "-I", dev, "base-locked", base, "--"])
        self.assertEqual(queued[3][1], [sys.executable, "-I", dev, "base", "abc"])   # (the base: the whole command, a job)

    def test_base_locked_holds_the_lock_for_its_command(self):
        d = str(tmpdir(self))
        base = os.path.join(d, "abc")
        os.makedirs(base)
        probe = ("import sys; sys.path.append(sys.argv[1]); from devtools import common   # (append: scripts/re.py is not `re`)\n"
                 "try:\n    common.Lock(sys.argv[2], wait=False).__enter__()\n"
                 "except BlockingIOError:\n    sys.exit(7)\n")
        args = [sys.executable, "-I", "-c", probe, os.path.join(ROOT, "scripts"), base + ".lock"]
        r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", "dev.py"), "base-locked", base, "--"] + args)
        self.assertEqual(r.returncode, 7, "the lock was not held while the command ran, or its status was lost")
        with common.Lock(base + ".lock", wait=False):   # (let go after it)
            pass

    def test_vk_is_the_renderer_alone(self):
        ran = []
        class Queued(Exception):
            pass
        def queued(name, mode, cmd, env, cwd=None):
            ran.append((mode, cmd, env))
            raise Queued
        d = str(tmpdir(self))
        with mock.patch.object(db, "own_dir", return_value=d), mock.patch.object(db, "not_on_ram"), \
                mock.patch.object(db, "queued", queued), mock.patch.object(db, "config", return_value={}), \
                mock.patch.object(db, "environment", return_value={}), self.assertRaises(Queued):
            db.cmd_vk(mock.Mock())
        mode, cmd, env = ran[-1]
        self.assertEqual(mode, "light")
        self.assertEqual(cmd[:6], [sys.executable, "-I", os.path.join(db.ROOT, "scripts", "dev.py"), "builder", "--", "dev"])
        self.assertEqual(cmd[6], "compile")
        self.assertEqual(cmd[cmd.index("--only") + 1], "renderer")
        self.assertEqual(env.get("RX_RELEASE"), "1")

class Tools(unittest.TestCase):

    @unittest.skipIf(os.name == "nt", "symbolic links: a junction on Windows")
    def test_links(self):
        with tempfile.TemporaryDirectory() as d:
            root, store = os.path.join(d, "tree"), os.path.join(d, "store", "key")
            for n in db.TOOL_LINKS:
                os.makedirs(os.path.join(store, n))
            os.makedirs(os.path.join(root, "tools"))   # (an older `mise run tools`'s own folder)
            os.symlink(d, os.path.join(root, ".tools"))   # (an earlier link, elsewhere)
            out = io.StringIO()
            with mock.patch.object(db, "ROOT", root), mock.patch.object(db, "toolchain", lambda tree: {}), \
                    mock.patch.object(db.packs, "tools_dir", lambda tree: store), contextlib.redirect_stderr(out), \
                    contextlib.redirect_stdout(out):
                self.assertEqual(db.cmd_tools(None), 0)
            self.assertTrue(os.path.isdir(os.path.join(root, "tools")) and not os.path.islink(os.path.join(root, "tools")))
            self.assertIn("delete it to share", out.getvalue())
            self.assertEqual(os.readlink(os.path.join(root, ".tools")), os.path.join(store, ".tools"))
            shutil.rmtree(os.path.join(root, "tools"))
            with mock.patch.object(db, "ROOT", root), mock.patch.object(db, "toolchain", lambda tree: {}), \
                    mock.patch.object(db.packs, "tools_dir", lambda tree: store), contextlib.redirect_stderr(io.StringIO()), \
                    contextlib.redirect_stdout(io.StringIO()):
                db.cmd_tools(None)
            self.assertEqual(os.readlink(os.path.join(root, "tools")), os.path.join(store, "tools"))
