//! The pinned CRT imports (third_party/crt_shaders), the CRT filter mod's fragment ports (game/mods/crt/effects) and
//! their SPIR-V: every imported byte against its pinned SHA-256, the adapted filter math against the upstream sections,
//! the defaults, the output effect's fragment ABI (binding 0, the renderer's SourceSize and OutputSize, the mod's
//! style), the area box's formula and its exact reference cases, and that each .glsl.spv the build compiles
//! (gen/shaders, gen-shaders' Mods set) keeps its .glsl as its source. Source checks, not GPU execution.
use regex::Regex;
use sha2::{Digest, Sha256};
use std::cmp::Ordering;
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

const IMPORTS: &str = "third_party/crt_shaders";
const SHADERS: &str = "game/mods/crt/effects";
const COMPILED: &str = "gen/shaders/mods/crt/effects";
const COMMIT: &str = "2345ee91602a7404d3a1a6a5df6108d7305fdad4";
const PINNED: [(&str, &str); 4] = [
    ("crt/shaders/crt-lottes.slang", "e382eec413c2acf5d03cce65d447347553032acf2e550826d0142a9c51d559ef"),
    ("crt/shaders/hyllian/crt-hyllian-fast.slang", "4b8dc17d092440d6e1edd31aaea41165bc491e82e112ddb974f1db2d450be11e"),
    (
        "crt/shaders/zfast_crt/zfast_crt_finemask.slang",
        "0214419beed4c08d991288e90f8a73700fd7da567a454ad2ffe725b3b6eea366",
    ),
    ("crt/shaders/zfast_crt/zfast_crt_impl.inc", "e1006274577b85f18ed793856b46f92d5cd6f6207a98af398004644006907bf1"),
];
const NAMES: [&str; 5] = ["lottes", "hyllian", "zfast", "downsample", "lottes_linear"];

fn root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..")
}

fn read(rel: &str) -> String {
    std::fs::read_to_string(root().join(rel)).unwrap_or_else(|e| panic!("{rel}: {e}"))
}

fn re(p: &str) -> Regex {
    Regex::new(p).unwrap()
}

/// An exact fraction (Python's Fraction, for the area box's weights and the defaults).
#[derive(Clone, Copy, Debug)]
struct Q(i128, i128);

fn gcd(a: i128, b: i128) -> i128 {
    if b == 0 { a.abs() } else { gcd(b, a % b) }
}

impl Q {
    fn new(n: i128, d: i128) -> Q {
        let g = gcd(n, d).max(1) * d.signum();
        Q(n / g, d / g)
    }
    fn int(n: i128) -> Q {
        Q(n, 1)
    }
    /// A decimal's text ("0.031", "-1.5").
    fn parse(t: &str) -> Q {
        let (neg, t) = t.strip_prefix('-').map_or((false, t), |r| (true, r));
        let (i, f) = t.split_once('.').unwrap_or((t, ""));
        let d = 10i128.pow(f.len() as u32);
        let n = format!("{i}{f}").parse::<i128>().unwrap_or(0);
        Q::new(if neg { -n } else { n }, d)
    }
    fn floor(self) -> i128 {
        self.0.div_euclid(self.1)
    }
    fn ceil(self) -> i128 {
        -(-self.0).div_euclid(self.1)
    }
}
impl PartialEq for Q {
    fn eq(&self, o: &Q) -> bool {
        self.0 * o.1 == o.0 * self.1
    }
}
impl PartialOrd for Q {
    fn partial_cmp(&self, o: &Q) -> Option<Ordering> {
        (self.0 * o.1).partial_cmp(&(o.0 * self.1))
    }
}
impl std::ops::Add for Q {
    type Output = Q;
    fn add(self, o: Q) -> Q {
        Q::new(self.0 * o.1 + o.0 * self.1, self.1 * o.1)
    }
}
impl std::ops::Sub for Q {
    type Output = Q;
    fn sub(self, o: Q) -> Q {
        Q::new(self.0 * o.1 - o.0 * self.1, self.1 * o.1)
    }
}
impl std::ops::Mul for Q {
    type Output = Q;
    fn mul(self, o: Q) -> Q {
        Q::new(self.0 * o.0, self.1 * o.1)
    }
}
impl std::ops::Div for Q {
    type Output = Q;
    fn div(self, o: Q) -> Q {
        Q::new(self.0 * o.1, self.1 * o.0)
    }
}
fn qmin(a: Q, b: Q) -> Q {
    if b < a { b } else { a }
}
fn qmax(a: Q, b: Q) -> Q {
    if b > a { b } else { a }
}

