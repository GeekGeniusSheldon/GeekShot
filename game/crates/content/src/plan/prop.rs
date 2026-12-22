//! `content.prop`: a static mesh of the mod's as a plain object of the world, with no game actor named by the mod and
//! no behaviour of one. It is declared as an actor made from one fixed recipe:
//!
//! - **The pack** is the Lon Lon Ranch hurdle's, `Obj_LonLon_Obstacle_A_01`: simple-actor logic (no behaviour tree, no
//!   attention, no sound), the `ActorOnly` pre-actor setting (spawned as a live actor near and far), the default LOD,
//!   and the game's fixed-object physics (`Ptm_FldObjStatic`): a `Physical` box and a `NavMeshCut` box, each a
//!   ShapeParam the controller set names.
//! - **The model** is the hurdle's, with its wood box shape drawing the mod's mesh in that shape's plain opaque
//!   material, its four textures the mod's images (or flat ones), and its other shapes (a cloth flag) empty.
//! - **The collision** (`"box"`, the default) is both boxes fitted to the mesh's bounds when the pack is made, with the
//!   physics material the prop names. The hurdle's navigation paint (`UnderHorseJumpableObj`, a horse jumps it) is
//!   `Undefined`. `"none"` takes the physics and the navigation away.

use super::declare::{file_ok, kit_ok, only};
use super::outputs::json_str;
use super::raw::Src;
use super::{Content, Kind, NAME, str_field};
use crate::json::Json;

/// The actor a prop's pack is a copy of.
pub const BASE: &str = "Obj_LonLon_Obstacle_A_01";
/// The base model's shape that draws a prop's mesh.
pub const SHAPE: &str = "polySurface132_1__CmnTex_Wood_LonLon_WoodenBox_A_01";
/// The shape's textures' common name (`<TEXTURES>_Alb` ...).
const TEXTURES: &str = "CmnTex_Wood_LonLon_WoodenBox_A_01";

/// A prop's textures: its key, the base material's texture suffix, and the flat image (RGBA) one left out gets.
const SLOTS: [(&str, &str, [u8; 4]); 4] = [
    ("basecolor", "Alb", [128, 128, 128, 255]),
    ("normal", "Nrm", [128, 128, 255, 255]),
    ("roughness", "Rgh", [153, 153, 153, 255]),
    ("metallic", "Mtl", [0, 0, 0, 255]),
];

/// The physics materials a prop may name, the game's `Material_<name>` presets of plain surfaces (what steps, hits and
/// sounds take of it). Hazards (`Spike`, `Lava`, `Poison_Bog`) and the game's special ones (`AirWall`, `DropItem`) are
/// not offered.
pub const MATERIALS: [&str; 15] = [
    "Wood",
    "Wood_Thin",
    "Wood_Thick",
    "Stone",
    "Stone_Heavy",
    "Metal",
    "Metal_Light",
    "Metal_Heavy",
    "Glass",
    "Cloth",
    "Grass",
    "Soil",
    "Sand",
    "Ice",
    "Bone",
];

/// The smallest half size of a fitted box, in metres: a flat mesh (a sign, a rug) still gets a box a body stands on.
const THINNEST: f32 = 0.02;

