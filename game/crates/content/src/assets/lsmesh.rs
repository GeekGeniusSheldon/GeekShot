//! A model made a static mesh file (`.lsmesh`) and its base colour image, for `content.prop` and an actor's `mesh`
//! (`mod mesh`; docs/modding/assets.md#static-meshes). Made from the glTF the mod's author exported ([`super::gltf`]),
//! with none of the game's files.
//!
//! The file, LSMESH1: `LSMESH1\0`, the vertex count and the index count (u32 each), then each vertex as 12 floats (its
//! position in metres, Y up and +Z forward, as glTF's; its unit normal; its tangent's xyz and handedness; its texture
//! coordinate, 0 to 1 from the image's top left), then the triangles' indices (u32, counter-clockwise from the front).
//! [`super::bfres::static_mesh`] writes it into a model on the player's PC.
//!
//! The model is turned by `yaw` about Y, stood on its base (its bounds' bottom at 0, centred on X and Z) and scaled
//! (to a height, or by a factor). Its materials become one image: each base colour texture (its factor multiplied in)
//! or plain colour gets a tile of an atlas, and each triangle's coordinates are moved into its tile; a triangle whose
//! coordinates repeat its texture (outside 0 to 1) is cut at each repeat's edge first, so every piece maps into one
//! tile. One material whose coordinates stay within 0 to 1 keeps its texture as it is. Alpha (`MASK`, `BLEND`) is not
//! kept: a static mesh is drawn opaque.

use std::collections::HashMap;

use super::gltf::{AlphaMode, Model};
use super::png::Image;

/// The file's first bytes.
pub const MAGIC: &[u8; 8] = b"LSMESH1\0";
/// The most vertices a file has ([`super::bfres::static_mesh`]'s limit).
pub const MAX_VERTICES: usize = 200_000;
/// The most indices.
pub const MAX_INDICES: usize = 600_000;
/// The furthest a position is from the origin on any axis, in metres.
pub const MAX_POSITION: f32 = 10_000.0;
/// The largest image side a skin reads.
pub const MAX_SIDE: u32 = 4096;
/// The most texture repeats one triangle spans.
const MAX_REPEATS: i64 = 64;

/// How a model is made a mesh.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Options {
    /// Its height in metres, the scale following from it; `None`: `scale`.
    pub height: Option<f32>,
    /// Its scale when no height is given (glTF's units are metres: 1 keeps them).
    pub scale: f32,
    /// Its turn about Y, in degrees (counter-clockwise seen from above).
    pub yaw: f32,
    /// The atlas's side in pixels when it has several tiles, 64 to [`MAX_SIDE`]; one texture is kept at its own size,
    /// at most this.
    pub atlas: u32,
    /// Each atlas tile's border, its edge pixels repeated so filtering does not bleed the next tile in.
    pub padding: u32,
}

impl Default for Options {
    fn default() -> Self {
        Self { height: None, scale: 1.0, yaw: 0.0, atlas: 2048, padding: 8 }
    }
}

/// A made mesh.
#[derive(Debug, Clone, PartialEq)]
pub struct Export {
    /// The `.lsmesh` file.
    pub mesh: Vec<u8>,
    /// Its base colour image, RGBA8 in sRGB.
    pub image: Image,
    /// Its vertices.
    pub vertices: usize,
    /// Its triangles.
    pub triangles: usize,
    /// Its size in metres (X, Y, Z).
    pub size: [f32; 3],
    /// The image's tiles (1: one texture or colour kept whole).
    pub tiles: usize,
    /// What was not kept, in words for the author (alpha drawn opaque).
    pub notes: Vec<String>,
}

/// Why a model cannot be made a mesh, in words for the author.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
#[error("{0}")]
pub struct MeshError(pub String);

fn err<T>(why: impl Into<String>) -> Result<T, MeshError> {
    Err(MeshError(why.into()))
}

fn too_detailed<T>() -> Result<T, MeshError> {
    err(format!(
        "the mesh comes to more than {MAX_VERTICES} vertices or {} triangles (a triangle that repeats its texture is \
         cut at each repeat): reduce the model's detail or its textures' repeats",
        MAX_INDICES / 3
    ))
}