fn tokens(text: &str) -> String {
    let t = re(r"(?s)/\*.*?\*/").replace_all(text, "");
    let t = re(r"//[^\n]*").replace_all(&t, "");
    re(r"\s+").replace_all(&t, "").into_owned()
}

fn same(expected: &str, actual: &str, label: &str) {
    assert_eq!(tokens(expected), tokens(actual), "{label}: differs from the pinned math/declared adapter changes");
}

fn idx(text: &str, s: &str) -> usize {
    text.find(s).unwrap_or_else(|| panic!("no {s:?}"))
}

fn body<'a>(text: &'a str, marker: &str) -> &'a str {
    let start = text[idx(text, marker)..].find('{').unwrap() + idx(text, marker) + 1;
    let (mut end, mut depth) = (start, 1);
    let b = text.as_bytes();
    while depth > 0 {
        depth += i32::from(b[end] == b'{') - i32::from(b[end] == b'}');
        end += 1;
    }
    &text[start..end - 1]
}

fn main_body(text: &str) -> &str {
    body(text, "void main()")
}

fn defaults(upstream: &str, adapter: &str, exceptions: &[&str]) {
    let original: BTreeMap<String, String> = re(r#"(?m)^#pragma parameter (\w+) "[^"]*" ([-0-9.]+)"#)
        .captures_iter(upstream)
        .map(|m| (m[1].to_owned(), m[2].to_owned()))
        .collect();
    let fixed: BTreeMap<String, String> = re(r"(?m)^const float (\w+) = ([-0-9.]+);")
        .captures_iter(adapter)
        .map(|m| (m[1].to_owned(), m[2].to_owned()))
        .collect();
    let expected: BTreeMap<&String, &String> =
        original.iter().filter(|(k, _)| !exceptions.contains(&k.as_str())).collect();
    assert_eq!(
        expected.keys().copied().collect::<BTreeSet<_>>(),
        fixed.keys().collect::<BTreeSet<_>>(),
        "fixed parameter names differ from the upstream defaults"
    );
    for (key, value) in expected {
        assert!(Q::parse(value) == Q::parse(&fixed[key]), "{key}: not the upstream default {value}");
    }
}

fn hex(d: impl AsRef<[u8]>) -> String {
    d.as_ref().iter().map(|b| format!("{b:02x}")).collect()
}

fn files_under(dir: &Path, base: &Path, out: &mut BTreeSet<String>) {
    for e in std::fs::read_dir(dir).unwrap().flatten() {
        if e.path().is_dir() {
            files_under(&e.path(), base, out);
        } else {
            out.insert(e.path().strip_prefix(base).unwrap().to_string_lossy().replace('\\', "/"));
        }
    }
}

/// The pinned originals, their packaging and provenance; the originals' text ("\r\n" as "\n") by path.
fn check_imports() -> BTreeMap<&'static str, String> {
    let manifest = read(&format!("{IMPORTS}/SHA256SUMS"));
    let expected: String = PINNED.iter().map(|(p, d)| format!("{d}  {p}\n")).collect();
    assert_eq!(manifest, expected, "SHA256SUMS does not name exactly the four pinned originals");
    let provenance = read(&format!("{IMPORTS}/PROVENANCE.md"));
    assert!(
        provenance.contains(COMMIT) && provenance.contains("libretro/slang-shaders"),
        "provenance lost its upstream commit"
    );
    // (that the tree is its provenance's under the third-party rule: tests/py/test_check_third_party.py's
    // test_the_repository_passes, scripts/check_third_party.py over every part)
    for text in [
        "Timothy Lottes",
        "PUBLIC DOMAIN",
        "Hyllian",
        "cgwg",
        "DariusG",
        "hunterk",
        "MIT",
        "Greg Hogan",
        "SoltanGris42",
        "GPL-2.0-or-later",
        "Inigo Quilez",
        ".gitattributes",
    ] {
        assert!(provenance.contains(text), "provenance missing {text}");
    }
    let base = root().join(IMPORTS);
    let mut present = BTreeSet::new();
    files_under(&base, &base, &mut present);
    let mut want: BTreeSet<String> = PINNED.iter().map(|(p, _)| (*p).to_owned()).collect();
    want.extend(["PROVENANCE.md", "SHA256SUMS", ".gitattributes"].map(str::to_owned));
    assert_eq!(present, want, "unexpected import or missing packaging file");
    let attributes = read(&format!("{IMPORTS}/.gitattributes"));
    assert!(
        attributes.contains("*.slang -text") && attributes.contains("*.inc -text"),
        "Git must preserve original bytes"
    );
    PINNED
        .iter()
        .map(|(path, digest)| {
            let data = std::fs::read(base.join(path)).unwrap();
            assert_eq!(hex(Sha256::digest(&data)), *digest, "{path}: changed upstream bytes (including line endings)");
            assert!(provenance.contains(path) && provenance.contains(digest), "{path}: missing provenance hash/path");
            (*path, String::from_utf8(data).unwrap().replace("\r\n", "\n"))
        })
        .collect()
}

