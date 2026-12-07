"""The ray tracing scene reads the mesh compute fallback's records in the layout the fallback writes them.

Upstream #906 made the fallback's mesh stage store its records line after line by default (soa: word l of record k at
H + l * fit + k, fit = MESH_FALLBACK_RECORD_WORDS / W, emit_spirv.h's MeshFallbackFit). The scene's readers kept reading
record after record (H + k * W + l): every mesh-shader draw's corners were other records' validity words, its triangles
NaN, and no grass, plant or tree's leaves were in the structure (Kokiri Forest: the depth agreement 56 %, 87 % with
RX_VK_MESH_FB_LAYOUT=aos). So this checks, from the source text:

  - each shader that reads the records (rt_scene_mesh.comp, rt_scene_omm.comp, rt_hit_uvhash.comp) has record_word(), whose
    soa branch uses the fit emit_spirv.h's constants give, and reads no record word but through it (no "* pc.words");
  - each holds the draw's count to the records that fit (the count word counts past the area's end too);
  - vk_rt_scene.cpp passes the layout to them: every push's words is record_words(p), which sets the top bit from
    mesh_fallback_layout() (but a transform feedback capture's, 4 words a corner of its own buffer);
  - modelled: the soa writer's index (WriteFallbackLines, H + line * fit + record) and the shader's record_word agree over a
    grid of record sizes and records, and the largest index stays inside the area (H + RECORD_WORDS);
  - modelled: no reader of a card's lines (rt_scene_omm.comp, rt_hit_uvhash.comp) reads a line its record does not have.
    vk_rt_scene.cpp puts a card's coordinates at its record's last three lines (u, v and the layer: mesh_uv = 1 + lines - 3)
    or, for a leaf cut by its outline alone, its last two (mesh_uv = 1 + lines - 2: no layer line). Line uv + 2 of such a
    record is line W, which soa puts at H + W * fit + record: past the 128 MB area, an unmapped page. rt_hit_uvhash.comp read
    it for every capture on a device without opacity micromaps (every card of RADV's; RX_VK_RT_OMM=0 elsewhere): the GPU's
    page fault, the device lost on the first ray-traced frames over Hyrule Field's grass (an MMU fault on an RTX 5080, a
    TCP read fault on an RX 9070 XT). Every read of a line from uv on must be under its own `line < (pc.words & 0xffffu)`
    on its source line, or be a line every record has.

Each source check is also run on a broken copy (the record-after-record index back, the clamp taken out, a raw words, a
card's layer read without its guard) and must catch it.

    python -I -B tests/test_rt_mesh_records_layout.py
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
SHADERS = ("rt_scene_mesh.comp", "rt_scene_omm.comp", "rt_hit_uvhash.comp")


def constants():
    h = (ROOT / "gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv.h").read_text(encoding="utf-8")
    header = int(re.search(r"MESH_FALLBACK_HEADER_WORDS\s*=\s*(\d+)", h).group(1))
    m = re.search(r"MESH_FALLBACK_RECORD_WORDS\s*=\s*(\d+)u?\s*<<\s*(\d+)", h)
    return header, int(m.group(1)) << int(m.group(2)), (m.group(1), m.group(2))


def shader_problems(name, text, shift):
    bad = []
    fn = re.search(r"uint record_word\(uint h, uint k, uint l\) \{(.*?)\n\}", text, re.S)
    if not fn:
        return [name + ": no record_word(h, k, l)"]
    body = fn.group(1)
    if "0x80000000u" not in body:
        bad.append(name + ": record_word does not read the layout from the top bit of pc.words")
    if "(%su << %s)" % shift not in body:
        bad.append(name + ": record_word's fit is not MESH_FALLBACK_RECORD_WORDS / W (%s << %s)" % shift)
    if not re.search(r"h \+ l \* \(.*?\) \+ k", body) or "h + k * w + l" not in body:
        bad.append(name + ": record_word is not H + l * fit + k (soa) / H + k * W + l (aos)")
    rest = text[:fn.start()] + text[fn.end():]
    if re.search(r"\*\s*pc\.words\b", rest):
        bad.append(name + ": a record word indexed with * pc.words, not through record_word")
    if not re.search(r"const uint n = min\(r\.w\[0\], \(%su << %s\) / max\(pc\.words & 0xffffu, 1u\)\);" % shift, rest):
        bad.append(name + ": the draw's count is not held to the records that fit")
    return bad


def scene_problems(text):
    bad = []
    if not re.search(r"uint32_t record_words\(const Program& p\) \{\s*return p\.fallback_record_words \| "
                     r"\(mesh_fallback_layout\(\) == 1 \? 0x80000000u : 0u\);", text):
        bad.append("vk_rt_scene.cpp: record_words(p) does not set the top bit from mesh_fallback_layout()")
    for m in re.finditer(r"\b(mp|op|mb)\.words = ([^,;]+)", text):
        tail = text[m.end():text.find(";", m.end())]
        if m.group(2).strip() == "4" and "0x80000000u" in tail:
            continue   # (a transform feedback capture's clip positions, 4 words a corner of their own buffer: not the fallback's)
        if m.group(2).strip() != "record_words(p)":
            bad.append("vk_rt_scene.cpp: %s.words = %s, not record_words(p)" % (m.group(1), m.group(2).strip()))
    return bad


def model_problems(header, record_words):
    bad = []
    for w in (5, 7, 8, 9, 11, 12, 31):
        fit = record_words // w
        for k in (0, 1, 2, 63, 64, 1000, fit - 1):
            for l in range(w):
                writer = header + l * fit + k   # (WriteFallbackLines' store: H + line * fit + record)
                reader = header + l * (record_words // max(w, 1)) + k   # (record_word's soa branch)
                if writer != reader:
                    bad.append("model: W %d record %d word %d: written at %d, read at %d" % (w, k, l, writer, reader))
                if reader >= header + record_words:
                    bad.append("model: W %d record %d word %d read at %d, past the area" % (w, k, l, reader))
    return bad


CARD_READERS = ("rt_scene_omm.comp", "rt_hit_uvhash.comp")


def card_rules(scene):
    """The lines before the record's end that vk_rt_scene.cpp puts a card's first coordinate at (3: u, v, layer; 2: u, v)"""
    return sorted({int(m.group(1)) for m in re.finditer(r"S\.mesh_uv = 1 \+ lines - (\d+)", scene)})


def card_line_problems(name, text, rules):
    """Each read of a line from pc.uv on, for every record size and both of vk_rt_scene.cpp's places for the coordinates:
    the line is inside the record (W words: lines 0 to W - 1), or the read is guarded on its source line by that line
    being under pc.words' count"""
    bad = []
    if rules != [2, 3]:
        return [name + ": vk_rt_scene.cpp's card coordinates are not at 1 + lines - 3 and 1 + lines - 2 (%s): update the model" % rules]
    reads = 0
    for src in text.splitlines():
        for m in re.finditer(r"record_word\([^,()]+, [^,()]+(?:\([^()]*\))?[^,()]*, (pc\.uv(?: \+ (\d+)u)?)\)", src):
            reads += 1
            plus = int(m.group(2) or 0)
            guarded = re.search(re.escape(m.group(1)) + r" < \(pc\.words & 0xffffu\)", src) is not None
            for back in rules:
                for w in range(back + 1, 41):   # (W = the validity word and the lines; at least the coordinates)
                    uv = w - back
                    if uv + plus >= w and not guarded:
                        bad.append("%s: reads line %s, line %d of a %d-word record (coordinates %d before its end): past the record"
                                   % (name, m.group(1), uv + plus, w, back))
                        break
                else:
                    continue
                break
    if not reads:
        bad.append(name + ": no read of a card's lines through record_word(..., pc.uv...)")
    return bad


