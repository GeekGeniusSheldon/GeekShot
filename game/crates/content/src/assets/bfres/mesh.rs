//! Replace a named template draw with an authored LSMESH1 triangle mesh.
//! Keep the material's vertex layout, bind the imported vertices to Root and move the GPU pool as one block.
use super::{BONE_SIZE, Fres};
use crate::bin::{align_up, put_u16, put_u32, put_u64, u16_at, u32_at, u64_at};

type Result<T> = std::result::Result<T, &'static str>;
const INVALID: &str = "invalid BFRES mesh layout";

/// Offsets loaded from a template must address the specified table before field offsets are added.
struct Data<'a>(&'a [u8]);
impl Data<'_> {
    fn table(&self, field: usize, size: usize) -> Result<usize> {
        let at = usize::try_from(u64_at(self.0, field).ok_or(INVALID)?).map_err(|_| INVALID)?;
        if at == 0 || at > self.0.len() || size > self.0.len() - at {
            return Err(INVALID);
        }
        Ok(at)
    }
    fn short(&self, at: usize) -> usize {
        u16_at(self.0, at).unwrap() as usize
    }
    fn word(&self, at: usize) -> usize {
        u32_at(self.0, at).unwrap() as usize
    }
    fn float(&self, at: usize) -> f32 {
        f32::from_bits(u32_at(self.0, at).unwrap())
    }
}

struct Geometry<'a> {
    vertices: &'a [u8],
    indices: &'a [u8],
    center: [f32; 3],
    half: [f32; 3],
}
impl<'a> Geometry<'a> {
    fn read(bytes: &'a [u8]) -> Result<Self> {
        if bytes.get(..8) != Some(b"LSMESH1\0") || bytes.len() < 16 {
            return Err("expected an LSMESH1 file");
        }
        let data = Data(bytes);
        let nv = data.word(8);
        let ni = data.word(12);
        if !(1..=200_000).contains(&nv)
            || !(3..=600_000).contains(&ni)
            || ni % 3 != 0
            || bytes.len() != 16 + 48 * nv + 4 * ni
        {
            return Err("invalid LSMESH1 counts or length");
        }
        let (vertices, indices) = bytes[16..].split_at(48 * nv);
        let mut lo = [f32::INFINITY; 3];
        let mut hi = [f32::NEG_INFINITY; 3];
        for vertex in vertices.as_chunks::<48>().0 {
            for c in 0..12 {
                let v = Data(vertex).float(4 * c);
                if !v.is_finite() || v.abs() > if c < 3 { 10000. } else { 65504. } {
                    return Err("invalid vertex value");
                }
                if c < 3 {
                    lo[c] = lo[c].min(v);
                    hi[c] = hi[c].max(v);
                }
            }
        }
        if indices.as_chunks::<4>().0.iter().any(|i| Data(i).word(0) >= nv) {
            return Err("triangle index exceeds vertex count");
        }
        Ok(Self {
            vertices,
            indices,
            center: std::array::from_fn(|i| (hi[i] + lo[i]) * 0.5),
            half: std::array::from_fn(|i| (hi[i] - lo[i]) * 0.5),
        })
    }
}