fn check_abi(adapter: &str, name: &str) {
    let code = tokens(adapter);
    assert!(code.starts_with("#version450"), "{name}: not GLSL 450");
    assert!(
        !code.contains("local_size") && !code.contains("imageStore") && !code.contains("image2D"),
        "{name}: not a fragment pass"
    );
    let raster_pass = matches!(name, "downsample" | "lottes_linear");
    let (sampler, out) = if raster_pass { ("src", "color") } else { ("Source", "FragColor") };
    assert!(
        code.contains(&format!("layout(set=0,binding=0)uniformsampler2D{sampler};")),
        "{name}: missing the template's binding 0"
    );
    assert!(code.contains(&format!("layout(location=0)outvec4{out};")), "{name}: the output is one vec4 at location 0");
    assert_eq!(re(r"layout\(set=").find_iter(&code).count(), 1, "{name}: unexpected descriptor");
    assert!(!re(r"\btexture\s*\(").is_match(adapter), "{name}: samples must use explicit LOD 0");
    if name == "lottes_linear" {
        assert!(code.contains("texelFetch(src,ivec2(gl_FragCoord.xy),0).rgb"), "decode the stored raster texel");
    } else if name == "downsample" {
        assert!(
            code.contains("layout(push_constant)uniformP{vec4OutputSize;}pc;"),
            "downsample: OutputSize, the renderer's, alone"
        );
        assert!(
            code.contains("constivec2pixel=ivec2(gl_FragCoord.xy);"),
            "downsample: missing output-pixel coordinates"
        );
    } else {
        assert!(
            code.contains("layout(push_constant)uniformP{vec4SourceSize;vec4OutputSize;floatstyle;}pc;"),
            "{name}: expected exactly the SourceSize/OutputSize (the renderer's) and style (the mod's) params"
        );
        assert!(code.contains("vec2vTexCoord=gl_FragCoord.xy*pc.OutputSize.zw;"), "{name}: missing pixel-centre UVs");
    }
}

fn check_lottes(upstream: &str, adapter: &str) {
    let notice = &upstream[idx(upstream, "// PUBLIC DOMAIN")..idx(upstream, "#pragma stage fragment")];
    assert!(adapter.contains(notice), "Lottes dedication/attribution changed");
    defaults(upstream, adapter, &["warpX", "warpY", "shadowMask", "brightBoost"]);
    for m in [
        "#define warpX (pc.style == 1.0 ? 0.0 : 0.031)",
        "#define warpY (pc.style == 1.0 ? 0.0 : 0.041)",
        "#define shadowMask (pc.style == 1.0 ? 2.0 : 1.0)",
    ] {
        assert!(adapter.contains(m), "Lottes style 1 must be flat grille and style 2 the original curved TV mask");
    }
    assert!(adapter.contains("#define DO_BLOOM 1"), "Lottes bloom disabled");
    assert!(
        !adapter.contains("SIMPLE_LINEAR_GAMMA") && !adapter.contains("ToLinear"),
        "Lottes must sample the already-decoded linear raster"
    );
    let fragment = &upstream[idx(upstream, "#pragma stage fragment")..];
    // (from ToSrgb1: the old transfer toggle's #endif goes, and its SIMPLE_LINEAR_GAMMA branch keeps its #else side)
    let expected = fragment[idx(fragment, "float ToSrgb1")..idx(fragment, "void main()")].replacen("#endif", "", 1);
    let expected = re(r"(?s)#ifdef SIMPLE_LINEAR_GAMMA.*?#else\s*(.*?)#endif").replace_all(&expected, "$1");
    let expected = expected
        .replace("params.", "")
        .replace("global.", "pc.")
        .replace("texture(Source,pos.xy)", "textureLod(Source,pos.xy,0.0)")
        .replace("ToLinear(brightBoost * textureLod(Source,pos.xy,0.0).rgb)", "textureLod(Source,pos.xy,0.0).rgb");
    same(
        &expected,
        &adapter[idx(adapter, "float ToSrgb1")..idx(adapter, "void main()")],
        "Lottes transfer/filter/beam/bloom/warp/mask functions",
    );
    let expected = main_body(fragment).replace("params.", "").replace("global.", "pc.");
    let expected = re(r"(?s)#ifdef GL_ES.*?#endif").replace_all(&expected, "");
    let actual = main_body(adapter);
    same(&expected, &actual[idx(actual, "vec2 pos = Warp")..], "Lottes composition");
}

