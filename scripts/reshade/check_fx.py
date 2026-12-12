"""Build the development-only ReShade FX probe and exercise real upstream shaders.

The preprocessor is adapted by build-compile's reshade_preprocessor example, which this runs with cargo (release), or
by the one LONGSHOT_RESHADE_PREPROCESSOR names, built already from this checkout (CI's tests job builds it once, before
the checks)."""

import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib


def main():
    probe_source = Path(__file__).resolve().parent
    root = probe_source.parents[1]

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reshade-source", default=root / "third_party" / "reshade_fx", type=Path,
                        help="ReShade compiler source tree (defaults to vendored sources)")
    parser.add_argument("--shader-dir", type=Path, help="optionally test the Shaders directory of reshade-shaders")
    parser.add_argument("--spirv-headers", required=True, type=Path, help="include directory containing spirv.hpp")
    parser.add_argument("--cxx", default="clang++", help="C++ compiler (LLVM-MinGW on Windows)")
    parser.add_argument("--cargo", default="cargo", help="cargo, which writes the preprocessor as the build adapts it")
    args = parser.parse_args()

    bridge = root / "gpu" / "vk" / "reshade"
    upstream = args.reshade_source / "source"
    sources = [
        upstream / f"effect_{name}.cpp"
        for name in ("codegen_spirv", "expression", "lexer", "parser_exp", "parser_stmt", "symbol_table")
    ]

    windows = os.name == "nt"
    with tempfile.TemporaryDirectory(prefix="longshot-fx-") as temp:
        tmp = Path(temp)
        # (the preprocessor as the build adapts it: builder/crates/build-compile's reshade_preprocessor)
        adapted = tmp / "effect_preprocessor.cpp"
        built = os.environ.get("LONGSHOT_RESHADE_PREPROCESSOR")
        if built:
            subprocess.run([built, str(upstream), str(adapted)], cwd=root / "builder", check=True)
        else:
            subprocess.run([args.cargo, "run", "-q", "--release", "-p", "build-compile", "--example", "reshade_preprocessor",
                            "--", str(upstream), str(adapted)], cwd=root / "builder", check=True)
        sources.append(adapted)
        exe = tmp / ("fx_probe.exe" if windows else "fx_probe")
        # Upstream FX uses filesystem::u8string as a std::string (/Zc:char8_t- with MSVC).
        command = [args.cxx, "-std=c++20", "-O0", "-fno-char8_t"]
        if windows:
            command += ["-municode", "-static", "-include", "share.h"]
        for include in (bridge, upstream, args.spirv_headers, root / "third_party" / "stb_image"):
            command += ["-I", str(include)]
        units = [probe_source / "fx_probe.cpp", bridge / "fx_compile.cpp", bridge / "fx_files.cpp", bridge / "fx_preset.cpp",
                 bridge / "fx_texture.cpp", *sources]
        # (each source compiled on its own, all at once, then linked: the same flags as one command, in a fraction of the time)
        objects = [tmp / f"{i}-{unit.stem}.o" for i, unit in enumerate(units)]
        compiles = [subprocess.Popen([*command, "-c", "-o", obj, unit]) for unit, obj in zip(units, objects)]
        failed = [unit.name for unit, c in zip(units, compiles) if c.wait()]
        if failed:
            raise SystemExit(f"compile failed: {', '.join(failed)}")
        link = [args.cxx] + (["-municode", "-static"] if windows else [])
        subprocess.run([*link, "-o", exe, *objects], check=True)

        fixtures = {
            "Daltonize.fx": {"technique Daltonize 1", "uniform Type", "bindings 1 1"},
            "LUT.fx": {"technique LUT 1", "uniform fLUT_AmountChroma", "texture texLUT", "bindings 2 2"},
        }
        for name, expected in fixtures.items() if args.shader_dir else ():
            result = subprocess.run([exe, args.shader_dir / name], text=True, capture_output=True, encoding="utf-8")
            if result.returncode:
                raise SystemExit(f"{name}: probe failed ({result.returncode})\n{result.stderr}")
            missing = expected.difference(result.stdout.splitlines())
            if missing:
                raise SystemExit(f"{name}: missing metadata {sorted(missing)}\n{result.stdout}")
            print(f"{name}: techniques, bindings and SPIR-V entry points verified")

        shaders = tmp / "Shaders"
        shaders.mkdir()
        invalid = shaders / "effetto-è.fx"
        invalid.write_text('#include "missing.fxh"\n', encoding="utf-8")
        result = subprocess.run([exe, invalid], text=True, capture_output=True, encoding="utf-8")
        if result.returncode != 1 or "missing.fxh" not in result.stderr:
            raise SystemExit(f"Missing include was not reported: {result.stderr}")
        print("Missing include: diagnostic verified with a non-ASCII source path")

        (tmp / "outside.fxh").write_text('#error OUTSIDE_SHADER_ROOT\n', encoding="utf-8")
        invalid.write_text('#define OUTSIDE "../outside.fxh"\n#include OUTSIDE\n', encoding="utf-8")
        result = subprocess.run([exe, invalid], text=True, capture_output=True, encoding="utf-8")
        if result.returncode != 1 or "could not open included file" not in result.stderr or "OUTSIDE_SHADER_ROOT" in result.stderr:
            raise SystemExit(f"Include left the shader root: {result.stderr}")
        print("Include confinement: macro-expanded traversal blocked")

        preset = tmp / "Preset.ini"
        preset.write_text("\ufeffTechniques=A@one.fx,B@two.fx\nTechniqueSorting=B@two.fx,A@one.fx\n"
                          "PreprocessorDefinitions=SWITCH=1\n[one.fx]\nPreprocessorDefinitions=SWITCH=2\n"
                          "Amount=0.5\n", encoding="utf-8")
        result = subprocess.run([exe, preset], check=True, text=True, capture_output=True, encoding="utf-8")
        expected = ["B@two.fx", "A@one.fx", "SWITCH=2", "Amount=0.5"]
        if result.stdout.splitlines() != expected:
            raise SystemExit(f"Preset metadata differs: {result.stdout}")
        print("Preset INI: technique order, local definitions and uniform values verified")

        pack = root / "game" / "mods" / "reshade-presets" / "reshade"
        result = subprocess.run([exe, "--pack", pack], text=True, capture_output=True, encoding="utf-8")
        compiled = [line for line in result.stdout.splitlines() if line.startswith("preset ")]
        if result.returncode or len(compiled) != 25:
            raise SystemExit(f"Longshot's presets failed ({result.returncode}, {len(compiled)} of 25): {result.stderr}")
        print("Longshot's 25 presets compile from memory with the expected uniforms; nothing read outside the folder")

        # `#if exists` of a pack's files in memory answers as `#include` finds them: beside the shader and its includes,
        # never outside the pack's shader folder.
        optional = tmp / "optional-pack"
        (optional / "presets").mkdir(parents=True)
        (optional / "shaders").mkdir()
        (optional / "presets" / "a.ini").write_text("Techniques=Tint@Tint.fx\n", encoding="utf-8")
        (optional / "shaders" / "Opt.fxh").write_text("#define TINT 0.5\n", encoding="utf-8")
        (optional / "shaders" / "Tint.fx").write_text(
            '#if exists "Opt.fxh"\n  #include "Opt.fxh"\n#else\n  #error NOT_FOUND\n#endif\n'
            '#if exists("Absent.fxh") || exists("../presets/a.ini")\n  #error FOUND_OUTSIDE\n#endif\n'
            'void VS(in uint id : SV_VertexID, out float4 pos : SV_Position) { pos = float4(id == 2 ? 3 : -1, '
            'id == 1 ? -3 : 1, 0, 1); }\n'
            'float4 PS(float4 pos : SV_Position) : SV_Target { return TINT; }\n'
            'technique Tint { pass { VertexShader = VS; PixelShader = PS; } }\n', encoding="utf-8")
        result = subprocess.run([exe, "--pack", optional], text=True, capture_output=True, encoding="utf-8")
        if result.returncode or "preset presets/a.ini sdr" not in result.stdout.splitlines():
            raise SystemExit(f"`exists` of a file in memory ({result.returncode}): {result.stderr}")
        print("`#if exists`: finds a pack's files in memory, nothing outside its shaders")

        example = probe_source / "examples" / "TintedHighlights.fx"
        result = subprocess.run([exe, example], check=True, text=True, capture_output=True, encoding="utf-8")
        if "technique TintedHighlights 2" not in result.stdout.splitlines() or result.stdout.count("bindings 1 1") != 2:
            raise SystemExit(f"TintedHighlights: unexpected pass bindings:\n{result.stdout}")
        print("TintedHighlights: both graphics passes compile with their texture bindings")

        def chunk(kind, data):
            return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

        png = tmp / "LUT.png"
        png.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0)) +
                        chunk(b"IDAT", zlib.compress(bytes([0, 17, 34, 51, 255]))) + chunk(b"IEND", b""))
        result = subprocess.run([exe, png], text=True, capture_output=True, encoding="utf-8")
        if result.returncode or result.stdout.strip() != "1x1 17 34 51 255":
            raise SystemExit(f"PNG input did not retain RGBA values: {result.stdout} {result.stderr}")
        print("PNG texture: RGBA values verified")


if __name__ == "__main__":
    main()