/// One corner of a triangle.
#[derive(Debug, Clone, Copy, PartialEq)]
struct Corner {
    p: [f32; 3],
    n: [f32; 3],
    uv: [f32; 2],
}

fn lerp(a: &Corner, b: &Corner, t: f32) -> Corner {
    let l = |x: f32, y: f32| x + (y - x) * t;
    Corner {
        p: std::array::from_fn(|i| l(a.p[i], b.p[i])),
        n: unit(std::array::from_fn(|i| l(a.n[i], b.n[i]))),
        uv: std::array::from_fn(|i| l(a.uv[i], b.uv[i])),
    }
}

fn dot(a: [f32; 3], b: [f32; 3]) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

fn cross(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}

fn unit(v: [f32; 3]) -> [f32; 3] {
    let l = dot(v, v).sqrt();
    if l > 1e-12 { v.map(|x| x / l) } else { [0.0, 1.0, 0.0] }
}

/// What a tile shows: a texture with its factor, or a plain colour (linear RGBA).
#[derive(Debug, Clone, Copy, PartialEq)]
enum Tile {
    Texture(u32, [f32; 4]),
    Color([f32; 4]),
}

fn to_linear(c: f32) -> f32 {
    if c <= 0.040_45 { c / 12.92 } else { ((c + 0.055) / 1.055).powf(2.4) }
}

fn to_srgb(c: f32) -> f32 {
    let c = c.clamp(0.0, 1.0);
    if c <= 0.003_130_8 { c * 12.92 } else { 1.055 * c.powf(1.0 / 2.4) - 0.055 }
}

fn byte(c: f32) -> u8 {
    // (0 to 1, rounded)
    (c.clamp(0.0, 1.0) * 255.0 + 0.5) as u8
}

/// A tile's image: the texture with its factor multiplied in (in linear light), or a 4 by 4 plain colour.
fn tile_image(tile: Tile, model: &Model) -> Image {
    match tile {
        Tile::Color(c) => {
            let px = [byte(to_srgb(c[0])), byte(to_srgb(c[1])), byte(to_srgb(c[2])), byte(c[3])];
            Image { width: 4, height: 4, rgba: px.repeat(16) }
        }
        Tile::Texture(t, f) => {
            let src = &model.textures[t as usize];
            if f == [1.0; 4] {
                return src.clone();
            }
            let mut rgba = src.rgba.clone();
            for px in rgba.as_chunks_mut::<4>().0 {
                for (i, c) in px.iter_mut().take(3).enumerate() {
                    *c = byte(to_srgb(to_linear(f32::from(*c) / 255.0) * f[i]));
                }
                px[3] = byte(f32::from(px[3]) / 255.0 * f[3]);
            }
            Image { width: src.width, height: src.height, rgba }
        }
    }
}