fn check_hyllian(upstream: &str, adapter: &str) {
    let notice = &upstream[idx(upstream, "/*")..idx(upstream, "*/") + 2];
    assert!(adapter.contains(notice), "Hyllian full MIT notice/credits changed");
    defaults(upstream, adapter, &[]);
    for m in [
        "#define SourceSize pc.SourceSize",
        "#define TextureSize SourceSize.xy",
        "#define COMPAT_TEXTURE(tex, coord) textureLod(tex, coord, 0.0)",
    ] {
        assert!(adapter.contains(m), "Hyllian source sampling contract changed");
    }
    for name in ["GAMMA_IN", "GAMMA_OUT"] {
        let original = re(&format!(r"(?m)^#define {name}[^\n]*")).find(upstream).unwrap().as_str().to_owned();
        assert!(adapter.contains(&original), "Hyllian {name} changed");
    }
    for e in [
        "vec2 tex_size = vec2(TextureSize.x, TextureSize.y);",
        "vec2 ps = 1.0/tex_size;",
        "vTexCoord.xy += ps * vec2(-0.49999, 0.0);",
    ] {
        assert!(tokens(main_body(adapter)).contains(&tokens(e)), "Hyllian lost its vertex ps/coordinate offset");
    }
    assert!(upstream.contains("TexCoord.xy + ps * vec2(-0.49999, 0.0)"), "pinned Hyllian vertex formula changed");
    let expected = main_body(&upstream[idx(upstream, "#pragma stage fragment")..])
        .replace("vec2 dy = vec2(0.0, ps.y);", "")
        .replace("color = GAMMA_IN(color);", "color = max(color, vec3(0.0)); color = GAMMA_IN(color);")
        .replace("global.OutputSize", "pc.OutputSize");
    let actual = main_body(adapter);
    same(&expected, &actual[idx(actual, "vec2 dx =")..], "Hyllian cubic/gamma/scanline/dotmask math");
}

fn check_zfast(wrapper: &str, upstream: &str, adapter: &str) {
    let notice = &upstream[..idx(upstream, "*/") + 2];
    assert!(adapter.contains(notice), "zfast full GPL notice/credits changed");
    defaults(upstream, adapter, &[]);
    assert!(
        wrapper.contains("#include \"zfast_crt_impl.inc\""),
        "zfast wrapper no longer includes the pinned implementation"
    );
    for source in [wrapper, adapter] {
        assert!(re(r"(?m)^#define FINEMASK$").is_match(source), "zfast must select FINEMASK");
    }
    for e in ["float maskFade = 0.3333*MASK_FADE;", "vec2 invDims = 1.0/pc.SourceSize.xy;"] {
        assert!(tokens(main_body(adapter)).contains(&tokens(e)), "zfast lost its vertex maskFade/invDims");
    }
    assert!(
        upstream.contains("maskFade = 0.3333*MASK_FADE;") && upstream.contains("invDims = 1.0/params.SourceSize.xy;"),
        "pinned zfast vertex formulas changed"
    );
    let expected = main_body(&upstream[idx(upstream, "#pragma stage fragment")..]).to_owned();
    let expected = re(r"(?s)#if defined\(BLACK_OUT_BORDER\).*?#endif").replace_all(&expected, "");
    let expected = expected
        .replace("params.", "pc.")
        .replace("texture(Source, p)", "textureLod(Source, p, 0.0)")
        .replace("FragColor.rgb =", "vec3 outColor =")
        + "\nFragColor = vec4(outColor, 1.0);";
    let actual = main_body(adapter);
    same(&expected, &actual[idx(actual, "vec2 p =")..], "zfast scaling/finemask/scanline/fade math and opaque alpha");
}

