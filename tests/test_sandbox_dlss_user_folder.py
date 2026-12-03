"""The confined Windows game looks for DLSS's runtimes in the player's own %LOCALAPPDATA%\\Longshot\\ngx.

Inside its AppContainer Windows gives the game another %LOCALAPPDATA% (...\\Packages\\longshot.game\\AC), so a file the player
or the Launcher put in the real one (DLSS 5's, above all) was not found. The builder, which grants that folder, names it in
LONGSHOT_SANDBOX_NGX. This cuts the renderer's two folder lists out of the source (vk_dlss.cpp runtime_dirs, NGX's and
DLSS 5's; vk_dlssg.cpp dlss_runtime_folders, Streamline's) and compiles their Windows side with a stand-in environment.

python -I -B tests/test_sandbox_dlss_user_folder.py [--cxx g++]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from srccut import block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

PROGRAM = r"""
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <vector>
namespace fs = std::filesystem;
static std::map<std::wstring, std::wstring> env;
static const wchar_t* test_wgetenv(const wchar_t* n) { return env.count(n) ? env[n].c_str() : nullptr; }
static fs::path env_path(const wchar_t* n) { const wchar_t* e = test_wgetenv(n); return e && *e ? fs::path(e) : fs::path(); }
#define _WIN32 1
#define _wgetenv test_wgetenv
@NGX@
@STREAMLINE@
static int failed;
static void expect(bool ok, const char* what) { if (!ok) std::printf("FAIL: %s\n", what), failed = 1; }
static std::string joined(const fs::path& p) {   // (the lists join with Windows' separator, kept as a character here)
    std::string s = p.string();
    for (char& c : s) if (c == '\\') c = '/';
    return s;
}
template <class T> static bool holds(const std::vector<T>& v, const std::string& want) {
    for (const auto& d : v)
        if (joined(fs::path(d)) == want) return true;
    return false;
}
int main() {
    env = {{L"LOCALAPPDATA", L"/AC"}, {L"LONGSHOT_SANDBOX_NGX", L"/real/Longshot/ngx"}};
    expect(holds(runtime_dirs(fs::path("/game")), "/real/Longshot/ngx"), "NGX's folders lack the player's own, confined");
    expect(holds(dlss_runtime_folders(L"/game"), "/real/Longshot/ngx"), "Streamline's folders lack the player's own, confined");
    env = {{L"LOCALAPPDATA", L"/home"}};
    expect(holds(runtime_dirs(fs::path("/game")), "/home/Longshot/ngx"), "NGX's folders lack LOCALAPPDATA's, unconfined");
    expect(holds(dlss_runtime_folders(L"/game"), "/home/Longshot/ngx"), "Streamline's folders lack LOCALAPPDATA's, unconfined");
    if (!failed) std::printf("PASS: the player's DLSS folder is found, confined and not\n");
    return failed;
}
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cxx", default="g++")
    args = ap.parse_args()
    ngx = block((ROOT / "gpu/vk/vk_dlss.cpp").read_text(encoding="utf-8"),
                "std::vector<fs::path> runtime_dirs(const fs::path& game)")
    streamline = block((ROOT / "gpu/vk/vk_dlssg.cpp").read_text(encoding="utf-8"),
                       "std::vector<std::wstring> dlss_runtime_folders(const std::wstring& game)")
    with tempfile.TemporaryDirectory() as tmp:
        src, exe = Path(tmp) / "t.cpp", Path(tmp) / "t"
        src.write_text(PROGRAM.replace("@NGX@", ngx).replace("@STREAMLINE@", streamline), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++17", "-o", str(exe), str(src)], check=True)
        sys.exit(subprocess.run([str(exe)]).returncode)


if __name__ == "__main__":
    main()
