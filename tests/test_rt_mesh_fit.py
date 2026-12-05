"""The ray tracing shaders read the mesh fallback's records with the renderer's own line length: the record buffer's size in
words (MESH_FALLBACK_RECORD_WORDS, gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv.h) divided by the program's record
words (MeshFallbackFit). rt_scene_mesh.comp, rt_scene_omm.comp and rt_hit_uvhash.comp write that size out as `(N << 20)`;
the buffer was once doubled (16M words to 32M) and they kept the old one, so every captured mesh draw (grass, foliage, the
cascades' meshes) read the wrong words of its records. This fails when one of them drifts from the constant again.

    python -I -B tests/test_rt_mesh_fit.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHADERS = ("rt_scene_mesh.comp", "rt_scene_omm.comp", "rt_hit_uvhash.comp")


def main():
    header = (ROOT / "gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv.h").read_text(encoding="utf-8")
    m = re.search(r"MESH_FALLBACK_RECORD_WORDS\s*=\s*(\d+)u\s*<<\s*(\d+)\s*;", header)
    if not m:
        print("FAIL: MESH_FALLBACK_RECORD_WORDS not found in emit_spirv.h")
        return 1
    want = int(m.group(1)) << int(m.group(2))
    problems = []
    for name in SHADERS:
        text = (ROOT / "gpu/vk/shaders" / name).read_text(encoding="utf-8")
        sizes = re.findall(r"\((\d+)u\s*<<\s*(\d+)\)\s*/\s*max\(", text)
        if len(sizes) != 2:
            problems.append("%s: expected 2 uses of the record fit, found %d" % (name, len(sizes)))
        for a, b in sizes:
            if int(a) << int(b) != want:
                problems.append("%s: uses %d words, MESH_FALLBACK_RECORD_WORDS is %d" % (name, int(a) << int(b), want))
    if problems:
        print("FAIL: test_rt_mesh_fit\n  " + "\n  ".join(problems))
        return 1
    print("PASS: the three ray tracing shaders read the mesh fallback's records at its %d-word line length" % want)
    return 0


if __name__ == "__main__":
    sys.exit(main())
