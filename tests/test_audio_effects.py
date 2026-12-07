"""The game's reverb, delay and biquad filter on a sub mix (AddReverb, AddDelay, AddBiquadFilter and their setters),
through the actual HLE entry points, RequestUpdateAudioRenderer's commit and the mixer's effects_frame cut from
host/nn_audio.c, on authored samples: no game, SDK or audio device (tests/audio_effects_test.c).

A call host/nn_audio.c does not implement gets the generic import stub's behaviour (x0 = 0, nothing else), as the game
gets it: before the effects were implemented the mix stayed dry, and the check fails on its first early reflection.
Each run has both switches cleared but the one it checks: none (every case), HOS_AUDIO_NO_EFFECTS=1 (every mix left
as it is) and HOS_AUDIO_NO_REVERB=1 (the reverb passes its input, the delay and the filter still run).

python -I -B tests/test_audio_effects.py [--cc clang] [--source host/nn_audio.c]   (default: $CC, else gcc, else clang)
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/compiler_command.py: python -I leaves this folder off)
from compiler_command import compiler_command, parse_compiler   # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}"]
ROOT = Path(__file__).resolve().parents[1]
SWITCHES = ("HOS_AUDIO_NO_EFFECTS", "HOS_AUDIO_NO_REVERB")
# (every call the test makes; one the source does not implement is the import stub's)
CALLS = [
    "_ZN2nn5audio9AddReverbEPNS0_19AudioRendererConfigEPNS0_10ReverbTypeEPvmPNS0_10SubMixTypeEi",
    "_ZN2nn5audio20SetReverbInputOutputEPNS0_10ReverbTypeEPKaS4_i",
    "_ZN2nn5audio16SetReverbEnabledEPNS0_10ReverbTypeEb",
    "_ZN2nn5audio18SetReverbEarlyModeEPNS0_10ReverbTypeENS1_9EarlyModeE",
    "_ZN2nn5audio17SetReverbLateModeEPNS0_10ReverbTypeENS1_8LateModeE",
    "_ZN2nn5audio18SetReverbEarlyGainEPNS0_10ReverbTypeEf",
    "_ZN2nn5audio17SetReverbLateGainEPNS0_10ReverbTypeEf",
    "_ZN2nn5audio19SetReverbReverbGainEPNS0_10ReverbTypeEf",
    "_ZN2nn5audio16SetReverbOutGainEPNS0_10ReverbTypeEf",
    "_ZN2nn5audio16SetReverbDryGainEPNS0_10ReverbTypeEf",
    "_ZN2nn5audio32SetReverbHighFrequencyDecayRatioEPNS0_10ReverbTypeEf",
    "_ZN2nn5audio18SetReverbDecayTimeEPNS0_10ReverbTypeENS_8TimeSpanE",
    "_ZN2nn5audio21SetReverbPredelayTimeEPNS0_10ReverbTypeENS_8TimeSpanE",
    "_ZN2nn5audio8AddDelayEPNS0_19AudioRendererConfigEPNS0_9DelayTypeEPvmPNS0_10SubMixTypeENS_8TimeSpanEi",
    "_ZN2nn5audio19SetDelayInputOutputEPNS0_9DelayTypeEPKaS4_i",
    "_ZN2nn5audio12SetDelayTimeEPNS0_9DelayTypeENS_8TimeSpanE",
    "_ZN2nn5audio12GetDelayTimeEPKNS0_9DelayTypeE",
    "_ZN2nn5audio14SetDelayInGainEPNS0_9DelayTypeEf",
    "_ZN2nn5audio20SetDelayFeedbackGainEPNS0_9DelayTypeEf",
    "_ZN2nn5audio15AddBiquadFilterEPNS0_19AudioRendererConfigEPNS0_16BiquadFilterTypeEPNS0_10SubMixTypeE",
    "_ZN2nn5audio26SetBiquadFilterInputOutputEPNS0_16BiquadFilterTypeEPKaS4_i",
    "_ZN2nn5audio24SetBiquadFilterParameterEPNS0_16BiquadFilterTypeERKNS0_22TBiquadFilterParameterIfEE",
    "_ZN2nn5audio20GetReverbInputOutputEPKNS0_10ReverbTypeEPaS4_Pii",
    "_ZN2nn5audio15SetDelayDryGainEPNS0_9DelayTypeEf",
    "_ZN2nn5audio21SetDelayChannelSpreadEPNS0_9DelayTypeEf",
    "_ZN2nn5audio15SetDelayEnabledEPNS0_9DelayTypeEb",
    "_ZN2nn5audio16IsDelayRemovableEPKNS0_9DelayTypeE",
    "_ZN2nn5audio18RemoveBiquadFilterEPNS0_19AudioRendererConfigEPNS0_16BiquadFilterTypeEPNS0_10SubMixTypeE",
]
HLE_SECTION = "/* ---- Reverb, Delay, BiquadFilter: AddReverb("


def function(source, marker):
    start = source.index(marker)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc")
    parser.add_argument("--source", type=Path, default=ROOT / "host/nn_audio.c")
    args = parser.parse_args()
    cc = parse_compiler(args.cc) if args.cc is not None else compiler_command("CC", "gcc", "clang")
    if not cc or not cc[0]:
        raise SystemExit("missing C compiler (set CC or install gcc or clang)")
    source = args.source.read_text(encoding="utf-8")
    chunks = [
        source[source.index("#define FRAME"):source.index("/* ---- wave buffers")],
        function(source, "static void release_wb("),
        source[source.index("/* ---- I3DL2 reverb ("):source.index("/* ---- the mixer")],
        source[source.index("/* ---- parameter updates"):source.index("/* The mixer's next deadline.")],
        function(source, "static void ret_float("),
    ]
    if "static void renderer_update(" not in source:   # (an older source, main's: the update as its commit was)
        chunks.append("static void renderer_update(int64_t (*now)(void)) { (void)now; au_lock(); commit(); au_unlock(); }")
    if HLE_SECTION in source:
        chunks.append(source[source.index(HLE_SECTION):])
    implemented = set(re.findall(r"^HLE\((\w+)\)", "\n".join(chunks), re.M))
    chunks += ["HLE(%s) { RET(0); }   /* (the import stub's) */" % s for s in CALLS if s not in implemented]
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    with tempfile.TemporaryDirectory(prefix="audio-effects-") as tmp:
        directory = Path(tmp)
        (directory / "audio_effects.inc").write_text("\n".join(chunks), encoding="utf-8")
        exe = directory / "audio_effects.exe"
        subprocess.run(cc + ["-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-include", str(ROOT / "gpu/vk/compat/longshot_env.h"),
                        "-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-parameter",
                        "-I" + str(directory), str(ROOT / "tests/audio_effects_test.c"), "-lm", "-o", str(exe)],
                       check=True, creationflags=flags)
        clean = {k: v for k, v in os.environ.items() if k.upper() not in SWITCHES}   # (none from the caller's shell)
        for mode, switch in (("all", None), ("dry", "HOS_AUDIO_NO_EFFECTS"), ("noreverb", "HOS_AUDIO_NO_REVERB")):
            env = dict(clean, **({switch: "1"} if switch else {}))
            result = subprocess.run([str(exe), mode], env=env, creationflags=flags, capture_output=True, text=True,
                                    encoding="utf-8", errors="replace", timeout=120)
            print(result.stdout, end="")
            print(result.stderr, end="", file=sys.stderr)
            if result.returncode:
                raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
