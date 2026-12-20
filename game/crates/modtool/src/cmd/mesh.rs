//! `mod mesh <model.glb|.gltf> [--out FILE.lsmesh] [--image FILE.png] [--height M | --scale S] [--yaw DEG]
//! [--atlas PX]`: a glTF the author exported made a static mesh file and its base colour image, for `content.prop`'s
//! and an actor's `mesh` ([`content::assets::lsmesh`]; docs/modding/assets.md#static-meshes). No game file is read.
//!
//! `--out` defaults to the glTF's name with `.lsmesh`; `--image`, to the mesh's name with `_basecolor.png`. The model
//! stands on its base, centred, at its own size in metres (glTF's unit) or `--scale`d, or at `--height` metres; `--yaw`
//! turns it about Y first. Several materials, or a texture that repeats, make one atlas of `--atlas` pixels a side
//! (2048; at most 4096, the largest image a skin reads).
//!
//! The result (`--output json`): `{"mesh", "image", "vertices", "triangles", "size": [x, y, z], "tiles", "notes"}`.

use std::ffi::OsString;
use std::path::{Component, Path, PathBuf};

use content::assets::{gltf, lsmesh, png};
use serde_json::json;

use super::asset::write;
use crate::args::Args;
use crate::cx::BuilderCx;
use crate::error::{Error, Result};
use crate::out::Out;

/// What a model is read within: an author's own file on their own PC, so more than a mod's model in the game. Its
/// files together at most 256 MiB, and once read at most 544 MiB: eight textures of the largest side (64 MiB each)
/// beside the most geometry.
const LIMITS: gltf::Limits = gltf::Limits {
    file_bytes: 256 << 20,
    triangles: 200_000,
    vertices: 600_000,
    textures: 64,
    side: lsmesh::MAX_SIDE,
    nodes: 4096,
    parts: 1024,
    bytes: 544 << 20,
};

fn number(a: &Args, option: &str, what: &str) -> Result<Option<f32>> {
    a.value(option)
        .map(|v| {
            v.parse::<f32>()
                .ok()
                .filter(|x| x.is_finite())
                .ok_or_else(|| Error::Usage(format!("mod mesh: {option} {v}: {what}")))
        })
        .transpose()
}

/// The path `name` (beside `stem`'s file, its extension `ext`) in place of `stem`'s own extension.
fn beside(stem: &Path, ext: &str) -> PathBuf {
    let name = stem.file_stem().map_or_else(|| "mesh".into(), |s| s.to_string_lossy().into_owned());
    stem.with_file_name(format!("{name}{ext}"))
}

/// Reads a file a glTF names, inside the glTF's own folder only, at most `cap` bytes.
fn external(dir: &Path, uri: &str, cap: usize) -> std::result::Result<Vec<u8>, String> {
    let rel = Path::new(uri);
    if !rel.components().all(|c| matches!(c, Component::Normal(_))) {
        return Err(format!("{uri}: a file beside the model is named without .. or a root"));
    }
    let path = dir.join(rel);
    let len = std::fs::metadata(&path).map_err(|e| format!("{uri}: {e}"))?.len();
    if len > cap as u64 {
        return Err(format!("{uri}: {len} bytes, past the {cap} left"));
    }
    std::fs::read(&path).map_err(|e| format!("{uri}: {e}"))
}

/// A path as one name for the file it is: links and `..` followed as far as it exists, letter case dropped where the
/// system's file names have none. `None` for a `..` out of a folder that does not exist: where it leads is not known
/// until the folder is made (only where the system does not take `..` by the path's words alone, as Windows does).
fn same_file_key(path: &Path) -> Option<PathBuf> {
    let whole = std::path::absolute(path).unwrap_or_else(|_| path.to_path_buf());
    let mut tail = Vec::new();
    let mut at = whole.as_path();
    let found = loop {
        if let Ok(real) = std::fs::canonicalize(at) {
            break real;
        }
        match (at.parent(), at.file_name()) {
            (Some(up), Some(name)) => {
                tail.push(name.to_owned());
                at = up;
            }
            (Some(_), None) => return None,
            (None, _) => break at.to_path_buf(),
        }
    };
    let key = tail.iter().rev().fold(found, |p, name| p.join(name));
    Some(if cfg!(any(windows, target_os = "macos")) { key.to_string_lossy().to_lowercase().into() } else { key })
}