/// `img` resized to `w` by `h`: each pixel the mean of the source pixels it covers (bilinear when it grows).
fn resize(img: &Image, w: u32, h: u32) -> Image {
    if (img.width, img.height) == (w, h) {
        return img.clone();
    }
    let (sw, sh) = (img.width as usize, img.height as usize);
    let px = |x: usize, y: usize, c: usize| f32::from(img.rgba[(y * sw + x) * 4 + c]);
    let mut rgba = Vec::with_capacity(w as usize * h as usize * 4);
    let (fx, fy) = (sw as f32 / w as f32, sh as f32 / h as f32);
    for y in 0..h as usize {
        for x in 0..w as usize {
            let mut sum = [0.0f32; 4];
            if fx > 1.0 || fy > 1.0 {
                // (shrinking: the mean of the pixels under it)
                let (x0, x1) = ((x as f32 * fx) as usize, (((x + 1) as f32 * fx).ceil() as usize).clamp(1, sw));
                let (y0, y1) = ((y as f32 * fy) as usize, (((y + 1) as f32 * fy).ceil() as usize).clamp(1, sh));
                let (x0, y0) = (x0.min(x1 - 1), y0.min(y1 - 1));
                for sy in y0..y1 {
                    for sx in x0..x1 {
                        for (c, s) in sum.iter_mut().enumerate() {
                            *s += px(sx, sy, c);
                        }
                    }
                }
                let n = ((x1 - x0) * (y1 - y0)) as f32;
                sum = sum.map(|s| s / n);
            } else {
                // (growing: bilinear, the pixels' centres)
                let u = ((x as f32 + 0.5) * fx - 0.5).clamp(0.0, (sw - 1) as f32);
                let v = ((y as f32 + 0.5) * fy - 0.5).clamp(0.0, (sh - 1) as f32);
                let (x0, y0) = (u as usize, v as usize);
                let (x1, y1) = ((x0 + 1).min(sw - 1), (y0 + 1).min(sh - 1));
                let (tx, ty) = (u - x0 as f32, v - y0 as f32);
                for (c, s) in sum.iter_mut().enumerate() {
                    let top = px(x0, y0, c) * (1.0 - tx) + px(x1, y0, c) * tx;
                    let bottom = px(x0, y1, c) * (1.0 - tx) + px(x1, y1, c) * tx;
                    *s = top * (1.0 - ty) + bottom * ty;
                }
            }
            rgba.extend(sum.map(|s| (s + 0.5).clamp(0.0, 255.0) as u8));
        }
    }
    Image { width: w, height: h, rgba }
}

/// Where a texture coordinate of a tile goes in the image: `(x, y)` the tile's inner top left, `inner` its side, `side`
/// the image's.
#[derive(Debug, Clone, Copy)]
struct Place {
    x: f32,
    y: f32,
    inner: f32,
    side: f32,
}

/// Each piece of a triangle inside one repeat of its texture, its coordinates within 0 to 1.
fn repeats(tri: &[Corner; 3], out: &mut Vec<[Corner; 3]>) -> Result<(), MeshError> {
    let lo: [i64; 2] =
        std::array::from_fn(|a| tri.iter().map(|c| c.uv[a]).fold(f32::INFINITY, f32::min).floor() as i64);
    let hi: [i64; 2] =
        std::array::from_fn(|a| tri.iter().map(|c| c.uv[a]).fold(f32::NEG_INFINITY, f32::max).ceil() as i64);
    let cells = |a: usize| (hi[a] - lo[a]).max(1);
    if cells(0) * cells(1) > MAX_REPEATS {
        return err(format!("a triangle repeats its texture more than {MAX_REPEATS} times"));
    }
    for cu in lo[0]..lo[0] + cells(0) {
        for cv in lo[1]..lo[1] + cells(1) {
            let mut poly: Vec<Corner> = tri.to_vec();
            for (axis, bound, sign) in [(0, cu, 1.0f32), (0, cu + 1, -1.0), (1, cv, 1.0), (1, cv + 1, -1.0)] {
                let mut clipped = Vec::with_capacity(poly.len() + 2);
                for (i, a) in poly.iter().enumerate() {
                    let b = &poly[(i + 1) % poly.len()];
                    let (da, db) = ((a.uv[axis] - bound as f32) * sign, (b.uv[axis] - bound as f32) * sign);
                    if da >= 0.0 {
                        clipped.push(*a);
                    }
                    if (da < 0.0) != (db < 0.0) {
                        clipped.push(lerp(a, b, da / (da - db)));
                    }
                }
                poly = clipped;
                if poly.len() < 3 {
                    break;
                }
            }
            for c in &mut poly {
                c.uv = [(c.uv[0] - cu as f32).clamp(0.0, 1.0), (c.uv[1] - cv as f32).clamp(0.0, 1.0)];
            }
            for i in 1..poly.len().saturating_sub(1) {
                out.push([poly[0], poly[i], poly[i + 1]]);
            }
        }
    }
    Ok(())
}