/// A prop's checks (its id is checked already): its game name, and the actor declaration it is made as.
pub(super) fn check(c: &Content, src: Src<'_>, id: &str) -> Result<(String, String), String> {
    let d = src.json;
    only(d, &["id", "mesh", "textures", "collision", "material", "scripts"], "a prop")?;
    let Some(mesh) = str_field(d, "mesh").filter(|m| file_ok(m) && m.ends_with(".lsmesh")) else {
        return Err(
            "a prop's \"mesh\" is a .lsmesh file in the mod's folder (docs/modding/assets.md#static-meshes)".into()
        );
    };
    let textures = d.get("textures").and_then(Json::as_object);
    let Some(textures) = textures.filter(|t| t.iter().any(|(k, _)| k == "basecolor")) else {
        return Err("a prop's \"textures\" is { basecolor, normal?, roughness?, metallic? }: .png files".into());
    };
    for (k, v) in textures {
        if !SLOTS.iter().any(|(s, ..)| s == k) {
            return Err(format!("a prop's textures: \"{}\" is none of basecolor, normal, roughness, metallic", cut(k)));
        }
        if v.as_object().is_some() {
            only(v, &["file", "format"], "a prop's texture")?;
        }
        let file = v.as_str().or_else(|| if v.as_object().is_some() { str_field(v, "file") } else { None });
        if !file.is_some_and(|f| file_ok(f) && f.ends_with(".png")) {
            return Err(format!("a prop's {k} texture is a .png file in the mod's folder, or {{ file, format }}"));
        }
        let format = if v.as_object().is_some() { v.get("format") } else { None };
        if format.is_some_and(|f| !matches!(f.as_str(), Some("auto" | "bc7" | "rgba8"))) {
            return Err(format!("a prop's {k} texture: \"format\" is \"auto\", \"bc7\" or \"rgba8\""));
        }
    }
    let collision = match d.get("collision") {
        None => "box",
        Some(v) => match v.as_str() {
            Some(s @ ("box" | "none")) => s,
            _ => return Err("a prop's \"collision\" is \"box\" (the default) or \"none\"".into()),
        },
    };
    let material = match d.get("material") {
        None => "Wood",
        Some(v) => match v.as_str().filter(|m| MATERIALS.contains(m)) {
            Some(m) => m,
            None => return Err(format!("a prop's \"material\" is one of {}", MATERIALS.join(", "))),
        },
    };
    if collision == "none" && d.get("material").is_some() {
        return Err("a prop's \"material\" is its collision's: not with \"collision\": \"none\"".into());
    }
    kit_ok(d, "a prop")?;
    let cat = &BASE[..BASE.find('_').unwrap_or(0)];
    if cat.len() + 1 + 9 + 1 + id.len() >= NAME {
        return Err(format!("a prop's name would be over 63 bytes: a shorter id (it starts \"{cat}_\")"));
    }
    let project = format!("{}_{id}", c.word());
    if c.decls.iter().any(|e| e.kind == Kind::Model && (e.name == project || e.id == id)) {
        return Err(format!("a prop's model would be {project}, a model of this mod's: another id"));
    }
    let name = format!("{cat}_{}_{id}", c.word());

    // the actor it is made as: the recipe, and the mod's values as it wrote them
    let mut a = format!(
        "{{\"id\": {}, \"from\": \"{BASE}\", \"mesh\": {{\"file\": {}, \"shape\": \"{SHAPE}\"}}, \"skin\": {{",
        json_str(id.as_bytes()),
        json_str(mesh.as_bytes())
    );
    for (i, (key, suffix, flat)) in SLOTS.iter().enumerate() {
        a.push_str(if i > 0 { ", " } else { "" });
        a.push_str(&format!("\"{TEXTURES}_{suffix}\": "));
        match textures.iter().find(|(k, _)| k == key) {
            Some((_, v)) => a.push_str(src.raw(v)),
            None => a.push_str(&format!("{{\"file\": \"{}\", \"format\": \"rgba8\"}}", flat_file(*flat))),
        }
    }
    a.push('}');
    if collision == "box" {
        a.push_str(", \"components\": {\"NavMeshObject\": {\"NavMeshObjects/0/PaintedMaterial\": \"Undefined\"}}");
        a.push_str(&format!(", \"{BOX}\": \"{material}\""));
    } else {
        a.push_str(", \"remove\": [\"PhysicsRef\", \"NavMeshObjectRef\"]");
    }
    if let Some(s) = d.get("scripts") {
        a.push_str(", \"scripts\": ");
        a.push_str(src.raw(s));
    }
    a.push('}');
    Ok((name, a))
}

/// The made actor's key naming its box's physics material: the pack spec fits the box to the mesh
/// ([`box_patch`]).
pub(super) const BOX: &str = "$propBox";

/// A flat texture's file as the made actor names it (`flat:<8 hex digits>`, RGBA): [`flat_png`] makes it.
fn flat_file(rgba: [u8; 4]) -> String {
    format!("flat:{:02x}{:02x}{:02x}{:02x}", rgba[0], rgba[1], rgba[2], rgba[3])
}