/// Refuses outputs that would take the place of what is read (the glTF, `read`'s files beside it) or of each other. A
/// hard link to one of them is another name: the write leaves the file it linked as it was ([`write`]).
fn outputs_apart(read: &[PathBuf], mesh: &Path, image: &Path) -> Result<()> {
    let key = |path: &Path| {
        same_file_key(path).ok_or_else(|| {
            let why = "a .. out of a folder that does not exist: name it without the ..";
            Error::Usage(format!("mod mesh: {}: {why}", path.display()))
        })
    };
    let (m, i) = (key(mesh)?, key(image)?);
    if m == i {
        return Err(Error::Usage(format!("mod mesh: --out and --image are the same file ({})", mesh.display())));
    }
    for r in read {
        let source = key(r)?;
        for (option, path, out) in [("--out", mesh, &m), ("--image", image, &i)] {
            if source == *out {
                return Err(Error::Usage(format!(
                    "mod mesh: {} is a file the model is read from: name another with {option}",
                    path.display()
                )));
            }
        }
    }
    Ok(())
}

/// Runs `mod mesh`.
pub(crate) fn run(args: &[OsString], _cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("mesh", args, &[], &["--out", "--image", "--height", "--scale", "--yaw", "--atlas"])?;
    let [file] = a.at_most("mesh", 1)? else {
        return Err(Error::Usage("mod mesh: one glTF file (.glb or .gltf)".into()));
    };
    let lower = file.to_ascii_lowercase();
    if !lower.ends_with(".glb") && !lower.ends_with(".gltf") {
        return Err(Error::Usage(format!(
            "mod mesh: {file}: a .glb or .gltf (export glTF from Blender, Maya or any other tool first)"
        )));
    }
    let height = number(&a, "--height", "metres, above 0 and at most 100")?;
    let scale = number(&a, "--scale", "a factor above 0")?;
    if height.is_some() && scale.is_some() {
        return Err(Error::Usage("mod mesh: --height or --scale, not both".into()));
    }
    let atlas =
        match a.value("--atlas") {
            None => 2048,
            Some(v) => v.parse::<u32>().ok().filter(|s| (64..=lsmesh::MAX_SIDE).contains(s)).ok_or_else(|| {
                Error::Usage(format!("mod mesh: --atlas {v}: pixels a side, 64 to {}", lsmesh::MAX_SIDE))
            })?,
        };
    let opts = lsmesh::Options {
        height,
        scale: scale.unwrap_or(1.0),
        yaw: number(&a, "--yaw", "degrees")?.unwrap_or(0.0),
        atlas,
        ..lsmesh::Options::default()
    };
    let src = PathBuf::from(file);
    let target = a.value("--out").map_or_else(|| beside(&src, ".lsmesh"), PathBuf::from);
    let image_path = a.value("--image").map_or_else(
        || {
            let stem = target.file_stem().map_or_else(|| "mesh".into(), |s| s.to_string_lossy().into_owned());
            target.with_file_name(format!("{stem}_basecolor.png"))
        },
        PathBuf::from,
    );
    let data = std::fs::read(&src).map_err(|e| Error::io(&src, e))?;
    let dir = src.parent().map_or_else(PathBuf::new, Path::to_path_buf);
    let mut read = vec![src.clone()];
    let mut side_file = |uri: &str, cap: usize| {
        read.push(dir.join(uri));
        external(&dir, uri, cap)
    };
    let model = gltf::read(&data, &mut side_file, &LIMITS).map_err(|e| Error::Failed(format!("{file}: {e}")))?;
    // (before anything is written: the model's own texture is often named as the image is by default)
    outputs_apart(&read, &target, &image_path)?;
    let made = lsmesh::export(&model, &opts).map_err(|e| Error::Failed(format!("{file}: {e}")))?;
    let png = png::encode_rgba(made.image.width, made.image.height, &made.image.rgba)
        .ok_or_else(|| Error::Failed(format!("{file}: its image cannot be written")))?;
    for (path, bytes) in [(&target, &made.mesh), (&image_path, &png)] {
        write(path, bytes)?;
    }
    let [x, y, z] = made.size;
    out.line(format!(
        "wrote {}: {} vertices, {} triangles, {x:.2} x {y:.2} x {z:.2} m; {} ({}x{}, {} {})",
        target.display(),
        made.vertices,
        made.triangles,
        image_path.display(),
        made.image.width,
        made.image.height,
        made.tiles,
        if made.tiles == 1 { "material" } else { "materials in an atlas" },
    ));
    for n in &made.notes {
        out.line(format!("note: {n}"));
    }
    if model.skipped > 0 {
        out.line(format!("note: {} primitives that are not triangles were left out", model.skipped));
    }
    out.result(json!({
        "mesh": target.display().to_string(), "image": image_path.display().to_string(),
        "vertices": made.vertices, "triangles": made.triangles, "size": made.size, "tiles": made.tiles,
        "notes": made.notes,
    }));
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn outputs_never_write_over_the_model_or_each_other() {
        let dir = std::env::temp_dir().join(format!("longshot-mesh-out-{}", std::process::id()));
        std::fs::create_dir_all(dir.join("tex")).unwrap();
        let (src, tex) = (dir.join("table.glb"), dir.join("tex/table_basecolor.png"));
        std::fs::write(&src, b"glb").unwrap();
        std::fs::write(&tex, b"png").unwrap();
        let read = [src.clone(), tex.clone()];
        let (mesh, image) = (dir.join("new/table.lsmesh"), dir.join("new/table.png"));
        assert!(outputs_apart(&read, &mesh, &image).is_ok(), "files apart, their folder not made yet");
        assert!(outputs_apart(&read, &src, &image).is_err(), "--out the model");
        assert!(outputs_apart(&read, &mesh, &src).is_err(), "--image the model");
        assert!(outputs_apart(&read, &mesh, &dir.join("new/../tex/table_basecolor.png")).is_err(), "its texture");
        assert!(outputs_apart(&read, &dir.join("tex/../table.glb"), &image).is_err(), "the model by another path");
        assert!(outputs_apart(&read, &mesh, &dir.join("new/./table.lsmesh")).is_err(), "one file for both");
        // (a hard link to the model as an output: the link is the new file, the model as it was)
        let link = dir.join("link.lsmesh");
        std::fs::hard_link(&src, &link).unwrap();
        assert!(outputs_apart(&read, &link, &image).is_ok());
        write(&link, b"mesh").unwrap();
        assert_eq!((std::fs::read(&src).unwrap(), std::fs::read(&link).unwrap()), (b"glb".to_vec(), b"mesh".to_vec()));
        if cfg!(windows) {
            assert!(outputs_apart(&read, &dir.join("TABLE.GLB"), &image).is_err(), "the model in capitals");
            assert!(outputs_apart(&read, &mesh, &dir.join("NEW/Table.LSMESH")).is_err(), "one file in capitals");
        }
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn a_model_with_largest_side_textures_fits_the_limits() {
        let texture = (LIMITS.side as usize).pow(2) * 4;
        let geometry = LIMITS.vertices * size_of::<gltf::Vertex>() + LIMITS.triangles * 3 * 4;
        assert!(8 * texture + geometry <= LIMITS.bytes, "eight of them with the most geometry");
    }

    #[test]
    fn a_gltfs_files_are_read_only_beside_it() {
        let dir = std::env::temp_dir().join(format!("longshot-mesh-{}", std::process::id()));
        std::fs::create_dir_all(dir.join("tex")).unwrap();
        std::fs::write(dir.join("tex/a.png"), b"1234").unwrap();
        assert_eq!(external(&dir, "tex/a.png", 4).unwrap(), b"1234");
        assert!(external(&dir, "tex/a.png", 3).is_err(), "past its cap");
        assert!(external(&dir, "../a.png", 99).is_err(), "outside the folder");
        assert!(external(&dir, "/etc/passwd", 99).is_err(), "a root");
        assert!(external(&dir, "C:/Windows/win.ini", 99).is_err(), "a drive");
        std::fs::remove_dir_all(&dir).unwrap();
        assert_eq!(beside(Path::new("m/table.glb"), ".lsmesh"), Path::new("m/table.lsmesh"));
    }
}
