"""The ray tracing scene's and passes' review fixes, read from their source (no game, GPU or Vulkan):

- a cascade's mesh draw is keyed by its cascade (cascade_pk, by the cascade's place among the frame's cascade blocks), and a
  kept bottom level is reused only for the same draw: the entry is compared before its program, cascade and winding are
  written (the Hyrule Field turf's shadows flickered after a reload: the nth draw of a program was another cascade's);
- a refused alpha bake takes the draw's bottom level away rather than leaving it to be placed whole and solid, and a draw
  captured this frame is not kept until its build is recorded (its bits are baked in place for the new triangles);
- a mesh draw's bits are baked again when its texture is another (by creation number) or a pack replaced its pixels;
- rt_scene_cut.comp forms no 32-bit byte offset that wraps and reads no word past the stream;
- rt_gi_trace.comp calls no smoothstep with both edges 0, and rt_gi_temporal.comp takes no non-finite ray sum in;
- rt_ao_apply.comp's kChanMinShadow is under the sun gate;
- scene_idle does nothing on a run that never turned a row on.

python -I -B tests/test_rt_scene_review_fixes.py
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def need(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def body(text, head):
    """The braces' body of the function whose definition starts with `head`"""
    at = text.index(head)
    at = text.index("{", at)
    depth = 0
    for i in range(at, len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[at:i + 1]
    raise SystemExit("FAIL: no end for " + head)


def main():
    scene = (VK / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    need("0xca5cadeull" not in body(scene, "void capture_mesh(") and "cascade_pk(p.key, S.mesh_which)" in scene,
         "capture_mesh keys a cascade's draw by its program alone")
    note = body(scene, "void scene_note_draw(")
    need("cascade_pk(p.key, (uint32_t)which)" in note and "mix(p.key, 0xca5cadeull)" not in note,
         "scene_note_draw keys a native cascade draw by its program alone")
    need(re.search(r"mesh_same\(it->second, cascade, \(uint32_t\)which,", note) is not None,
         "scene_note_draw keeps a native cascade draw's bottom level without checking it is the same draw")
    cap = body(scene, "void capture_mesh(")
    same = cap.find("const bool same = mesh_same(e, S.mesh_cascade, S.mesh_which, S.mesh_ccw, p.key);")
    written = cap.find("e.cascade = S.mesh_cascade, e.which = S.mesh_which, e.ccw = S.mesh_ccw, e.program = p.key;")
    need(0 <= same < written, "capture_mesh writes the entry's cascade, winding and program before comparing them")
    need("if (same && mesh_kept(S, e, frame))" in cap, "capture_mesh keeps another draw's bottom level")
    need(re.search(r"if \(!e\.alpha\) \{[^}]*drop_blas\(S, e\.b\);[^}]*return;", cap) is not None,
         "a refused alpha bake leaves the draw's old bottom level to be placed solid")
    tlas = body(scene, "VkAccelerationStructureKHR scene_tlas(")
    need(re.search(r"b\.built = 0;\s*if \(frame < b\.retry \|\| md\.cap != e\.cap \|\| md\.cards != e\.cards\) continue;", tlas) is not None,
         "a draw captured this frame stays kept with its old bottom level when its build is left out")
    idle = body(scene, "void scene_idle(")
    need("!ever_on.load(" in idle.split("\n")[2] or "!ever_on.load(" in idle[:400],
         "scene_idle sweeps and logs on a run that never turned a row on")

    hit = (VK / "vk_rt_hit.cpp").read_text(encoding="utf-8")
    bake = body(hit, "Region mesh_bake(")
    need("m.texture != b.texture" in bake and "m.pack != b.pack" in bake, "mesh_bake keeps bits baked from another texture")
    need("mb.texture = " in cap and "mb.pack = " in cap, "capture_mesh does not say the cards' texture to mesh_bake")

    cut = (VK / "shaders" / "rt_scene_cut.comp").read_text(encoding="utf-8")
    coord = body(cut, "bool coordinate(")
    need("const uint byte = pc.vskew + (pc.base_vertex + index) * pc.stride;" not in coord and "(room - pc.vskew) / pc.stride" in coord,
         "rt_scene_cut.comp forms a byte offset that can wrap")
    need("((byte + wide) | 3u) >= pc.vbytes" in coord, "rt_scene_cut.comp's word_at may read the word past the stream")

    trace = (VK / "shaders" / "rt_gi_trace.comp").read_text(encoding="utf-8")
    need("smoothstep(0.5 * fb.depth_k.z, 1.5 * fb.depth_k.z, hit_t)" not in trace.replace(
        "fb.depth_k.z > 0.0 ? smoothstep(0.5 * fb.depth_k.z, 1.5 * fb.depth_k.z, hit_t)", ""),
         "rt_gi_trace.comp's smoothstep may have both edges 0")
    temporal = (VK / "shaders" / "rt_gi_temporal.comp").read_text(encoding="utf-8")
    need("const vec4 now = texelFetch(raw, g, 0);" not in temporal and "isnan(now_raw)" in temporal,
         "rt_gi_temporal.comp takes a non-finite ray sum in")

    apply = (VK / "shaders" / "rt_ao_apply.comp").read_text(encoding="utf-8")
    need(re.search(r"op == kChanMinShadow\) v = min\(m\[i\], lit\), gated = true;", apply) is not None,
         "rt_ao_apply.comp's kChanMinShadow is not under the sun gate")
    print("ok: test_rt_scene_review_fixes")


if __name__ == "__main__":
    main()
