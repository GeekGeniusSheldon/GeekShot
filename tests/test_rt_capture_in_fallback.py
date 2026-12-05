"""The ray tracing scene's capture of a fallback mesh draw (the foliage), read from the source (no game, GPU or Vulkan):

- it runs inside fallback_record, after the barrier that follows the fallback's stages and before the draw's pass begins
  again, so no pass of the game's is ended for it, and not from scene_after_draw after the draw;
- capture_mesh records no barrier of its own on the frame's path (the static shadow map's path keeps its chain: its
  reservation is read by the dispatch after it);
- a draw whose fallback did not run captures nothing (the records buffer is another draw's then) but takes its draw's number.

python -I -B tests/test_rt_capture_in_fallback.py
"""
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
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    scene = (VK / "vk_rt_scene.cpp").read_text(encoding="utf-8")
    rec = body(draw, "bool fallback_record(")
    last_barrier = rec.rfind("full_barrier(cmd);")
    hook = rec.find("rt::scene_fallback_recorded(cmd, p)")
    need(hook > last_barrier >= 0, "the capture is not after the barrier that follows the fallback's stages")
    need(rec.find("return true;", hook) > hook and "begin_pass" not in rec, "the capture is not before the draw's pass")

    after = body(scene, "void scene_after_draw(")
    need("capture_mesh(" not in after, "scene_after_draw still captures after the draw (a pass ended for it)")
    need("mesh_nth[" in after and "static_mesh_nth[" in after, "a draw whose fallback did not run does not take its number")
    hooked = body(scene, "void scene_fallback_recorded(")
    need("capture_mesh(M, cmd, p)" in hooked and "M.mesh_pending = false" in hooked, "scene_fallback_recorded does not capture")

    cap = body(scene, "void capture_mesh(")
    need("full_barrier(" not in cap, "capture_mesh records a barrier on the frame's path")
    static = body(scene, "void capture_static_mesh(")
    need(static.count("full_barrier(") >= 3, "the static shadow map's capture lost the barriers its reservation needs")
    print("ok: the fallback mesh capture runs where the records are written, with no pass ended and no barrier of its own")


if __name__ == "__main__":
    main()