fn snorm(v: f32, bits: u32) -> u32 {
    ((v.clamp(-1., 1.) * ((1 << (bits - 1)) - 1) as f32).round() as i32 as u32) & ((1 << bits) - 1)
}
fn half_float(v: f32) -> u16 {
    let bits = v.to_bits();
    let sign = ((bits >> 16) & 0x8000) as u16;
    let exp = ((bits >> 23) & 255) as i32 - 112;
    let mant = bits & 0x7fffff;
    if exp < -10 {
        return sign;
    }
    if exp <= 0 {
        return sign | (((mant | 0x800000) + (1 << (13 - exp))) >> (14 - exp)) as u16;
    }
    sign | ((exp as u16) << 10) | (mant >> 13) as u16
}
fn encode(dst: &mut [u8], fmt: usize, v: [f32; 4]) -> Result<()> {
    let (count, width) = match fmt {
        0x1805 => (3, 4),
        0x1705 => (2, 4),
        0x1905 => (4, 4),
        0x1205 | 0x1201 | 0x1202 => (2, 2),
        0x1505 => (4, 2),
        0x0b01..=0x0b03 => (4, 1),
        0x0901..=0x0903 => (2, 1),
        0x0201 | 0x0203 => (1, 1),
        0x0e02 => {
            if dst.len() < 4 {
                return Err(INVALID);
            }
            put_u32(
                dst,
                0,
                snorm(v[0], 10) | (snorm(v[1], 10) << 10) | (snorm(v[2], 10) << 20) | (snorm(v[3], 2) << 30),
            );
            return Ok(());
        }
        _ => return Err("unsupported vertex attribute format"),
    };
    if dst.len() < count * width {
        return Err(INVALID);
    }
    for (i, x) in v.into_iter().take(count).enumerate() {
        if width == 4 {
            put_u32(dst, 4 * i, x.to_bits());
            continue;
        }
        let val = match fmt & 255 {
            5 => u32::from(half_float(x)),
            2 => snorm(x, (8 * width) as u32),
            1 => (x.clamp(0., 1.) * if width == 2 { 65535. } else { 255. }).round() as u32,
            _ => x.max(0.).round() as u32,
        };
        if width == 2 { put_u16(dst, 2 * i, val as u16) } else { dst[i] = val as u8 }
    }
    Ok(())
}

fn root_binding(d: &Data<'_>, out: &mut [u8], f: &Fres<'_>, shape: usize) -> Result<usize> {
    let weights = d.0[shape + 0x5a];
    if weights == 0 {
        return Ok(0);
    }
    let sk = d.table(f.fmdl as usize + 0x18, 0x40)?;
    let smooth = d.short(sk + 0x3a);
    let rigid = d.short(sk + 0x3c);
    let range = if weights > 1 { 0..smooth } else { smooth..smooth + rigid };
    let slots = d.table(sk + 0x18, 2 * (smooth + rigid))?;
    let skin_count = d.short(shape + 0x58);
    if range.is_empty() || skin_count == 0 || weights > 4 {
        return Err("unsupported skin layout");
    }
    let skin = d.table(shape + 0x20, 2 * skin_count)?;
    let bind = range.clone().find(|i| d.short(slots + 2 * i) == 0).unwrap_or(range.start);
    let previous = d.short(slots + 2 * bind);
    if bind > 255 || previous >= f.nbones {
        return Err("invalid root matrix slot");
    }
    let bone_field = f.bones_at as usize + if weights > 1 { 0x24 } else { 0x26 };
    put_u16(out, bone_field + BONE_SIZE as usize * previous, 0xffff);
    put_u16(out, bone_field, bind as u16);
    put_u16(out, slots + 2 * bind, 0);
    put_u16(out, skin, 0);
    if weights > 1 {
        let inv = d.table(sk + 0x20, 48 * smooth)? + 48 * bind;
        for i in 0..12 {
            put_u32(out, inv + 4 * i, if [0, 5, 10].contains(&i) { 1f32.to_bits() } else { 0 })
        }
    }
    Ok(bind)
}

