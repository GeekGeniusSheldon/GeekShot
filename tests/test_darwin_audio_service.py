"""Link the real waveOut shim strictly as the renderer is linked (-U for the SDL audio), then resolve the executable's.

No SDL library, audio device, window, Vulkan, or game is used. The executable's SDL endpoint is an authored spy;
the shim, queue callback and MMRESULT paths are the actual source.
"""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile

RUN_ALL_SKIP = {"windows": "Darwin RTLD_MAIN_ONLY and Mach-O strict-link contract", "linux": "Darwin RTLD_MAIN_ONLY and Mach-O strict-link contract"}
ROOT = Path(__file__).resolve().parents[1]

MODULE = r'''
#include <windows.h>
#include <mmsystem.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* ACTUAL */
__attribute__((visibility("default")))
void fixture_release(HWAVEOUT hw) {
    WaveOut* w = (WaveOut*)hw;
    pthread_mutex_destroy(&w->mu);
    free(w);
}
'''

HOST = r'''
#include <windows.h>
#include <mmsystem.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int calls, provider_ok = 1;
static void check(int yes, const char* what) { if (!yes) { fprintf(stderr, "FAIL: %s\n", what); exit(1); } }
#ifdef PROVIDER
/* The executable's SDL endpoint (host/hos_sdl.c), exported as the game's link exports it. */
__attribute__((visibility("default")))
void* hos_sdl_audio_open(unsigned device, int freq, int channels, int s16, int frames,
                                void (*pull)(void*, uint8_t*, int), void* user) {
    ++calls;
    check(device == 0 && freq == 48000 && channels == 2 && s16 == 1 && frames == 0 && pull && user,
          "provider argument ABI");
    uint8_t data[16]; memset(data, 0x7f, sizeof data);
    pull(user, data, sizeof data);
    for (unsigned i = 0; i < sizeof data; ++i) check(data[i] == 0, "actual wave callback without queued frames");
    return provider_ok ? (void*)(uintptr_t)0x5678 : NULL;
}
__attribute__((visibility("default")))
void hos_sdl_audio_close(void* audio) { (void)audio; }
__attribute__((visibility("default")))
int hos_sdl_audio_alive(void* audio) { (void)audio; return provider_ok; }
#endif
int main(int argc, char** argv) {
    check(argc == 3, "fixture args");
    provider_ok = strcmp(argv[2], "failure") != 0;
    void* module = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    check(module != NULL, "strict-linked shim load");
    typedef MMRESULT (*Open)(HWAVEOUT*, UINT, const WAVEFORMATEX*, DWORD_PTR, DWORD_PTR, DWORD);
    Open open_wave = (Open)dlsym(module, "waveOutOpen");
    void (*release)(HWAVEOUT) = (void (*)(HWAVEOUT))dlsym(module, "fixture_release");
    check(open_wave && release, "fixture exports");
    WAVEFORMATEX format = {0}; format.nSamplesPerSec = 48000; format.nChannels = 2; format.wBitsPerSample = 16;
    HWAVEOUT wave = (HWAVEOUT)(uintptr_t)0x1234;
    MMRESULT result = open_wave(&wave, 0, &format, 0, 0, 0);
#ifdef PROVIDER
    check(calls == 1, "canonical executable provider not called exactly once");
    if (provider_ok) {
        check(result == MMSYSERR_NOERROR && wave != (HWAVEOUT)(uintptr_t)0x1234, "successful audio service not forwarded");
        release(wave);
    } else check(result == MMSYSERR_ERROR && wave == (HWAVEOUT)(uintptr_t)0x1234, "failed audio service pretended success");
#else
    check(result == MMSYSERR_ERROR && calls == 0 && wave == (HWAVEOUT)(uintptr_t)0x1234,
          "missing executable provider did not fail the open");
    check(open_wave(&wave, 0, &format, 0, 0, 0) == MMSYSERR_ERROR && calls == 0, "second open without a provider");
#endif
    check(dlclose(module) == 0, "fixture module close");
    puts("PASS: strict Mach-O waveOut service, executable-only resolution, callback ABI and failure result; no SDL/audio opened");
    return 0;
}
'''