/// The 4x4 PNG of a flat texture's file (`flat:rrggbbaa`), `None` for another file.
#[must_use]
pub fn flat_png(file: &str) -> Option<Vec<u8>> {
    let hex = file.strip_prefix("flat:").filter(|h| h.len() == 8)?;
    let mut rgba = [0u8; 4];
    for (i, c) in rgba.iter_mut().enumerate() {
        *c = u8::from_str_radix(hex.get(2 * i..2 * i + 2)?, 16).ok()?;
    }
    crate::assets::png::encode_rgba(4, 4, &rgba.repeat(16))
}

/// The pack spec's file of a prop's physics patch: `box:<material>:<the staged mesh>`.
pub(super) fn box_line(material: &str, mesh: &str) -> String {
    format!("component PhysicsRef box:{material}:{mesh}\n")
}

/// A prop's physics patch (the Physics component's, through its controller set to its two shapes), made when its
/// pack is made from the pack spec's `box:<material>:<file>`: both boxes fitted to the mesh's bounds, the `Physical`
/// one of the material. `None` when the material is no prop's or the mesh no LSMESH1 file.
#[must_use]
pub fn box_patch(material: &str, mesh: &[u8]) -> Option<Vec<u8>> {
    if !MATERIALS.contains(&material) {
        return None;
    }
    let (center, half) = crate::assets::bfres::mesh_bounds(mesh).ok()?;
    let half = half.map(|h| h.max(THINNEST));
    let lo: [f32; 3] = std::array::from_fn(|i| center[i] - half[i]);
    let hi: [f32; 3] = std::array::from_fn(|i| center[i] + half[i]);
    let sq = half.map(|h| h * h);
    // (a solid box's inertia per unit of mass, and its volume, as the game's AutoCalc holds them)
    let tensor = [(sq[1] + sq[2]) / 3.0, (sq[0] + sq[2]) / 3.0, (sq[0] + sq[1]) / 3.0];
    let volume = 8.0 * half[0] * half[1] * half[2];
    let mut ops: Vec<String> = Vec::new();
    // (the hurdle's controller set: shape 0 its NavMeshCut, shape 1 its Physical)
    for (shape, presets) in
        [(0, format!("[\"Material_{material}\", \"IgnoredByNavMesh\"]")), (1, format!("[\"Material_{material}\"]"))]
    {
        let at = format!("ControllerSetPath/ShapeNamePathAry/{shape}/FilePath");
        let mut set = |path: &str, value: String| {
            ops.push(format!("{{\"op\": \"set\", \"path\": \"{at}/{path}\", \"value\": {value}}}"));
        };
        // (each axis set on its own, as a float with its point: the file's own floats stay floats)
        let mut xyz = |path: &str, v: [f32; 3]| {
            for (axis, x) in ["X", "Y", "Z"].iter().zip(v) {
                set(&format!("{path}/{axis}"), format!("{x:?}"));
            }
        };
        xyz("Box/0/Center", center);
        xyz("Box/0/HalfExtents", half);
        xyz("AutoCalc/Center", center);
        xyz("AutoCalc/Min", lo);
        xyz("AutoCalc/Max", hi);
        xyz("AutoCalc/Tensor", tensor);
        set("AutoCalc/Volume", format!("{volume:?}"));
        set("Box/0/MaterialPresets", presets);
    }
    Some(format!("{{\"target\": \"component\", \"ops\": [\n  {}\n]}}\n", ops.join(",\n  ")).into_bytes())
}