/// The whole box body, pinned so the reference below describes the shader's footprint, loop bounds, texelFetch
/// weights and normalization (the effect template's counted loops, at most 32 texels each way).
const BOX_BODY: &str = "
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const ivec2 targetSize = ivec2(pc.OutputSize.xy);
    const ivec2 sourceSize = textureSize(src, 0);
    const vec2 scale = vec2(sourceSize) / vec2(targetSize);
    const vec2 firstEdge = vec2(pixel) * scale;
    const vec2 lastEdge = min(vec2(pixel + ivec2(1)) * scale, vec2(sourceSize));
    const ivec2 first = ivec2(floor(firstEdge));
    const ivec2 end = min(ivec2(ceil(lastEdge)), sourceSize);
    vec3 sum = vec3(0.0);
    for (int dy = 0; dy < 32; ++dy) {
        const int y = first.y + dy;
        if (y >= end.y) break;
        const float wy = max(0.0, min(lastEdge.y, float(y + 1)) - max(firstEdge.y, float(y)));
        for (int dx = 0; dx < 32; ++dx) {
            const int x = first.x + dx;
            if (x >= end.x) break;
            const float wx = max(0.0, min(lastEdge.x, float(x + 1)) - max(firstEdge.x, float(x)));
            sum += texelFetch(src, ivec2(x, y), 0).rgb * (wx * wy);
        }
    }
    const vec2 extent = lastEdge - firstEdge;
    color = vec4(sum / (extent.x * extent.y), 1.0);
";

fn axis_weights(source: i128, target: i128, pixel: i128) -> Vec<(i128, Q)> {
    let first_edge = Q::new(pixel * source, target);
    let last_edge = Q::new((pixel + 1) * source, target);
    let (first, end) = (first_edge.floor(), last_edge.ceil().min(source));
    (first..end)
        .map(|i| {
            (
                i,
                qmax(Q::int(0), qmin(last_edge, Q::int(i + 1)) - qmax(first_edge, Q::int(i)))
                    / (last_edge - first_edge),
            )
        })
        .collect()
}

fn box_reference(source: &[Vec<i128>], width: i128, height: i128) -> Vec<Vec<Q>> {
    (0..height)
        .map(|y| {
            (0..width)
                .map(|x| {
                    let mut sum = Q::int(0);
                    for (sy, wy) in axis_weights(source.len() as i128, height, y) {
                        for (sx, wx) in axis_weights(source[0].len() as i128, width, x) {
                            sum = sum + Q::int(source[sy as usize][sx as usize]) * wx * wy;
                        }
                    }
                    sum
                })
                .collect()
        })
        .collect()
}

fn rows(r: Vec<Vec<(i128, i128)>>) -> Vec<Vec<Q>> {
    r.iter().map(|row| row.iter().map(|&(n, d)| Q::new(n, d)).collect()).collect()
}

fn check_box(adapter: &str) {
    same(BOX_BODY, main_body(adapter), "area box footprint/weights/normalization");
    assert!(!re(r"\btextureLod\s*\(").is_match(adapter), "box filter must use source texels, not bilinear guesses");
    for source in 1..10 {
        for target in 1..13 {
            for pixel in 0..target {
                let w = axis_weights(source, target, pixel);
                assert!(
                    w.iter().all(|(i, q)| (0..source).contains(i) && *q > Q::int(0)),
                    "box taps outside the source"
                );
                assert!(
                    w.iter().fold(Q::int(0), |s, (_, q)| s + *q) == Q::int(1),
                    "box weights do not preserve constant colour"
                );
            }
        }
    }
    assert!(box_reference(&[vec![0, 1, 0]], 2, 1) == rows(vec![vec![(1, 3), (1, 3)]]), "noninteger reduction");
    assert!(
        box_reference(&[vec![0, 1]], 3, 2) == rows(vec![vec![(0, 1), (1, 2), (1, 1)], vec![(0, 1), (1, 2), (1, 1)]]),
        "source smaller than virtual raster"
    );
    assert!(
        box_reference(&[vec![0, 0, 0], vec![0, 1, 0], vec![0, 0, 0]], 2, 2)
            == rows(vec![vec![(1, 9), (1, 9)], vec![(1, 9), (1, 9)]]),
        "two-dimensional overlap weights"
    );
    assert!(
        box_reference(&[vec![0, 1, 0], vec![1, 0, 1]], 1, 3) == rows(vec![vec![(1, 3)], vec![(1, 2)], vec![(2, 3)]]),
        "one shrinking axis and one growing axis"
    );
    assert!(box_reference(&[vec![1]], 5, 7) == vec![vec![Q::int(1); 5]; 7], "single-texel source");
}