def run_checks(args, out):
    helper_path = ROOT / "tests/test_vk_darwin_admission.py"
    spec = importlib.util.spec_from_file_location("admission_helpers", helper_path)
    if spec is None or spec.loader is None:
        raise ImportError("admission source helper unavailable")
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    root = args.source.resolve()
    shim = root / "host/posix/win32_posix.c"
    text = shim.read_text(encoding="utf-8")
    start = text.index("/* ---- waveOut on SDL's audio")
    actual = text[start:text.index("MMRESULT waveOutPrepareHeader(", start)]
    # (the renderer's link leaves these to the executable: build-compile lib.rs)
    lib = (root / "builder/crates/build-compile/src/lib.rs").read_text(encoding="utf-8")
    for name in ("_hos_sdl_audio_open", "_hos_sdl_audio_close", "_hos_sdl_audio_alive"):
        if '"-U".into(), "%s".into()' % name not in lib:
            print("FAIL: the renderer link does not leave %s to the executable" % name, flush=True)
            return 1
    if '"-exported_symbol".into(), "_hos_sdl_audio_*".into()' not in lib:
        print("FAIL: the game's link does not export _hos_sdl_audio_*", flush=True)
        return 1
    module_source, host_source = out / "audio-shim.c", out / "audio-host.c"
    module_source.write_text(MODULE.replace("/* ACTUAL */", actual), encoding="utf-8")
    host_source.write_text(HOST, encoding="utf-8")
    paths = [shim, root / "host/hos_sdl.h", root / "host/posix/windows.h", root / "host/posix/mmsystem.h", helper_path, Path(__file__)]
    receipt = {"inputs": {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}, "commands": []}
    try:
        for arch in args.arch or [None]:
            tag = arch or "native"
            module, host, missing = out / ("audio-shim-" + tag + ".dylib"), out / ("audio-host-" + tag), out / ("audio-missing-" + tag)
            common = [args.cc, "-x", "c", "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror", "-mmacosx-version-min=14.4",
                      "-I" + str(root / "host/posix")]
            if arch:
                common += ["-arch", arch]
            commands = [("link-shim", common + ["-dynamiclib", "-Wno-unused-function", "-Wl,-undefined,error", "-Wl,-U,_hos_sdl_audio_open",
                                                "-Wl,-U,_hos_sdl_audio_close", "-Wl,-U,_hos_sdl_audio_alive", str(module_source), "-o", str(module)]),
                        ("link-host", common + ["-fvisibility=hidden", "-DPROVIDER",
                                               "-Wl,-exported_symbol,_hos_sdl_audio_*",
                                               str(host_source), "-o", str(host)]),
                        ("link-missing", common + ["-fvisibility=hidden", str(host_source), "-o", str(missing)])]
            prefix = ["arch", "-" + arch] if arch else []
            commands += [("run-success", prefix + [str(host), str(module), "success"]),
                         ("run-failure", prefix + [str(host), str(module), "failure"]),
                         ("run-missing", prefix + [str(missing), str(module), "missing"])]
            for label, command in commands:
                print("COMMAND:", " ".join(command), flush=True)
                result = subprocess.run(command, cwd=out, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
                log = tag + "-" + label + ".log"
                (out / log).write_text(result.stdout, encoding="utf-8")
                receipt["commands"].append({"argv": command, "exit": result.returncode, "log": log})
                print(result.stdout, end="", flush=True)
                print("EXIT:", result.returncode, flush=True)
                if result.returncode:
                    return result.returncode
        return 0
    finally:
        (out / "manifest.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--arch", choices=("arm64", "x86_64"), action="append")
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    if sys.platform != "darwin":
        parser.error("this strict two-image service test is macOS-only")
    if args.out:
        out = args.out.resolve()
        out.mkdir(parents=True, exist_ok=False)
        return run_checks(args, out)
    with tempfile.TemporaryDirectory(prefix="darwin-audio-") as folder:
        return run_checks(args, Path(folder))


if __name__ == "__main__":
    raise SystemExit(main())
