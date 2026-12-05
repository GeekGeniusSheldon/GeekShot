"""The falling leaves cast the sun's shadow: their draws are captured and placed for the sun's rays alone.

The game draws Kokiri's falling leaves (program 5bea5f63bbd3d665: an instanced quad its vertex stage places from the game's
particle buffers) over the lit scene, depth tested and not written, and in none of its sun cascades, so its own light gives
them no shadow. gpu/vk/vk_rt_scene.cpp's leaf_program names the program (kLeafProgram, 5bea5f63bbd3d665); leaf_note captures their draws by transform feedback into the leaves' own arena, kept for the next frame's top
level (they are drawn after this frame's); each leaf quad gets one opacity micromap from its coordinates and its texture's
alpha, every captured triangle pointing at its leaf's own (a 16-bit index stream, t % the leaf's triangles); the instances are kBlocker,
the bit only the sun's shadow rays take (vk_rt_mask.cpp's kShadowMask, and GI's own ray toward the sun), not the AO's,
GI's bounces' or reflections'. This checks, from the source:

  - leaf_program takes 5bea5f63bbd3d665, and the device asks for transform feedback for it, whatever RX_VK_RT_XFB says;
  - scene_note_draw hands a leaf program's scene draws to leaf_note;
  - a leaf's capture goes into the leaves' arena and to leaf_late, which begin_frame carries to the next frame (leaf_now)
    and scene_tlas places with the frame's mesh draws;
  - the leaf's bottom level takes its micromap through its 16-bit index stream (t % the leaf's triangles, up to 64);
  - both placements give a leaf kBlocker;
  - kBlocker is in the sun's mask and in none of the AO's, reflections' or GI bounces' masks;
  - the sun's ray asks the leaves with the two-sided cards (every hit a hit), not through the back-face rule, which took a
    landed leaf's shadow when its back faced the ground.

Each check is run on broken copies too and must catch every one.

    python -I -B tests/test_rt_leaf_casters.py
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
SCENE = ROOT / "gpu" / "vk" / "vk_rt_scene.cpp"
MASK = ROOT / "gpu" / "vk" / "vk_rt_mask.cpp"
REFL = ROOT / "gpu" / "vk" / "vk_rt_refl.cpp"
GI = ROOT / "gpu" / "vk" / "shaders" / "rt_gi_trace.comp"
AO = ROOT / "gpu" / "vk" / "shaders" / "rt_ao_trace.comp"

NEEDED = [
    ("the falling leaves' program is not named", "constexpr uint64_t kLeafProgram = 0x5bea5f63bbd3d665ull;"),
    ("leaf_program does not take the leaves' program alone", "bool leaf_program(uint64_t key) { return key == kLeafProgram; }"),
    ("the device does not ask for transform feedback for the leaves", "and for the falling leaves', leaf_program)\n    for (const auto& e : all)\n        if (!strcmp(e.extensionName, VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME)) {"),
    ("a leaf program's scene draw is not handed to leaf_note",
     "if (scene && !cascade && area == S.area && S.area && leaf_program(p.key)) return void(leaf_note(S, s, p, d, frame));"),
    ("a leaf's capture does not go into the leaves' arena",
     "mp.result = x.leaf ? M.leaf_arena_address + M.leaf_arena_used : M.mesh_arena_address + M.mesh_arena_used;"),
    ("a leaf's capture is not kept for the next frame", "M.leaf_late.push_back(md);"),
    ("begin_frame does not carry the leaves", "if (frame == S.frame + 1) S.leaf_now = std::move(S.leaf_late);"),
    ("scene_tlas does not place the carried leaves", "S.mesh_draws.insert(S.mesh_draws.end(), S.leaf_now.begin(), S.leaf_now.end());"),
    ("the micromaps' index stream is not t % prims", "for (size_t t = 0; t < pattern.size(); t++) pattern[t] = (uint16_t)(t % lc.prims);"),
    ("the index stream is not written", "vkCmdUpdateBuffer(cmd, lc.index, at, std::min<uint64_t>(65536, kLeafIndexBytes - at), (const uint8_t*)pattern.data() + at);"),
    ("the leaf's bottom level does not take its micromap by its index stream",
     "k.omm.indexType = VK_INDEX_TYPE_UINT16, k.omm.indexBuffer.deviceAddress = lc->second.index_address, k.omm.indexStride = 2;"),
    ("a leaf of more than two triangles is not cut", "lc.prims < 1 || lc.prims > kLeafPrims"),
    ("a kept leaf is not kBlocker",
     "in.mask = e.leaf ? kBlocker : e.cascade ? (e.cards ? kCascade | kCaster : kCaster) : e.cards ? kFoliage : kOpaque;"),
    ("a built leaf is not kBlocker",
     "in.mask = e.leaf ? kBlocker : e.cascade ? (md.cards ? kCascade | kCaster : kCaster) : md.cards ? kFoliage : kOpaque;"),
]


def problems(scene, mask, refl, gi, ao):
    bad = [why for why, text in NEEDED if text not in scene]
    sm = re.search(r"kShadowMask = ([^;]*);", mask)
    am = re.search(r"kAoMask = ([^,]*),", mask)
    if not sm or "kBlocker" not in sm.group(1):
        bad.append("the sun's mask does not take kBlocker")
    if not am or "kBlocker" in am.group(1):
        bad.append("the AO's mask takes kBlocker")
    rm = re.search(r'constexpr int kMask = \(int\)\(([^)]*)\)', refl)
    if not rm or "kBlocker" in rm.group(1):
        bad.append("the reflections' mask takes kBlocker")
    # (a leaf is a two-sided card: the sun's ray from the ground under a landed leaf meets its back within the back-face
    # rule's reach, so the leaves are asked with the cards, every hit a hit, not through occluded())
    tm = re.search(r"const uint two_sided = (0x[0-9a-fA-F]+)u;", ao)
    if not tm or not int(tm.group(1), 16) & 0x40 or "occluded(Os + N * u.extra.x, dir, u.shadow.y, sun_mask & ~two_sided)" not in ao:
        bad.append("the sun's ray takes the leaves through the back-face rule")
    # (GI's bounce rays must not meet a leaf; its own ray toward the sun from a hit is a sun ray, and may)
    for mk, rest in re.findall(r"rayQueryInitializeEXT\([^,]*, [^,]*, (?:[^,]*, )?(0x[0-9a-fA-F]+), ([^;]*);", gi):
        if int(mk, 16) & 0x40 and "fb.sun.xyz" not in rest:
            bad.append("a GI bounce ray takes kBlocker (%s)" % mk)
    return bad


def main():
    scene, mask = SCENE.read_text(encoding="utf-8"), MASK.read_text(encoding="utf-8")
    refl, gi = REFL.read_text(encoding="utf-8"), GI.read_text(encoding="utf-8")
    ao = AO.read_text(encoding="utf-8")
    failed = problems(scene, mask, refl, gi, ao)
    for why, text in NEEDED:
        if not problems(scene.replace(text, "/* broken */", 1), mask, refl, gi, ao):
            failed.append("the broken variant '%s' was not caught" % why)
    if not problems(scene, mask.replace("kAoMask = kOpaque", "kAoMask = kBlocker | kOpaque", 1), refl, gi, ao):
        failed.append("the broken variant 'AO takes kBlocker' was not caught")
    if not problems(scene, mask, refl, gi, ao.replace("const uint two_sided = 0x5au;", "const uint two_sided = 0x1au;", 1)):
        failed.append("the broken variant 'the leaves through the back-face rule' was not caught")
    if failed:
        print("FAIL: test_rt_leaf_casters\n  " + "\n  ".join(failed))
        return 1
    print("PASS: falling leaves captured, carried a frame, cut by their quad's micromap, for the sun's rays alone (kBlocker); "
          "broken variants caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