fn update_draws(
    d: &Data<'_>,
    out: &mut [u8],
    shapes: std::ops::Range<usize>,
    selected: usize,
    g: &Geometry<'_>,
    index_offset: usize,
) -> Result<()> {
    let count = (g.indices.len() / 4) as u32;
    let radius = g.half.iter().map(|x| x * x).sum::<f32>().sqrt();
    let mut budget = d.0.len() / 8;
    for shape in shapes.step_by(0x60) {
        let chosen = shape == selected;
        let weights = d.0[shape + 0x5a];
        let lods = d.0[shape + 0x5b] as usize;
        if lods == 0 {
            if chosen {
                return Err("shape has no LODs");
            }
            continue;
        }
        let meshes = d.table(shape + 0x18, 0x38 * lods)?;
        let mut boxes = 0;
        if chosen {
            put_u16(out, shape + 0x54, 0);
            put_u16(out, shape + 0x58, u16::from(weights != 0));
        }
        for lod in 0..lods {
            let m = meshes + lod * 0x38;
            let n = d.short(m + 0x34);
            if n == 0 || n > budget {
                return Err(INVALID);
            }
            budget -= n;
            let sub = d.table(m, 8 * n)?;
            put_u32(out, m + 0x2c, if chosen { count } else { 0 });
            for k in 0..n {
                put_u32(out, sub + 8 * k, 0);
                put_u32(out, sub + 8 * k + 4, if chosen && k == 0 { count } else { 0 });
            }
            if !chosen {
                continue;
            }
            let size = d.table(m + 0x18, 16)?;
            for (i, v) in [index_offset as u32, 3, 2, count, 0].into_iter().enumerate() {
                put_u32(out, m + 0x20 + 4 * i, v)
            }
            put_u32(out, size, count * 4);
            let box_at = d.table(shape + 0x38, boxes + 24 * (n + 1))? + boxes;
            for i in 0..=n {
                for c in 0..3 {
                    put_u32(out, box_at + 24 * i + 4 * c, g.center[c].to_bits());
                    put_u32(out, box_at + 24 * i + 12 + 4 * c, g.half[c].to_bits());
                }
            }
            // A shape has one bounding sphere, whatever its LOD count: in the game's rigid multi-LOD models the LODs'
            // sub-mesh tables follow it, so a sphere written per LOD overwrote the near LODs' draw counts. Every LOD
            // draws the same mesh here, so the one sphere holds them all.
            if lod == 0 {
                let sphere = d.table(shape + 0x40, 16)?;
                for c in 0..3 {
                    put_u32(out, sphere + 4 * c, g.center[c].to_bits())
                }
                put_u32(out, sphere + 12, radius.to_bits());
            }
            boxes += 24 * (n + 1);
        }
    }
    Ok(())
}

fn relocate(d: &Data<'_>, out: &mut [u8], sec: usize, insert: usize, add: usize) -> Result<()> {
    let entries = sec + 6 * 24;
    let mut budget = d.0.len() / 8;
    for section in 0..6 {
        let s = sec + 24 * section;
        let start = d.word(s + 8);
        let size = d.word(s + 12);
        if start > d.0.len() || size > d.0.len() - start {
            return Err(INVALID);
        }
        if start >= insert {
            put_u32(out, s + add + 8, (start + add) as u32)
        }
        if section == 2 {
            put_u32(out, s + add + 12, (size + add) as u32)
        }
        let first = d.word(s + 16);
        let count = d.word(s + 20);
        if first + count > (d.0.len() - entries) / 8 {
            return Err(INVALID);
        }
        for i in first..first + count {
            let e = entries + 8 * i;
            let loc = d.word(e);
            let structs = d.short(e + 4);
            let ptrs = d.0[e + 6] as usize;
            let skip = d.0[e + 7] as usize;
            if structs * ptrs > budget || loc > d.0.len() {
                return Err(INVALID);
            }
            budget -= structs * ptrs;
            if loc >= insert {
                put_u32(out, e + add, (loc + add) as u32)
            }
            for k in 0..structs {
                for p in 0..ptrs {
                    let at = loc + 8 * (k * (ptrs + skip) + p);
                    let target = u64_at(d.0, at).ok_or(INVALID)?;
                    if target > d.0.len() as u64 {
                        return Err(INVALID);
                    }
                    if target >= insert as u64 {
                        put_u64(out, at + if at >= insert { add } else { 0 }, target + add as u64)
                    }
                }
            }
        }
    }
    Ok(())
}