/// The model made a mesh by `o`.
///
/// # Errors
/// An option out of its range, a model with no triangles or no height to scale to, a size past [`MAX_POSITION`], or
/// more vertices or indices than a mesh has.
pub fn export(model: &Model, o: &Options) -> Result<Export, MeshError> {
    if !(64..=MAX_SIDE).contains(&o.atlas) || !(1..=64).contains(&o.padding) || o.padding * 4 >= o.atlas {
        return err(format!("the atlas is 64 to {MAX_SIDE} pixels a side, its tiles' padding 1 to 64"));
    }
    if !o.yaw.is_finite() || !o.scale.is_finite() || o.scale <= 0.0 {
        return err("yaw and scale are finite numbers, the scale above 0");
    }
    if o.height.is_some_and(|h| !h.is_finite() || h <= 0.0 || h > 100.0) {
        return err("a height is above 0 and at most 100 metres");
    }
    let (s, c) = o.yaw.to_radians().sin_cos();
    let turn = |v: [f32; 3]| [c * v[0] + s * v[2], v[1], -s * v[0] + c * v[2]];
    let mut tiles: Vec<Tile> = Vec::new();
    let mut tris: Vec<([Corner; 3], usize)> = Vec::new();
    let mut notes = Vec::new();
    for part in &model.parts {
        if part.count == 0 {
            continue;
        }
        if part.alpha != AlphaMode::Opaque && notes.is_empty() {
            notes.push("a material's alpha (MASK or BLEND) is not kept: the mesh is drawn opaque".to_owned());
        }
        let tile = match part.texture {
            Some(t) if (t as usize) < model.textures.len() => Tile::Texture(t, part.color),
            _ => Tile::Color(part.color),
        };
        let ti = tiles.iter().position(|x| *x == tile).unwrap_or_else(|| {
            tiles.push(tile);
            tiles.len() - 1
        });
        let first = part.first as usize;
        let end = first + part.count as usize;
        let Some(idx) = model.indices.get(first..end) else { return err("a part's triangles are past the model's") };
        for t in idx.as_chunks::<3>().0 {
            let corner = |i: u32| -> Result<Corner, MeshError> {
                let v = model.vertices.get(i as usize).ok_or_else(|| MeshError("an index past the vertices".into()))?;
                Ok(Corner { p: turn(v.position), n: unit(turn(v.normal)), uv: v.uv })
            };
            tris.push(([corner(t[0])?, corner(t[1])?, corner(t[2])?], ti));
        }
    }
    if tris.is_empty() {
        return err("the model has no triangles");
    }
    let mut lo = [f32::INFINITY; 3];
    let mut hi = [f32::NEG_INFINITY; 3];
    for (tri, _) in &tris {
        for k in tri {
            if !k.p.iter().chain(&k.n).chain(&k.uv).all(|x| x.is_finite()) {
                return err("the model has a position, normal or texture coordinate that is not a finite number");
            }
            for a in 0..3 {
                lo[a] = lo[a].min(k.p[a]);
                hi[a] = hi[a].max(k.p[a]);
            }
        }
    }
    let scale = match o.height {
        Some(h) => {
            if hi[1] - lo[1] <= 1e-6 {
                return err("the model has no height to scale to: give a scale instead");
            }
            h / (hi[1] - lo[1])
        }
        None => o.scale,
    };
    let size: [f32; 3] = std::array::from_fn(|a| (hi[a] - lo[a]) * scale);
    for (a, name) in [(0, "X"), (1, "Y"), (2, "Z")] {
        let reach = if a == 1 { size[1] } else { size[a] / 2.0 };
        if reach > MAX_POSITION {
            return err(format!(
                "the mesh reaches {reach:.0} m along {name}; a mesh is at most {MAX_POSITION:.0} m from its origin: \
                 lower its height or scale, or check the model's units"
            ));
        }
    }
    let origin = [(lo[0] + hi[0]) / 2.0, lo[1], (lo[2] + hi[2]) / 2.0];
    for (tri, _) in &mut tris {
        for k in tri {
            k.p = std::array::from_fn(|a| (k.p[a] - origin[a]) * scale);
        }
    }
    let within = tris.iter().all(|(t, _)| t.iter().all(|k| k.uv.iter().all(|u| (0.0..=1.0).contains(u))));
    let (image, placed) = if tiles.len() == 1 && within {
        // (one texture as it is, at most the atlas's side)
        let img = tile_image(tiles[0], model);
        let k = (o.atlas as f32 / img.width.max(img.height) as f32).min(1.0);
        let img = resize(&img, ((img.width as f32 * k) as u32).max(1), ((img.height as f32 * k) as u32).max(1));
        (img, tris.into_iter().map(|(t, _)| t).collect::<Vec<_>>())
    } else {
        atlas(model, &tiles, &tris, o)?
    };
    // (the vertices: one for each distinct corner)
    let mut index: HashMap<[u32; 8], u32> = HashMap::new();
    let mut verts: Vec<Corner> = Vec::new();
    let mut indices: Vec<u32> = Vec::with_capacity(placed.len() * 3);
    for tri in &placed {
        for k in tri {
            let key = [k.p[0], k.p[1], k.p[2], k.n[0], k.n[1], k.n[2], k.uv[0], k.uv[1]].map(f32::to_bits);
            let i = *index.entry(key).or_insert_with(|| {
                verts.push(*k);
                (verts.len() - 1) as u32
            });
            indices.push(i);
        }
        if verts.len() > MAX_VERTICES || indices.len() > MAX_INDICES {
            return too_detailed();
        }
    }
    let tangents = tangents(&verts, &indices);
    let mut mesh = Vec::with_capacity(16 + verts.len() * 48 + indices.len() * 4);
    mesh.extend_from_slice(MAGIC);
    mesh.extend_from_slice(&(verts.len() as u32).to_le_bytes());
    mesh.extend_from_slice(&(indices.len() as u32).to_le_bytes());
    for (k, t) in verts.iter().zip(&tangents) {
        for x in k.p.iter().chain(&k.n).chain(t).chain(&k.uv) {
            mesh.extend_from_slice(&x.to_le_bytes());
        }
    }
    for i in &indices {
        mesh.extend_from_slice(&i.to_le_bytes());
    }
    Ok(Export { mesh, image, vertices: verts.len(), triangles: indices.len() / 3, size, tiles: tiles.len(), notes })
}