def main():
    header, record_words, shift = constants()
    texts = {n: (ROOT / "gpu/vk/shaders" / n).read_text(encoding="utf-8") for n in SHADERS}
    scene = (ROOT / "gpu/vk/vk_rt_scene.cpp").read_text(encoding="utf-8")
    rules = card_rules(scene)
    bad = [p for n in SHADERS for p in shader_problems(n, texts[n], shift)] + scene_problems(scene) + model_problems(header, record_words)
    bad += [p for n in CARD_READERS for p in card_line_problems(n, texts[n], rules)]
    # (broken copies: each must be caught)
    mesh = texts["rt_scene_mesh.comp"]
    broken = {
        "the record-after-record index back": mesh.replace("r.w[record_word(header, tri + c, 0u)]",
                                                           "r.w[header + (tri + c) * pc.words]"),
        "the clamp taken out": re.sub(r"const uint n = min\(r\.w\[0\],[^;]*;", "const uint n = r.w[0];", mesh),
    }
    for what, text in broken.items():
        if text == mesh or not shader_problems("rt_scene_mesh.comp", text, shift):
            bad.append("a broken copy was not caught: " + what)
    for n in CARD_READERS:
        unguarded = re.sub(r"pc\.uv \+ 2u < \(pc\.words & 0xffffu\)", "true", texts[n])
        if unguarded != texts[n] and not card_line_problems(n, unguarded, rules):   # (no guard at all: the check above says so)
            bad.append("a broken copy was not caught: %s's layer read without its guard" % n)
    raw = scene.replace("mp.words = record_words(p), mp.cap", "mp.words = p.fallback_record_words, mp.cap")
    if raw == scene or not scene_problems(raw):
        bad.append("a broken copy was not caught: a raw words in vk_rt_scene.cpp")
    for b in bad:
        print("FAIL: " + b)
    if bad:
        return 1
    print("PASS: the scene reads the mesh fallback's records in its layout (record_word in %s; record_words(p) in "
          "vk_rt_scene.cpp; counts held to the area; soa writer and reader agree)" % ", ".join(SHADERS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
