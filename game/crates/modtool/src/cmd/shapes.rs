//! `mod shapes --model <ModelProjectName>.<FmdbName>`: a model's shapes and materials from the player's own game, the
//! names a mod hides a part of a model by (`actors.setMaterialVisible`): each shape with its material, its vertices,
//! its index count at each level of detail, the bone it hangs on and the bones it is weighted to. Read where the
//! builder has the game's files, as `mod skeleton` reads them, with `content`'s reader of a model file.
//!
//! Nothing is written: the list is printed (`--output json`: the result). It names the game's own parts, so it is the
//! player's alone, as `mod data`'s reference is.
//!
//! The result (`--output json`): `{"model", "materials": [{"name", "shapes"}], "shapes": [{"name", "material", "bone",
//! "vertices", "skin", "lods", "skinned"}]}`, the bones by name.

use std::ffi::OsString;

use serde_json::{Value, json};

use crate::args::Args;
use crate::cx::{BuilderCx, OutputMode};
use crate::error::{Error, Result};
use crate::out::Out;

/// Bones of a shape named on its line, at most (the JSON has them all).
const BONES_SHOWN: usize = 6;

/// Runs `mod shapes`.
pub(crate) fn run(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("shapes", args, &[], &["--model"])?;
    a.at_most("shapes", 0)?;
    let model = super::skeleton::model_name("shapes", a.value("--model"))?;
    let (rel, bytes) = super::skeleton::read_model(cx, model)?;
    let failed = |e: content::assets::bfres::BfresError| Error::Failed(format!("{rel}: {e}"));
    let bones = content::assets::bfres::bones(&bytes).map_err(failed)?;
    let materials = content::assets::bfres::materials(&bytes).map_err(failed)?;
    let shapes = content::assets::bfres::shapes(&bytes).map_err(failed)?;
    out.line(format!(
        "{model}: {} shapes, {} materials (made of your own game's model: keep it on this PC)",
        shapes.len(),
        materials.len()
    ));
    for (i, s) in shapes.iter().enumerate() {
        let lods = s.lods.iter().map(u32::to_string).collect::<Vec<_>>().join("/");
        let mut skinned = s.skinned.iter().take(BONES_SHOWN).map(|&k| bones[k].as_str()).collect::<Vec<_>>().join(", ");
        if s.skinned.len() > BONES_SHOWN {
            skinned.push_str(&format!(" and {} more", s.skinned.len() - BONES_SHOWN));
        }
        out.line(format!(
            "  {i:>3} {}  material {}  {} vertices  indices {lods}  on {}  weighted to {} bones ({skinned})",
            s.name,
            materials[s.material],
            s.vertices,
            bones[s.bone],
            s.skinned.len(),
        ));
    }
    // (the document only when it is printed: the bone names of every shape copied into it)
    if out.mode() == OutputMode::Json {
        out.result(document(model, &bones, &materials, &shapes));
    }
    Ok(())
}

/// The list as JSON: the materials, each with its shapes, then the shapes.
pub(crate) fn document(
    model: &str,
    bones: &[String],
    materials: &[String],
    shapes: &[content::assets::bfres::Shape],
) -> Value {
    let mats: Vec<Value> = materials
        .iter()
        .enumerate()
        .map(|(m, name)| {
            let of: Vec<&str> = shapes.iter().filter(|s| s.material == m).map(|s| s.name.as_str()).collect();
            json!({"name": name, "shapes": of})
        })
        .collect();
    let list: Vec<Value> = shapes
        .iter()
        .map(|s| {
            json!({
                "name": s.name,
                "material": materials[s.material],
                "bone": bones[s.bone],
                "vertices": s.vertices,
                "skin": s.skin,
                "lods": s.lods,
                "skinned": s.skinned.iter().map(|&k| bones[k].as_str()).collect::<Vec<_>>(),
            })
        })
        .collect();
    json!({"model": model, "materials": mats, "shapes": list})
}

#[cfg(test)]
mod tests {
    use content::assets::bfres::make::{MadeShape, bfres, with_shapes};

    use crate::testing::{FakeBuilder, Scratch};

    #[test]
    fn the_shapes_of_a_made_up_model() {
        let v = Scratch::new("shapes");
        let hair = MadeShape {
            name: "Hair__Mt_Hair",
            material: 0,
            bone: 0,
            vertices: 300,
            skin: 4,
            lods: &[900, 450],
            skinned: &[1],
        };
        let b = with_shapes(bfres("Body", "Fake.Body", &["Tex"], &["Root", "Head"], 0), "Mt_Hair", &[hair]);
        v.write("romfs/Model/Fake.Body.bfres.zs", build_assets::zs::compress(&b));
        let mut fb = FakeBuilder::new("shapes");
        fb.version_dir = Some(v.path().to_path_buf());
        let (r, text) = fb.run(&["shapes", "--model", "Fake.Body"]);
        assert!(r.is_ok(), "{text}");
        assert!(text.contains("Fake.Body: 1 shapes, 1 materials"), "{text}");
        assert!(
            text.contains(
                "Hair__Mt_Hair  material Mt_Hair  300 vertices  indices 900/450  on Root  weighted to 1 bones (Head)"
            ),
            "{text}"
        );
        assert!(matches!(fb.run(&["shapes"]).0, Err(crate::Error::Usage(_))));
        assert!(matches!(fb.run(&["shapes", "--model", "../x"]).0, Err(crate::Error::Usage(_))));
        assert!(matches!(fb.run(&["shapes", "--model", "No.Such"]).0, Err(crate::Error::Failed(_))));
    }

    #[test]
    fn the_document_names_bones_and_materials() {
        let shape = content::assets::bfres::Shape {
            name: "Face__Mt_Face".into(),
            material: 1,
            bone: 0,
            vertices: 10,
            skin: 2,
            lods: vec![30],
            skinned: vec![1, 0],
        };
        let d = super::document("P.M", &["Root".into(), "Head".into()], &["Mt_A".into(), "Mt_Face".into()], &[shape]);
        assert_eq!(d["materials"][0]["shapes"], serde_json::json!([]));
        assert_eq!(d["materials"][1]["shapes"], serde_json::json!(["Face__Mt_Face"]));
        assert_eq!(d["shapes"][0]["material"], "Mt_Face");
        assert_eq!(d["shapes"][0]["skinned"], serde_json::json!(["Head", "Root"]));
        assert_eq!(d["shapes"][0]["lods"], serde_json::json!([30]));
    }
}