/// The atlas of the tiles, and each triangle (cut at its texture's repeats) with its coordinates in its tile.
fn atlas(
    model: &Model,
    tiles: &[Tile],
    tris: &[([Corner; 3], usize)],
    o: &Options,
) -> Result<(Image, Vec<[Corner; 3]>), MeshError> {
    let grid = (tiles.len() as f64).sqrt().ceil() as u32;
    // (plain colours only: a small image, as each tile has no detail)
    let plain = tiles.iter().all(|t| matches!(t, Tile::Color(_)));
    let (side, padding) = if plain { (grid * 16, 4) } else { (o.atlas, o.padding) };
    let step = side / grid;
    if step < 2 * padding + 4 {
        return err(format!("{} materials do not fit a {side}-pixel atlas: make it larger", tiles.len()));
    }
    let inner = step - 2 * padding;
    let mut rgba = vec![0u8; side as usize * side as usize * 4];
    let mut places = Vec::with_capacity(tiles.len());
    for (i, tile) in tiles.iter().enumerate() {
        let (col, row) = (i as u32 % grid, i as u32 / grid);
        let (x0, y0) = (col * step, row * step);
        let img = resize(&tile_image(*tile, model), inner, inner);
        // (the tile and its border: each border pixel its nearest edge pixel)
        for y in 0..step {
            for x in 0..step {
                let sx = x.saturating_sub(padding).min(inner - 1) as usize;
                let sy = y.saturating_sub(padding).min(inner - 1) as usize;
                let from = (sy * inner as usize + sx) * 4;
                let to = (((y0 + y) * side + x0 + x) as usize) * 4;
                rgba[to..to + 4].copy_from_slice(&img.rgba[from..from + 4]);
            }
        }
        places.push(Place {
            x: (x0 + padding) as f32,
            y: (y0 + padding) as f32,
            inner: inner as f32,
            side: side as f32,
        });
    }
    let mut out = Vec::with_capacity(tris.len());
    let mut pieces = Vec::new();
    for (tri, ti) in tris {
        pieces.clear();
        repeats(tri, &mut pieces)?;
        // (as the pieces are made: a triangle has at most a few hundred, the model's together could be millions)
        if out.len() + pieces.len() > MAX_INDICES / 3 {
            return too_detailed();
        }
        let p = places[*ti];
        for piece in &pieces {
            out.push(piece.map(|mut k| {
                k.uv = [(p.x + k.uv[0] * p.inner) / p.side, (p.y + k.uv[1] * p.inner) / p.side];
                k
            }));
        }
    }
    Ok((Image { width: side, height: side, rgba }, out))
}