fn cut(s: &str) -> &str {
    super::cut(s, 40)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn lsmesh(points: &[[f32; 3]]) -> Vec<u8> {
        let mut b = b"LSMESH1\0".to_vec();
        b.extend_from_slice(&(points.len() as u32).to_le_bytes());
        b.extend_from_slice(&3u32.to_le_bytes());
        for p in points {
            for v in p.iter().chain([0.0, 1.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0].iter()) {
                b.extend_from_slice(&v.to_le_bytes());
            }
        }
        for i in 0..3u32 {
            b.extend_from_slice(&i.to_le_bytes());
        }
        b
    }

    #[test]
    fn a_box_fits_the_mesh() {
        let mesh = lsmesh(&[[-1.0, 0.0, -0.5], [1.0, 0.8, 0.5], [0.0, 0.4, 0.0]]);
        let p = String::from_utf8(box_patch("Stone", &mesh).unwrap()).unwrap();
        let j = crate::json::parse(p.as_bytes()).unwrap();
        let ops = j.get("ops").and_then(Json::as_array).unwrap();
        assert_eq!(ops.len(), 40);
        let find = |path: &str| ops.iter().find(|o| str_field(o, "path") == Some(path)).and_then(|o| o.get("value"));
        let half =
            |axis: &str| find(&format!("ControllerSetPath/ShapeNamePathAry/1/FilePath/Box/0/HalfExtents/{axis}"));
        assert_eq!(half("X").and_then(Json::as_f64), Some(1.0));
        assert_eq!(half("Y").and_then(Json::as_f64), Some(0.4));
        let presets = find("ControllerSetPath/ShapeNamePathAry/0/FilePath/Box/0/MaterialPresets").unwrap();
        assert_eq!(presets.as_array().map(<[Json]>::len), Some(2));
        let volume = find("ControllerSetPath/ShapeNamePathAry/1/FilePath/AutoCalc/Volume").unwrap();
        assert!((volume.as_f64().unwrap() - 1.6).abs() < 1e-5);
        assert!(box_patch("Lava", &mesh).is_none());
        assert!(box_patch("Wood", b"not a mesh").is_none());
    }

    #[test]
    fn a_flat_mesh_gets_a_thin_box() {
        let mesh = lsmesh(&[[-1.0, 0.0, -1.0], [1.0, 0.0, 1.0], [0.0, 0.0, 1.0]]);
        let p = String::from_utf8(box_patch("Cloth", &mesh).unwrap()).unwrap();
        assert!(p.contains("HalfExtents/X\", \"value\": 1.0}"), "{p}");
        assert!(p.contains("HalfExtents/Y\", \"value\": 0.02}"), "{p}");
    }

    fn outputs(c: &Content) -> Vec<(String, super::super::OutputFile)> {
        let g = super::super::Game {
            mals: &[],
            actor_info: None,
            game_actor_info: None,
            pouch_actor_info: None,
            game_data_list: None,
            pouch_table: None,
            files: None,
            sound_links: None,
            sound_lists: None,
        };
        c.outputs(&g).unwrap().into_iter().map(|o| (o.path, o.file)).collect()
    }

    fn text(outs: &[(String, super::super::OutputFile)], path: &str) -> String {
        match outs.iter().find(|(p, _)| p == path).map(|(_, f)| f) {
            Some(super::super::OutputFile::Bytes(b)) => String::from_utf8(b.clone()).unwrap(),
            other => panic!("{path}: {other:?}"),
        }
    }

    #[test]
    fn a_prop_is_an_actor_made_from_the_recipe() {
        let mut c = Content::new("local/seven-rupee", "USen");
        let def = br#"{"id": "Table", "mesh": "models/table.lsmesh", "textures": {"basecolor": "t/albedo.png",
            "roughness": {"file": "t/rough.png", "format": "bc7"}}, "material": "Stone"}"#;
        let name = c.declare("prop", def).unwrap();
        assert_eq!(name, "Obj_M37444242_Table");
        c.declare(
            "prop",
            br#"{"id": "Rug", "mesh": "models/rug.lsmesh", "textures": {"basecolor": "rug.png"},
            "collision": "none"}"#,
        )
        .unwrap();
        // (props share the actors' ids, and are actors to everything after)
        let e = c.declare("actor", br#"{"id": "Table", "from": "Obj_A"}"#).unwrap_err();
        assert_eq!(e.to_string(), "the id \"Table\" is this mod's actor already");
        assert_eq!(c.entry(0).unwrap().kind, Kind::Actor);
        let outs = outputs(&c);
        let spec = text(&outs, "packs/Obj_M37444242_Table.txt");
        assert!(spec.starts_with("longshot content pack 1\nname Obj_M37444242_Table\nfrom Obj_LonLon_Obstacle_A_01\n"));
        assert!(spec.contains("component PhysicsRef box:Stone:meshes/Obj_M37444242_Table.lsmesh\n"), "{spec}");
        assert!(spec.contains(&format!("mesh {SHAPE} meshes/Obj_M37444242_Table.lsmesh\n")), "{spec}");
        assert!(spec.contains(&format!("skin {TEXTURES}_Alb auto skins/Obj_M37444242_Table/0.png\n")), "{spec}");
        assert!(spec.contains(&format!("skin {TEXTURES}_Rgh bc7 skins/Obj_M37444242_Table/2.png\n")), "{spec}");
        assert!(spec.contains(&format!("skin {TEXTURES}_Nrm rgba8 skins/Obj_M37444242_Table/1.png\n")), "{spec}");
        let nav = text(&outs, "packs/Obj_M37444242_Table/NavMeshObject.json");
        assert!(!nav.contains("UnderHorseJumpable") && nav.contains("\"Undefined\""), "{nav}");
        // (a texture it left out a flat image made here; one it gave copied from its folder)
        assert!(matches!(outs.iter().find(|(p, _)| p == "skins/Obj_M37444242_Table/1.png"),
            Some((_, super::super::OutputFile::Bytes(b))) if b.starts_with(b"\x89PNG")));
        assert!(matches!(outs.iter().find(|(p, _)| p == "skins/Obj_M37444242_Table/0.png"),
            Some((_, super::super::OutputFile::Copy { from })) if from == "t/albedo.png"));
        let rug = text(&outs, "packs/Obj_M37444242_Rug.txt");
        assert!(rug.contains("remove PhysicsRef\nremove NavMeshObjectRef\n") && !rug.contains("box:"), "{rug}");
        // (the plan keeps the props as given, and reads back the same)
        let plan = c.plan();
        assert!(
            plan.contains("{\"kind\": \"prop\", \"def\": {\"id\": \"Table\", \"mesh\": \"models/table.lsmesh\""),
            "{plan}"
        );
        let back = Content::from_plan("local/seven-rupee", "USen", plan.as_bytes()).unwrap();
        assert_eq!(back.plan(), plan);
        assert_eq!(outputs(&back), outs);
    }

    #[test]
    fn a_prop_refuses_what_is_no_props() {
        let mut c = Content::new("a/b", "");
        let mut no = |def: &str| c.declare("prop", def.as_bytes()).unwrap_err().to_string();
        assert!(
            no(r#"{"id": "P", "mesh": "m.lsmesh", "textures": {"basecolor": "a.png"}, "from": "Obj_A"}"#)
                .contains("\"from\"")
        );
        assert!(no(r#"{"id": "P", "mesh": "m.glb", "textures": {"basecolor": "a.png"}}"#).contains(".lsmesh"));
        assert!(no(r#"{"id": "P", "mesh": "m.lsmesh", "textures": {"normal": "a.png"}}"#).contains("basecolor"));
        assert!(
            no(r#"{"id": "P", "mesh": "m.lsmesh", "textures": {"basecolor": "a.png", "emissive": "e.png"}}"#)
                .contains("emissive")
        );
        assert!(no(r#"{"id": "P", "mesh": "m.lsmesh", "textures": {"basecolor": "a.jpg"}}"#).contains(".png"));
        assert!(
            no(r#"{"id": "P", "mesh": "m.lsmesh", "textures": {"basecolor": "a.png"}, "material": "Lava"}"#)
                .contains("Wood, Wood_Thin")
        );
        assert!(
            no(r#"{"id": "P", "mesh": "m.lsmesh", "textures": {"basecolor": "a.png"}, "collision": "mesh"}"#)
                .contains("\"none\"")
        );
        assert!(
            no(r#"{"id": "P", "mesh": "m.lsmesh", "textures": {"basecolor": "a.png"}, "collision": "none",
            "material": "Wood"}"#)
            .contains("collision")
        );
        assert!(
            no(r#"{"id": "P", "mesh": "m.lsmesh", "textures": {"basecolor": "a.png"}, "scripts": ["bad"]}"#)
                .contains("scripts")
        );
        assert!(no(r#"{"mesh": "m.lsmesh", "textures": {"basecolor": "a.png"}}"#).contains("id"));
    }

    #[test]
    fn flat_textures_are_pngs() {
        let png = flat_png("flat:8080ffff").unwrap();
        let img = crate::assets::png::decode_rgba(&png, 16).unwrap();
        assert_eq!((img.width, img.height), (4, 4));
        assert_eq!(&img.rgba[..4], &[128, 128, 255, 255]);
        assert!(flat_png("skins/a.png").is_none());
        assert!(flat_png("flat:80").is_none());
    }
}