/// The GLSL a SPIR-V module keeps (glslang's -g: OpSource's string, then OpSourceContinued's), or None.
fn spirv_source(data: &[u8]) -> Option<String> {
    let words: Vec<u32> = data.as_chunks::<4>().0.iter().map(|c| u32::from_le_bytes(*c)).collect();
    assert!(words.len() > 5 && words[0] == 0x0723_0203, "not SPIR-V");
    let text = |ws: &[u32]| {
        let raw: Vec<u8> = ws.iter().flat_map(|w| w.to_le_bytes()).collect();
        let end = raw.iter().position(|&b| b == 0).unwrap_or(raw.len());
        String::from_utf8(raw[..end].to_vec()).unwrap()
    };
    let (mut out, mut at): (Option<String>, usize) = (None, 5);
    while at < words.len() {
        let (n, op) = ((words[at] >> 16) as usize, words[at] & 0xFFFF);
        assert!(n > 0, "damaged SPIR-V");
        let end = (at + n).min(words.len());
        if op == 3 && n > 4 {
            out = Some(text(&words[at + 4..end]));
        } else if op == 2
            && let Some(o) = out.as_mut()
        {
            o.push_str(&text(&words[at + 1..end]));
        }
        at += n;
    }
    // (glslang's own lines before the source, up to "#line 1", as api::spirv::source drops them)
    out.map(|o| match o.find("#line 1\n") {
        Some(i) => o[i + 8..].to_owned(),
        None => o,
    })
}

fn check_spirv() {
    // (nothing compiled is checked in: gen-shaders compiles each into gen/shaders at every build, and the build
    // installs it beside the .glsl)
    for name in NAMES {
        assert!(
            !root().join(SHADERS).join(format!("{name}.glsl.spv")).exists(),
            "{name}.glsl.spv is checked in: the build compiles it"
        );
        let spv = root().join(COMPILED).join(format!("{name}.glsl.spv"));
        assert!(
            spv.is_file(),
            "gen/shaders has no {name}.glsl.spv: mise run shaders (cargo run -q --locked -p gen-shaders -- all --pinned)"
        );
        let kept = spirv_source(&std::fs::read(&spv).unwrap());
        let glsl = read(&format!("{SHADERS}/{name}.glsl")).replace("\r\n", "\n");
        assert!(
            kept.is_some_and(|k| k.replace("\r\n", "\n") == glsl),
            "gen/shaders' {name}.glsl.spv: not compiled from {name}.glsl as it is; mise run shaders"
        );
    }
    // (the TypeScript mod names each shader in its effect's passes; the game reads the .glsl.spv beside it)
    let passes = read("game/mods/crt/src/crt.ts");
    for name in NAMES {
        assert!(
            passes.contains(&format!("\"effects/{name}.glsl\"")),
            "the CRT mod's effect does not use effects/{name}.glsl"
        );
    }
    assert!(!root().join("gpu/vk/shaders/crt_lottes.comp").exists(), "the renderer's own CRT shaders are back");
}

fn ports() -> BTreeMap<&'static str, String> {
    NAMES.iter().map(|n| (*n, read(&format!("{SHADERS}/{n}.glsl")))).collect()
}

#[test]
fn the_imports_and_the_ports_keep_the_upstream_math() {
    let source = check_imports();
    let ports = ports();
    for (name, adapter) in &ports {
        check_abi(adapter, name);
    }
    check_lottes(&source["crt/shaders/crt-lottes.slang"], &ports["lottes"]);
    check_hyllian(&source["crt/shaders/hyllian/crt-hyllian-fast.slang"], &ports["hyllian"]);
    check_zfast(
        &source["crt/shaders/zfast_crt/zfast_crt_finemask.slang"],
        &source["crt/shaders/zfast_crt/zfast_crt_impl.inc"],
        &ports["zfast"],
    );
    check_box(&ports["downsample"]);
}

#[test]
fn the_compiled_effects_keep_their_glsl() {
    check_spirv();
}