/// Each vertex's tangent and handedness (`w`: the bitangent, toward growing V, is `w` times normal × tangent), from its
/// triangles' texture coordinates; one at right angles to the normal where they give none.
fn tangents(verts: &[Corner], indices: &[u32]) -> Vec<[f32; 4]> {
    let mut t = vec![[0.0f32; 3]; verts.len()];
    let mut b = vec![[0.0f32; 3]; verts.len()];
    for tri in indices.as_chunks::<3>().0 {
        let [a, c, d] = [tri[0] as usize, tri[1] as usize, tri[2] as usize];
        let e1: [f32; 3] = std::array::from_fn(|i| verts[c].p[i] - verts[a].p[i]);
        let e2: [f32; 3] = std::array::from_fn(|i| verts[d].p[i] - verts[a].p[i]);
        let (du1, dv1) = (verts[c].uv[0] - verts[a].uv[0], verts[c].uv[1] - verts[a].uv[1]);
        let (du2, dv2) = (verts[d].uv[0] - verts[a].uv[0], verts[d].uv[1] - verts[a].uv[1]);
        let r = du1 * dv2 - du2 * dv1;
        if r.abs() < 1e-12 {
            continue;
        }
        let tt: [f32; 3] = std::array::from_fn(|i| (e1[i] * dv2 - e2[i] * dv1) / r);
        let bb: [f32; 3] = std::array::from_fn(|i| (e2[i] * du1 - e1[i] * du2) / r);
        for v in [a, c, d] {
            for i in 0..3 {
                t[v][i] += tt[i];
                b[v][i] += bb[i];
            }
        }
    }
    verts
        .iter()
        .enumerate()
        .map(|(i, k)| {
            let n = k.n;
            let d = dot(n, t[i]);
            let mut tan: [f32; 3] = std::array::from_fn(|a| t[i][a] - n[a] * d);
            if dot(tan, tan) < 1e-12 {
                // (no direction from the coordinates: any one at right angles to the normal)
                let axis = if n[0].abs() < 0.9 { [1.0, 0.0, 0.0] } else { [0.0, 0.0, 1.0] };
                tan = cross(axis, n);
            }
            let tan = unit(tan);
            let w = if dot(cross(n, tan), b[i]) < 0.0 { -1.0 } else { 1.0 };
            [tan[0], tan[1], tan[2], w]
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::super::gltf::{Part, Vertex};
    use super::*;

    fn vertex(p: [f32; 3], uv: [f32; 2]) -> Vertex {
        Vertex { position: p, normal: [0.0, 0.0, 1.0], uv }
    }

    /// A quad facing +Z, 2 m wide and 1 m high, its lower left at (-3, 5, 0): `uv` its corners' coordinates.
    fn quad(uv: [[f32; 2]; 4], parts: Vec<Part>, textures: Vec<Image>) -> Model {
        let p = [[-3.0, 5.0, 0.0], [-1.0, 5.0, 0.0], [-1.0, 6.0, 0.0], [-3.0, 6.0, 0.0]];
        Model {
            vertices: (0..4).map(|i| vertex(p[i], uv[i])).collect(),
            indices: vec![0, 1, 2, 0, 2, 3],
            parts,
            textures,
            min: [-3.0, 5.0, 0.0],
            max: [-1.0, 6.0, 0.0],
            skipped: 0,
        }
    }

    fn part(first: u32, count: u32, color: [f32; 4], texture: Option<u32>) -> Part {
        Part { first, count, color, texture, alpha: AlphaMode::Opaque, cutoff: 0.5 }
    }

    const UNIT: [[f32; 2]; 4] = [[0.0, 1.0], [1.0, 1.0], [1.0, 0.0], [0.0, 0.0]];

    fn red() -> Image {
        Image { width: 8, height: 4, rgba: [255, 0, 0, 255].repeat(32) }
    }

    /// The file's vertices: each one's 12 floats.
    fn vertices(mesh: &[u8]) -> Vec<[f32; 12]> {
        let n = u32::from_le_bytes(mesh[8..12].try_into().unwrap()) as usize;
        (0..n)
            .map(|v| std::array::from_fn(|i| f32::from_le_bytes(mesh[16 + v * 48 + i * 4..][..4].try_into().unwrap())))
            .collect()
    }

    #[test]
    fn one_texture_is_kept_and_the_mesh_stands_on_its_base() {
        let m = quad(UNIT, vec![part(0, 6, [1.0; 4], Some(0))], vec![red()]);
        let e = export(&m, &Options::default()).unwrap();
        assert_eq!((e.vertices, e.triangles, e.tiles), (4, 2, 1));
        assert_eq!((e.image.width, e.image.height), (8, 4), "the texture as it is");
        assert_eq!(e.size, [2.0, 1.0, 0.0]);
        // (the game's reader takes it: centred on X and Z, its base at 0)
        let (center, half) = super::super::bfres::mesh_bounds(&e.mesh).unwrap();
        assert_eq!((center, half), ([0.0, 0.5, 0.0], [1.0, 0.5, 0.0]));
        for v in vertices(&e.mesh) {
            assert_eq!(&v[3..6], &[0.0, 0.0, 1.0], "the normal");
            // (U grows along +X, V down the image toward -Y, and normal x tangent is +Y: w is -1, as the Blender
            // exporter wrote for the same quad)
            assert_eq!(&v[6..10], &[1.0, 0.0, 0.0, -1.0], "the tangent and its handedness");
            assert!(v[10..].iter().all(|u| (0.0..=1.0).contains(u)));
        }
    }

    #[test]
    fn height_scale_and_yaw() {
        let m = quad(UNIT, vec![part(0, 6, [1.0; 4], Some(0))], vec![red()]);
        let e = export(&m, &Options { height: Some(3.0), ..Options::default() }).unwrap();
        assert_eq!(e.size, [6.0, 3.0, 0.0], "3 m high: three times as wide");
        let e = export(&m, &Options { scale: 2.0, yaw: 90.0, ..Options::default() }).unwrap();
        assert!((e.size[0]).abs() < 1e-5 && (e.size[2] - 4.0).abs() < 1e-5, "turned a quarter: its width along Z");
        let n = vertices(&e.mesh)[0];
        assert!((n[3] - 1.0).abs() < 1e-6 && n[5].abs() < 1e-6, "its normal turned with it, to +X");
        let flat = quad(UNIT, vec![part(0, 6, [1.0; 4], None)], vec![]);
        let mut flat = flat;
        for v in &mut flat.vertices {
            v.position[1] = 5.0;
        }
        assert!(export(&flat, &Options { height: Some(1.0), ..Options::default() }).is_err(), "no height");
        assert!(export(&m, &Options { scale: 30_000.0, ..Options::default() }).is_err(), "past 10,000 m");
        assert!(export(&m, &Options { atlas: 8192, ..Options::default() }).is_err(), "past the skin's 4096");
    }

    #[test]
    fn several_materials_share_an_atlas() {
        let blue = Image { width: 2, height: 2, rgba: [0, 0, 255, 255].repeat(4) };
        let m = quad(UNIT, vec![part(0, 3, [1.0; 4], Some(0)), part(3, 3, [1.0; 4], Some(1))], vec![red(), blue]);
        let e = export(&m, &Options { atlas: 256, ..Options::default() }).unwrap();
        assert_eq!((e.tiles, e.image.width, e.image.height), (2, 256, 256));
        // (two tiles of a 2 by 2 grid: red at the top left, blue beside it)
        let at = |x: u32, y: u32| &e.image.rgba[((y * 256 + x) * 4) as usize..][..4];
        assert_eq!((at(64, 64), at(192, 64)), (&[255, 0, 0, 255][..], &[0, 0, 255, 255][..]));
        assert_eq!(at(0, 0), &[255, 0, 0, 255], "the border repeats the tile's edge");
        // (each triangle's coordinates inside its own tile)
        let v = vertices(&e.mesh);
        let inside = |u: f32, lo: f32| u >= lo + 8.0 / 256.0 - 1e-6 && u <= lo + 120.0 / 256.0 + 1e-6;
        assert!(v.iter().all(|x| inside(x[11], 0.0)), "the top row");
        assert!(v.iter().any(|x| inside(x[10], 0.5)) && v.iter().any(|x| inside(x[10], 0.0)));
    }

    #[test]
    fn a_repeating_texture_is_cut_at_each_repeat() {
        let m =
            quad([[0.0, 2.0], [2.0, 2.0], [2.0, 0.0], [0.0, 0.0]], vec![part(0, 6, [1.0; 4], Some(0))], vec![red()]);
        let e = export(&m, &Options { atlas: 256, ..Options::default() }).unwrap();
        assert_eq!(e.tiles, 1);
        assert!(e.triangles >= 8, "two triangles over four repeats: {} pieces", e.triangles);
        let v = vertices(&e.mesh);
        assert!(v.iter().all(|x| x[10..].iter().all(|u| *u >= 8.0 / 256.0 - 1e-6 && *u <= 248.0 / 256.0 + 1e-6)));
        // (the pieces cover the quad: 2 square metres)
        let idx: Vec<u32> =
            e.mesh[16 + v.len() * 48..].as_chunks::<4>().0.iter().map(|b| u32::from_le_bytes(*b)).collect();
        let area: f32 = idx
            .as_chunks::<3>()
            .0
            .iter()
            .map(|t| {
                let p = |i: u32| [v[i as usize][0], v[i as usize][1], v[i as usize][2]];
                let (a, b, c) = (p(t[0]), p(t[1]), p(t[2]));
                let n = cross(std::array::from_fn(|i| b[i] - a[i]), std::array::from_fn(|i| c[i] - a[i]));
                dot(n, n).sqrt() / 2.0
            })
            .sum();
        assert!((area - 2.0).abs() < 1e-4, "{area}");
    }

    #[test]
    fn repeats_past_the_triangle_limit_are_refused() {
        // (the most triangles the reader takes, each cut in the most repeats: millions of pieces, refused as they pass
        // the limit)
        let uv = [[0.0, 8.0], [8.0, 8.0], [8.0, 0.0], [0.0, 0.0]];
        let mut m = quad(uv, vec![part(0, 600_000, [1.0; 4], Some(0))], vec![red()]);
        m.indices = [0, 1, 2, 0, 2, 3].repeat(100_000);
        let e = export(&m, &Options { atlas: 256, ..Options::default() }).unwrap_err();
        assert!(e.0.contains("200000 triangles") && e.0.contains("repeats"), "{e}");
    }

    #[test]
    fn a_colour_factor_is_multiplied_in_and_plain_colours_make_a_small_image() {
        let half = [0.5, 1.0, 1.0, 1.0];
        let m = quad(UNIT, vec![part(0, 6, half, Some(0))], vec![red()]);
        let e = export(&m, &Options::default()).unwrap();
        assert_eq!(&e.image.rgba[..4], &[188, 0, 0, 255], "half the red light, in sRGB");
        let m =
            quad(UNIT, vec![part(0, 3, [1.0, 0.0, 0.0, 1.0], None), part(3, 3, [0.0, 1.0, 0.0, 1.0], None)], vec![]);
        let e = export(&m, &Options::default()).unwrap();
        assert_eq!((e.tiles, e.image.width), (2, 32), "two plain colours: a 32-pixel image");
        let mut alpha = quad(UNIT, vec![part(0, 6, [1.0; 4], Some(0))], vec![red()]);
        alpha.parts[0].alpha = AlphaMode::Mask;
        assert_eq!(export(&alpha, &Options::default()).unwrap().notes.len(), 1, "alpha not kept: said");
    }
}