/// An LSMESH1 file's bounds, checked as an import checks it: the box's center and its half sizes, in metres.
pub fn mesh_bounds(source: &[u8]) -> Result<([f32; 3], [f32; 3])> {
    let g = Geometry::read(source)?;
    Ok((g.center, g.half))
}

/// Import a portable mesh into a decompressed BFRES template, preserving its materials and skeleton.
pub fn static_mesh(template: &[u8], source: &[u8], name: &str) -> Result<Vec<u8>> {
    let f = Fres::open(template).map_err(|_| INVALID)?;
    let d = Data(&template[..f.n as usize]);
    let g = Geometry::read(source)?;
    if f.nbones == 0 {
        return Err("no root bone");
    }
    let root = f.bones_at as usize;
    if d.short(root + 0x22) != 0xffff {
        return Err("first bone is not a root");
    }
    // (scale 1, no turn, no move: the rotation is Euler angles when bit 12 of the flags at +0x2C is set, x y z all 0,
    // else a quaternion, x y z 0 and w 1 or -1; a NaN fails each test)
    let euler = (d.word(root + 0x2c) >> 12) & 1 == 1;
    let near = |at: usize, v: f32| (d.float(at) - v).abs() <= 1e-6;
    let identity = (0..3)
        .all(|c| near(root + 0x30 + 4 * c, 1.) && near(root + 0x3c + 4 * c, 0.) && near(root + 0x4c + 4 * c, 0.))
        && (euler || near(root + 0x48, 1.) || near(root + 0x48, -1.));
    if !identity {
        return Err("root transform must be identity");
    }
    let n = d.short(f.fmdl as usize + 0x6a);
    if n == 0 || n > 4096 {
        return Err(INVALID);
    }
    let start = d.table(f.fmdl as usize + 0x28, 0x60 * n)?;
    let shapes = start..start + 0x60 * n;
    let mut selected = None;
    for sh in shapes.clone().step_by(0x60) {
        if &d.0[sh..sh + 4] != b"FSHP" {
            return Err(INVALID);
        }
        if f.str_at(u64_at(d.0, sh + 8).ok_or(INVALID)?).ok_or(INVALID)? == name.as_bytes() {
            selected = Some(sh)
        }
    }
    let sh = selected.ok_or("shape not found")?;
    if d.0[sh + 0x5c] != 0 {
        return Err("shape has morph targets");
    }
    let v = d.table(sh + 0x10, 0x58)?;
    let na = d.0[v + 0x4c] as usize;
    let nb = d.0[v + 0x4d] as usize;
    if &d.0[v..v + 4] != b"FVTX" || !(1..=32).contains(&na) || !(1..=16).contains(&nb) {
        return Err(INVALID);
    }
    let attrs = d.table(v + 8, 16 * na)?;
    let sizes = d.table(v + 0x30, 16 * nb)?;
    let strides = d.table(v + 0x38, 16 * nb)?;
    let sec = f.rlt as usize + 16;
    if sec + 24 * 6 > d.0.len() || d.word(sec - 8) != 6 {
        return Err("unsupported relocation layout");
    }
    let base = d.word(sec + 24 + 8);
    let insert = d.word(sec + 4 * 24 + 8);
    let bi = d.table(0xb0, 16)?;
    if insert > f.rlt as usize
        || insert < base
        || insert % 4096 != 0
        || u64_at(d.0, bi + 8) != Some(base as u64)
        || d.word(sec + 2 * 24 + 8) + d.word(sec + 2 * 24 + 12) != insert
    {
        return Err("unsupported GPU buffer layout");
    }
    let nv = g.vertices.len() / 48;
    let mut buffers = Vec::with_capacity(nb);
    let mut add = align_up(g.indices.len(), 8);
    for i in 0..nb {
        let stride = d.word(strides + 16 * i);
        if !(1..=256).contains(&stride) {
            return Err("unsupported vertex stride");
        }
        buffers.push((insert + add, stride));
        add = align_up(add + stride * nv, 8);
    }
    add = align_up(add, 4096);
    if d.0.len() + add > 256 << 20 {
        return Err("imported model exceeds 256 MiB");
    }
    // The shape, vertex and skeleton metadata precede the GPU allocation.
    // Restrict every metadata table dereference below to that prefix.
    let meta = Data(&d.0[..insert]);
    if [
        sh + 0x60,
        shapes.end,
        v + 0x58,
        attrs + 16 * na,
        sizes + 16 * nb,
        strides + 16 * nb,
        bi + 16,
        root + f.nbones * BONE_SIZE as usize,
        f.fmdl as usize + 0x78,
        f.str_at as usize + 16,
    ]
    .into_iter()
    .any(|end| end > insert)
    {
        return Err(INVALID);
    }
    let mut out = vec![0; d.0.len() + add];
    out[..insert].copy_from_slice(meta.0);
    out[insert + add..].copy_from_slice(&d.0[insert..]);
    out[insert..insert + g.indices.len()].copy_from_slice(g.indices);
    let bind = root_binding(&meta, &mut out, &f, sh)?;
    let mut position = false;
    for a in (attrs..attrs + 16 * na).step_by(16) {
        let key = f.str_at(u64_at(d.0, a).ok_or(INVALID)?).ok_or(INVALID)?;
        let fmt = d.short(a + 8);
        let offset = d.short(a + 12);
        let &(start, stride) = buffers.get(d.short(a + 14)).ok_or(INVALID)?;
        if offset >= stride {
            return Err(INVALID);
        }
        for (i, vertex) in g.vertices.as_chunks::<48>().0.iter().enumerate() {
            let mut vals = [0.; 4];
            let src = Data(vertex);
            let (first, count) = match key {
                b"_p0" => {
                    position = true;
                    (0, 3)
                }
                b"_n0" => (3, 3),
                b"_t0" => (6, 4),
                k if k.starts_with(b"_u") => (10, 2),
                b"_w0" => {
                    vals[0] = 1.;
                    (0, 0)
                }
                b"_i0" => {
                    vals.fill(bind as f32);
                    (0, 0)
                }
                b"_c0" => {
                    vals.fill(1.);
                    (0, 0)
                }
                _ => return Err("unsupported template attribute"),
            };
            for (j, val) in vals[..count].iter_mut().enumerate() {
                *val = src.float(4 * (first + j))
            }
            let at = start + stride * i;
            encode(&mut out[at + offset..at + stride], fmt, vals)?;
        }
    }
    if !position {
        return Err("template has no position attribute");
    }
    for (i, &(_, stride)) in buffers.iter().enumerate() {
        put_u32(&mut out, sizes + 16 * i, (stride * nv) as u32)
    }
    put_u32(&mut out, v + 0x48, (buffers[0].0 - base) as u32);
    put_u32(&mut out, v + 0x50, nv as u32);
    out[v + 0x54] = d.0[sh + 0x5a];
    update_draws(&meta, &mut out, shapes, sh, &g, insert - base)?;
    relocate(&d, &mut out, sec, insert, add)?;
    // (the header's 32-bit offset of the file's name, at 0x10, is in no relocation table: moved by hand when the name
    // is after the insert, as it is when a skin's rename had no room in the string pool and put it past the table)
    let file_name = d.word(0x10);
    if file_name >= insert {
        put_u32(&mut out, 0x10, (file_name + add).try_into().map_err(|_| INVALID)?);
    }
    let rlt = f.rlt as usize + add;
    for (at, val) in [
        (bi + 4, d.word(bi + 4) + add),
        (0x18, rlt),
        (0x1c, d.0.len() + add),
        (rlt + 4, rlt),
        (f.str_at as usize + 8, d.word(f.str_at as usize + 8) + add),
    ] {
        put_u32(&mut out, at, val.try_into().map_err(|_| INVALID)?);
    }
    Ok(out)
}
