//! Props: a server's SixM mesh (.sxm) put into a donor drawable from the player's own game, and an archetype file that
//! names the new model (stages 2 and 3, docs/developers/STREAM_CONTENT.md).
//!
//! Ported from VISE's scripts/stream-prop (drawable_write.py transplant, zdr.py, map_types.py make; commit 33ab404),
//! MIT License, Copyright (c) 2026 letilav0 (third_party/vise). Changed for SixM: the mesh comes from a .sxm whose
//! material slot i is drawn with the donor's shader i; every read of the donor is bounds checked; the archetype's guid is
//! derived from "sixm-addon:<name>"; nothing is written on any refusal.

use std::collections::{BTreeMap, BTreeSet, HashMap};

pub const SYS: u64 = 0x5000_0000;
pub const GFX: u64 = 0x6000_0000;
const SLOTS: usize = 52;
const CLUSTER_VERTS: usize = 128;
const CLUSTER_TRIS: usize = 128;
const CELL: f64 = 16.0;
const COLOUR: [u8; 4] = [0xFF, 0xFF, 0x02, 0xFF];

pub type R<T> = Result<T, String>;

fn rd<const N: usize>(d: &[u8], o: usize) -> R<[u8; N]> {
    d.get(o..o.checked_add(N).ok_or("offset overflow")?)
        .map(|s| s.try_into().unwrap())
        .ok_or_else(|| format!("read past the end at {o:#x}"))
}
pub fn u16_(d: &[u8], o: usize) -> R<u16> { Ok(u16::from_le_bytes(rd(d, o)?)) }
pub fn u32_(d: &[u8], o: usize) -> R<u32> { Ok(u32::from_le_bytes(rd(d, o)?)) }
pub fn u64_(d: &[u8], o: usize) -> R<u64> { Ok(u64::from_le_bytes(rd(d, o)?)) }
fn f32_(d: &[u8], o: usize) -> R<f32> { Ok(f32::from_le_bytes(rd(d, o)?)) }
fn put(d: &mut [u8], o: usize, b: &[u8]) -> R<()> {
    d.get_mut(o..o + b.len()).ok_or_else(|| format!("write past the end at {o:#x}"))?.copy_from_slice(b);
    Ok(())
}
fn byte(d: &[u8], o: usize) -> R<u8> { d.get(o).copied().ok_or_else(|| format!("read past the end at {o:#x}")) }

/// A triangle mesh in metres (+z up, +y the front), as the transplant writes it.
#[derive(Clone, Default, Debug)]
pub struct Mesh {
    pub pos: Vec<[f32; 3]>,
    pub nrm: Vec<[f32; 3]>,
    pub uv: Vec<[f32; 2]>,
    pub tris: Vec<[u32; 3]>,
}
impl Mesh {
    pub fn bounds(&self) -> ([f32; 3], [f32; 3]) {
        let mut lo = [f32::MAX; 3];
        let mut hi = [f32::MIN; 3];
        for p in &self.pos {
            for k in 0..3 {
                lo[k] = lo[k].min(p[k]);
                hi[k] = hi[k].max(p[k]);
            }
        }
        (lo, hi)
    }
}

/// One level of detail: (donor shader, mesh) parts.
pub type Lod = Vec<(u16, Mesh)>;

// ---- the donor drawable (zdr.py) ------------------------------------------------------------------------------------
pub struct Res {
    pub sys: Vec<u8>,
    pub gfx: Vec<u8>,
}
impl Res {
    fn sp(&self, at: usize) -> R<Option<usize>> {
        let p = u64_(&self.sys, at)?;
        Ok((SYS..SYS + self.sys.len() as u64).contains(&p).then(|| (p - SYS) as usize))
    }
    fn sp_req(&self, at: usize, what: &str) -> R<usize> { self.sp(at)?.ok_or_else(|| format!("the donor has no {what}")) }
    fn gp(&self, at: usize) -> R<Option<usize>> {
        let p = u64_(&self.sys, at)?;
        Ok((GFX..GFX + self.gfx.len() as u64).contains(&p).then(|| (p - GFX) as usize))
    }
}
struct Buffer {
    count: u32,
    data: usize,
}
fn buffer(r: &Res, at: usize) -> R<Buffer> {
    Ok(Buffer { count: u32_(&r.sys, at + 8)?, data: r.gp(at + 24)?.ok_or("a buffer without data")? })
}
struct Geometry {
    at: usize,
    vb_at: usize,
    vb: Buffer,
    format: usize,
    desc: usize,
    ib_at: usize,
    ib: Buffer,
    slots: Vec<(usize, u32, u8, u8)>, // (part, offset, size, encoding)
}
fn geometry(r: &Res, at: usize) -> R<Geometry> {
    let vb_at = r.sp_req(at + 8, "vertex buffer")?;
    let vb = buffer(r, vb_at)?;
    let format = r.sp_req(vb_at + 64, "vertex format")?;
    let desc = r.sp_req(at + 64, "index descriptor")?;
    let ib_at = r.sp_req(desc, "index buffer")?;
    let ib = buffer(r, ib_at)?;
    let mut slots = Vec::new();
    for s in 0..SLOTS {
        let off = u32_(&r.sys, format + s * 4)?;
        let size = byte(&r.sys, format + 0xD0 + s)?;
        let enc = byte(&r.sys, format + 0x104 + s)?;
        if size != 0 {
            slots.push((s, off, size, enc));
        }
    }
    Ok(Geometry { at, vb_at, vb, format, desc, ib_at, ib, slots })
}
struct Model {
    at: usize,
    geometries: Vec<Geometry>,
    shaders: Vec<u16>,
}
fn model(r: &Res, at: usize) -> R<Model> {
    let n = u16_(&r.sys, at + 16)? as usize;
    if n == 0 || n > 64 {
        return Err(format!("a donor model with {n} geometries"));
    }
    let gl = r.sp_req(at + 8, "geometry list")?;
    let mut geometries = Vec::new();
    for i in 0..n {
        geometries.push(geometry(r, r.sp_req(gl + i * 8, "geometry")?)?);
    }
    let shaders = match r.sp(at + 32)? {
        Some(sl) => (0..n).map(|i| u16_(&r.sys, sl + i * 2)).collect::<R<_>>()?,
        None => vec![0; n],
    };
    Ok(Model { at, geometries, shaders })
}
pub struct Drawable {
    lods: Vec<Option<Vec<Model>>>,
    pub shader_names: Vec<u32>,
}
fn drawable(r: &Res) -> R<Drawable> {
    let mut lods = Vec::new();
    for lod in 0..4 {
        match r.sp(80 + lod * 8)? {
            None => lods.push(None),
            Some(lp) => {
                let n = u16_(&r.sys, lp + 8)? as usize;
                if n > 16 {
                    return Err(format!("a donor level of detail with {n} models"));
                }
                let ml = r.sp_req(lp, "model list")?;
                let mut models = Vec::new();
                for i in 0..n {
                    models.push(model(r, r.sp_req(ml + i * 8, "model")?)?);
                }
                lods.push(Some(models));
            }
        }
    }
    let group = r.sp_req(16, "shader group")?;
    let count = u16_(&r.sys, group + 24)? as usize;
    let shader_names = match r.sp(group + 16)? {
        Some(sh) => (0..count).map(|i| r.sp_req(sh + i * 8, "shader").and_then(|s| u32_(&r.sys, s))).collect::<R<_>>()?,
        None => Vec::new(),
    };
    Ok(Drawable { lods, shader_names })
}

// ---- vertex and index data (drawable_write.py) -----------------------------------------------------------------------
fn half_up(x: f64) -> u32 {
    let h = f16_bits(x.min(65000.0) as f32);
    if f16_value(h) < x as f32 { h as u32 + 1 } else { h as u32 }
}
fn f16_bits(v: f32) -> u16 {
    // Round to nearest even half float (as Python's struct 'e').
    let bits = v.to_bits();
    let sign = ((bits >> 16) & 0x8000) as u16;
    let exp = ((bits >> 23) & 0xFF) as i32 - 127 + 15;
    let mant = bits & 0x7F_FFFF;
    if exp >= 31 {
        return sign | 0x7C00;
    }
    if exp <= 0 {
        if exp < -10 {
            return sign;
        }
        let m = (mant | 0x80_0000) >> (1 - exp);
        let half = m >> 13;
        let rest = m & 0x1FFF;
        let r = if rest > 0x1000 || (rest == 0x1000 && half & 1 == 1) { half + 1 } else { half };
        return sign | r as u16;
    }
    let half = ((exp as u32) << 10) | (mant >> 13);
    let rest = mant & 0x1FFF;
    let r = if rest > 0x1000 || (rest == 0x1000 && half & 1 == 1) { half + 1 } else { half };
    sign | r as u16
}
fn f16_value(h: u16) -> f32 {
    let sign = if h & 0x8000 != 0 { -1.0 } else { 1.0 };
    let exp = ((h >> 10) & 0x1F) as i32;
    let mant = (h & 0x3FF) as f32;
    sign * match exp {
        0 => mant / 1024.0 * 2f32.powi(-14),
        31 => f32::INFINITY,
        e => (1.0 + mant / 1024.0) * 2f32.powi(e - 15),
    }
}

/// A unit normal as the game's 32-bit normal: 10-bit octahedral x and y, tangent bits the plainest value.
fn octahedral(n: [f32; 3]) -> u32 {
    let (mut x, mut y, z) = (n[0] as f64, n[1] as f64, n[2] as f64);
    let s = x.abs() + y.abs() + z.abs();
    let s = if s == 0.0 { 1.0 } else { s };
    x /= s;
    y /= s;
    let z = z / s;
    if z < 0.0 {
        let (ox, oy) = (x, y);
        x = (1.0 - oy.abs()) * if ox >= 0.0 { 1.0 } else { -1.0 };
        y = (1.0 - ox.abs()) * if oy >= 0.0 { 1.0 } else { -1.0 };
    }
    let ux = ((x * 0.5 + 0.5) * 1023.0).round().clamp(0.0, 1023.0) as u32;
    let uy = ((y * 0.5 + 0.5) * 1023.0).round().clamp(0.0, 1023.0) as u32;
    ux | uy << 10 | 0x800 << 20
}
fn fnv64(data: &[u8]) -> u64 {
    let mut h = 0xCBF2_9CE4_8422_2325u64;
    for b in data {
        h = (h ^ *b as u64).wrapping_mul(0x100_0000_01B3);
    }
    h
}

fn vertex_buffer(old_vb: &[u8], slots: &[(usize, u32, u8, u8)], mesh: &Mesh, colours: &HashMap<usize, Vec<u8>>) -> R<(Vec<u8>, BTreeMap<usize, u32>, u32)> {
    let n = mesh.pos.len();
    let mut order = slots.to_vec();
    order.sort_by_key(|s| s.1);
    let mut offsets = BTreeMap::new();
    let mut at = 128usize;
    for &(s, _, size, _) in &order {
        offsets.insert(s, at as u32);
        at += n * size as usize;
    }
    let mut out = vec![0u8; at];
    out[..128].copy_from_slice(old_vb.get(..128).ok_or("a donor vertex buffer shorter than its header")?);
    // positions: fixed point, the stored parts are z, y, x (24, 24, 16 bits)
    let axis = [2usize, 1, 0];
    let bits = [24u32, 24, 16];
    let mut lo = [0f32; 3];
    let mut scale = [0f32; 3];
    for k in 0..3 {
        let vals = mesh.pos.iter().map(|p| p[axis[k]]);
        let (mn, mx) = vals.fold((f32::MAX, f32::MIN), |(a, b), v| (a.min(v), b.max(v)));
        lo[k] = mn;
        scale[k] = if mx > mn { (mx - mn) / (((1u64 << bits[k]) - 1) as f32) } else { 1e-9 };
    }
    let uv_scale = match f32_(old_vb, 124)? { s if s != 0.0 && s.is_finite() => s, _ => 4.0 };
    for &(s, _, size, enc) in &order {
        let o = offsets[&s] as usize;
        let size = size as usize;
        for i in 0..n {
            let dst = o + i * size;
            if s == 0 {
                if size != 8 {
                    return Err("a position part that is not 8 bytes".into());
                }
                let mut parts = [0u64; 3];
                for k in 0..3 {
                    let max = (1u64 << bits[k]) - 1;
                    parts[k] = (((mesh.pos[i][axis[k]] - lo[k]) / scale[k]).round().max(0.0) as u64).min(max);
                }
                let q = (parts[0] & 0xFF_FFFF) << 8 | (parts[1] & 0xFF) | ((parts[1] >> 8) & 0xFFFF) << 32 | (parts[2] & 0xFFFF) << 48;
                out[dst..dst + 8].copy_from_slice(&q.to_le_bytes());
            } else if s == 4 && size == 4 {
                out[dst..dst + 4].copy_from_slice(&octahedral(mesh.nrm[i]).to_le_bytes());
            } else if s == 29 && colours.contains_key(&s) {
                out[dst..dst + size].copy_from_slice(&colours[&s][..size]);
            } else if size == 4 && enc == 28 {
                let c = colours.get(&s).map(|v| v.as_slice()).unwrap_or(&COLOUR);
                out[dst..dst + 4].copy_from_slice(&c[..4]);
            } else if enc == 16 && size == 8 {
                out[dst..dst + 4].copy_from_slice(&mesh.uv[i][0].to_le_bytes());
                out[dst + 4..dst + 8].copy_from_slice(&mesh.uv[i][1].to_le_bytes());
            } else if enc == 38 && size == 4 {
                for (k, c) in mesh.uv[i].iter().enumerate() {
                    let v = ((c / uv_scale * 32767.0).round() as i32).clamp(-32767, 32767) as i16;
                    out[dst + k * 2..dst + k * 2 + 2].copy_from_slice(&v.to_le_bytes());
                }
            } else {
                return Err(format!("the donor's vertex part {s} (size {size}, encoding {enc}) is not one SixM can write"));
            }
        }
    }
    // The per-part table at the start: old offset << 7 | kind.
    let old_offset: HashMap<u32, usize> = slots.iter().map(|&(s, off, _, _)| (off, s)).collect();
    for w_at in (0..92).step_by(4) {
        let w = u32_(old_vb, w_at)?;
        if w == 0 {
            continue;
        }
        let s = *old_offset.get(&(w >> 7)).ok_or_else(|| format!("vertex header word {w:#x} names no part"))?;
        put(&mut out, w_at, &(offsets[&s] << 7 | (w & 0x7F)).to_le_bytes())?;
    }
    for k in 0..3 {
        put(&mut out, 96 + k * 4, &lo[k].to_le_bytes())?;
        put(&mut out, 112 + k * 4, &scale[k].to_le_bytes())?;
    }
    put(&mut out, 108, &0u32.to_le_bytes())?;
    let vwords = slots.iter().map(|s| s.2 as u32).sum::<u32>() / 4;
    Ok((out, offsets, vwords))
}

fn index_buffer(mesh: &Mesh) -> R<(Vec<u8>, u32, u32, u32)> {
    let mut clusters: Vec<(Vec<u32>, Vec<[u32; 3]>)> = Vec::new();
    let (mut refs, mut local, mut tris): (Vec<u32>, HashMap<u32, u32>, Vec<[u32; 3]>) = (Vec::new(), HashMap::new(), Vec::new());
    for t in &mesh.tris {
        let new: BTreeSet<u32> = t.iter().copied().filter(|v| !local.contains_key(v)).collect();
        if !tris.is_empty() && (tris.len() >= CLUSTER_TRIS || refs.len() + new.len() > CLUSTER_VERTS) {
            clusters.push((std::mem::take(&mut refs), std::mem::take(&mut tris)));
            local.clear();
        }
        let mut lt = [0u32; 3];
        for (k, v) in t.iter().enumerate() {
            let id = *local.entry(*v).or_insert_with(|| {
                refs.push(*v);
                (refs.len() - 1) as u32
            });
            lt[k] = id;
        }
        tris.push(lt);
    }
    if !tris.is_empty() {
        clusters.push((refs, tris));
    }
    if clusters.len() >= 2048 {
        return Err("too many clusters for one geometry (simplify the model)".into());
    }
    let all_tris: usize = clusters.iter().map(|c| c.1.len()).sum();
    let all_refs: usize = clusters.iter().map(|c| c.0.len()).sum();
    let mut data = Vec::new();
    data.extend((0x8000_0000u32 | clusters.len() as u32).to_le_bytes());
    data.extend((all_tris as u32).to_le_bytes());
    data.extend((all_refs as u32).to_le_bytes());
    let (mut table, mut tri_words, mut ref_words) = (Vec::new(), Vec::new(), Vec::new());
    let (mut first_ref, mut first_tri) = (0usize, 0usize);
    for (ci, (cr, ct)) in clusters.iter().enumerate() {
        let pts: Vec<[f64; 3]> = cr.iter().map(|&v| mesh.pos[v as usize].map(|x| x as f64)).collect();
        let mut lo = [f64::MAX; 3];
        let mut hi = [f64::MIN; 3];
        for p in &pts {
            for k in 0..3 {
                lo[k] = lo[k].min(p[k]);
                hi[k] = hi[k].max(p[k]);
            }
        }
        let cell: [i64; 3] = std::array::from_fn(|k| ((lo[k] + hi[k]) / 2.0 * CELL).floor() as i64);
        let mid: [f64; 3] = std::array::from_fn(|k| (cell[k] as f64 + 0.5) / CELL);
        let radius = pts.iter().map(|p| ((p[0] - mid[0]).powi(2) + (p[1] - mid[1]).powi(2) + (p[2] - mid[2]).powi(2)).sqrt()).fold(0.0, f64::max)
            + 3f64.sqrt() / 2.0 / CELL;
        if !cell.iter().all(|c| (-2048..=2047).contains(c)) {
            return Err(format!("a part of the model is too far from its origin: within {} m only", 2048.0 / CELL));
        }
        let stored: [u32; 3] = std::array::from_fn(|k| ((cell[k] + 2048) & 0xFFF) as u32);
        let counts = (cr.len() as u32 - 1) | (ct.len() as u32 - 1) << 7 | half_up(radius) << 16;
        if first_ref > 0xFFFF || first_tri > 0xFFFF {
            return Err("geometry too big for one index buffer".into());
        }
        for w in [counts, first_ref as u32 | (first_tri as u32) << 16, stored[0] | stored[1] << 12, stored[2]] {
            table.extend(w.to_le_bytes());
        }
        for t in ct {
            tri_words.extend((t[0] | t[1] << 7 | t[2] << 14 | (ci as u32) << 21).to_le_bytes());
        }
        for v in cr {
            if *v > 0xFFFF {
                return Err("a part with more than 65536 vertices".into());
            }
            ref_words.extend((*v as u16).to_le_bytes());
        }
        first_ref += cr.len();
        first_tri += ct.len();
    }
    data.extend(table);
    data.extend(tri_words);
    data.extend(ref_words);
    // Whole 16-byte rows, as the game's own index buffers (OpenRAGE's measured meshlet rule); VISE padded to 4.
    data.resize(data.len().div_ceil(16) * 16, 0);
    Ok((data, clusters.len() as u32, all_tris as u32, all_refs as u32))
}

/// One triangle of no size inside `mesh`: a geometry that draws nothing.
fn nothing_at(mesh: &Mesh) -> Mesh {
    let (lo, hi) = mesh.bounds();
    let c: [f32; 3] = std::array::from_fn(|k| (lo[k] + hi[k]) / 2.0);
    let uv = mesh.uv.first().copied().unwrap_or([0.0, 0.0]);
    Mesh { pos: vec![c; 3], nrm: vec![[0.0, 1.0, 0.0]; 3], uv: vec![uv; 3], tris: vec![[0, 1, 2]] }
}

fn write_box(sys: &mut [u8], at: usize, lo: [f32; 3], hi: [f32; 3]) -> R<()> {
    for (k, v) in [lo[0], lo[1], lo[2], lo[0], hi[0], hi[1], hi[2], hi[0]].iter().enumerate() {
        put(sys, at + k * 4, &v.to_le_bytes())?;
    }
    Ok(())
}

/// The boxes the game asks whether a geometry is in sight: one of 80 bytes for each geometry, nearest level first (least and
/// greatest corner, then the three axes they are measured along), in the list at +0x40 of what the drawable's +0xB0 points to.
/// Left as the donor's they are a few centimetres at the origin, and an 8 m slab was gone when its middle was behind the
/// camera (12-27). None: a donor without the list, or with another number of them.
fn sight_boxes(r: &Res, geometries: usize) -> R<Option<usize>> {
    let Some(at) = r.sp(0xB0)? else { return Ok(None) };
    if u16_(&r.sys, at + 0x48)? as usize != geometries {
        return Ok(None);
    }
    r.sp(at + 0x40)
}
/// The drawable's own collision bound (+0xC8): sphere and box of the whole. The game asks these, not the drawable's or the
/// archetype's, whether an object is in the picture. Left as the donor's few centimetres, a wall or a floor was gone as soon
/// as its origin left the picture (12-27). The collision mesh itself stays the donor's: who uses our models carries nothing on them.
fn write_bound(r: &Res, sys: &mut [u8], lo: [f32; 3], hi: [f32; 3], centre: [f32; 3], radius: f32) -> R<()> {
    let Some(at) = r.sp(0xC8)? else { return Ok(()) };
    let f = |o: usize| f32_(&r.sys, at + o);
    // Only where the fields are what they are taken for: a box round its middle, no wider than its sphere.
    let mut fits = f(0x14)? > 0.0;
    for k in (0..3).map(|k| k * 4) {
        let (max, min, mid) = (f(0x20 + k)?, f(0x30 + k)?, f(0x40 + k)?);
        fits &= min < max && (mid - (min + max) / 2.0).abs() <= (max - min) * 0.01 && max - min <= f(0x14)? * 2.2;
    }
    if !fits {
        return Ok(()); // another kind of bound: the model is still drawn, only gone at the edges of the picture
    }
    put(sys, at + 0x14, &radius.to_le_bytes())?;
    for k in 0..3 {
        put(sys, at + 0x20 + k * 4, &hi[k].to_le_bytes())?;
        put(sys, at + 0x30 + k * 4, &lo[k].to_le_bytes())?;
        put(sys, at + 0x40 + k * 4, &centre[k].to_le_bytes())?;
    }
    Ok(())
}
fn write_sight(sys: &mut [u8], at: usize, lo: [f32; 3], hi: [f32; 3]) -> R<()> {
    for (row, v) in [lo, hi, [1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]].iter().enumerate() {
        for (k, x) in [v[0], v[1], v[2], 0.0].iter().enumerate() {
            put(sys, at + row * 16 + k * 4, &x.to_le_bytes())?;
        }
    }
    Ok(())
}

/// Which geometry of a donor model draws each part (VISE place): the geometry the donor drew with the part's shader,
/// else a free one drawn with a shader of the same name; never a geometry of another shader (the drawable keeps
/// per-geometry numbers at +0xB0 that are not rewritten).
fn place(parts: &Lod, shaders: &[u16], names: &[u32]) -> R<BTreeMap<usize, (u16, Mesh)>> {
    let mut free: Vec<usize> = (0..shaders.len()).collect();
    let mut placed = BTreeMap::new();
    let mut rest = Vec::new();
    for (shader, mesh) in parts {
        match free.iter().position(|&g| shaders[g] == *shader) {
            Some(i) => {
                let g = free.remove(i);
                placed.insert(g, (*shader, mesh.clone()));
            }
            None => rest.push((*shader, mesh.clone())),
        }
    }
    for (shader, mesh) in rest {
        let name = *names.get(shader as usize).ok_or_else(|| format!("the donor has no shader {shader} (it has {})", names.len()))?;
        let i = free
            .iter()
            .position(|&g| names.get(shaders[g] as usize) == Some(&name))
            .ok_or_else(|| format!("the donor has no geometry left drawn with a shader like {shader}: use another material slot"))?;
        let g = free.remove(i);
        placed.insert(g, (shader, mesh));
    }
    Ok(placed)
}

/// The donor drawable (`sys` + `gfx` sections) with new meshes, one entry per level of detail (nearest first; the last
/// serves the rest), and its LOD distances. Returns the new sections.
pub fn transplant(sys_in: &[u8], gfx_in: &[u8], lods: &[Lod], lod_dist: &[f32]) -> R<(Vec<u8>, Vec<u8>)> {
    if lods.is_empty() || lods.iter().any(|l| l.is_empty()) {
        return Err("no mesh".into());
    }
    let r = Res { sys: sys_in.to_vec(), gfx: gfx_in.to_vec() };
    let dr = drawable(&r)?;
    let mut sys = r.sys.clone();
    let mut new_blob: HashMap<usize, Vec<u8>> = HashMap::new();
    let mut old_len: HashMap<usize, usize> = HashMap::new();
    let mut formats: HashMap<usize, (usize, BTreeMap<usize, u32>)> = HashMap::new();
    let all: usize = dr.lods.iter().flatten().flatten().map(|m| m.geometries.len()).sum();
    let sight = sight_boxes(&r, all)?;
    let mut nth = 0;
    for (li, lod) in dr.lods.iter().enumerate() {
        let Some(models) = lod else { continue };
        let parts = &lods[li.min(lods.len() - 1)];
        for (mi, m) in models.iter().enumerate() {
            let placed = if mi == 0 { place(parts, &m.shaders, &dr.shader_names)? } else { BTreeMap::new() };
            let mut boxes = Vec::new();
            for (gi, g) in m.geometries.iter().enumerate() {
                let (part_shader, mesh) = match placed.get(&gi) {
                    Some((s, mesh)) => (Some(*s), mesh.clone()),
                    None => (None, nothing_at(&parts[0].1)),
                };
                let old_vb = r.gfx.get(g.vb.data..g.vb.data + 128).ok_or("a donor vertex buffer past the graphics")?;
                let mut colours = HashMap::new();
                for &(s, off, size, enc) in &g.slots {
                    if (enc == 28 && size == 4) || s == 29 {
                        let at = g.vb.data + off as usize;
                        colours.insert(s, r.gfx.get(at..at + size as usize).ok_or("a donor vertex part past the graphics")?.to_vec());
                    }
                }
                let (vb, offsets, vwords) = vertex_buffer(old_vb, &g.slots, &mesh, &colours)?;
                let (ib, nc, tris, refs) = index_buffer(&mesh)?;
                if let Some(f) = formats.get(&g.format) {
                    if *f != (mesh.pos.len(), offsets.clone()) {
                        return Err("two geometries share a vertex format but not a vertex count".into());
                    }
                }
                formats.insert(g.format, (mesh.pos.len(), offsets.clone()));
                for (s, off) in &offsets {
                    put(&mut sys, g.format + s * 4, &off.to_le_bytes())?;
                }
                let old_flags = u32_(&sys, g.format + 0x138)?;
                put(&mut sys, g.format + 0x138, &((mesh.pos.len() as u32) << 10 | vwords << 4 | (old_flags & 0xF)).to_le_bytes())?;
                put(&mut sys, g.vb_at + 8, &((vb.len() / 4) as u32).to_le_bytes())?;
                put(&mut sys, g.ib_at + 8, &((ib.len() / 4) as u32).to_le_bytes())?;
                put(&mut sys, g.desc + 8, &(nc | tris << 16).to_le_bytes())?;
                put(&mut sys, g.desc + 12, &(refs << 8).to_le_bytes())?;
                let mut both = vb.clone();
                both.extend(&ib);
                put(&mut sys, g.at + 48, &(fnv64(&both) & !0xFF).to_le_bytes())?;
                old_len.insert(g.vb.data, g.vb.count as usize * 4);
                old_len.insert(g.ib.data, g.ib.count as usize * 4);
                for (old, new) in [(g.vb.data, vb), (g.ib.data, ib)] {
                    if let Some(prev) = new_blob.get(&old) {
                        if *prev != new {
                            return Err("two geometries share a buffer".into());
                        }
                    }
                    new_blob.insert(old, new);
                }
                let (lo, hi) = mesh.bounds();
                boxes.push((lo, hi));
                if let Some(list) = sight {
                    write_sight(&mut sys, list + nth * 80, lo, hi)?;
                }
                nth += 1;
                if let Some(s) = part_shader {
                    let sl = r.sp_req(m.at + 32, "shader list")?;
                    put(&mut sys, sl + gi * 2, &s.to_le_bytes())?;
                }
            }
            if let Some(ball) = r.sp(m.at + 24)? {
                let lo: [f32; 3] = std::array::from_fn(|k| boxes.iter().map(|b| b.0[k]).fold(f32::MAX, f32::min));
                let hi: [f32; 3] = std::array::from_fn(|k| boxes.iter().map(|b| b.1[k]).fold(f32::MIN, f32::max));
                write_box(&mut sys, ball, lo, hi)?;
                for (gi, (blo, bhi)) in boxes.iter().enumerate() {
                    write_box(&mut sys, ball + 32 * (gi + 1), *blo, *bhi)?;
                }
            }
        }
    }
    // The drawable's sphere and box, from the nearest level of detail.
    let points: Vec<[f32; 3]> = lods[0].iter().flat_map(|(_, m)| m.pos.iter().copied()).collect();
    let lo: [f32; 3] = std::array::from_fn(|k| points.iter().map(|p| p[k]).fold(f32::MAX, f32::min));
    let hi: [f32; 3] = std::array::from_fn(|k| points.iter().map(|p| p[k]).fold(f32::MIN, f32::max));
    let centre: [f32; 3] = std::array::from_fn(|k| (lo[k] + hi[k]) / 2.0);
    let radius = points.iter().map(|p| ((p[0] - centre[0]).powi(2) + (p[1] - centre[1]).powi(2) + (p[2] - centre[2]).powi(2)).sqrt()).fold(0.0, f32::max);
    for (k, v) in [centre[0], centre[1], centre[2], radius, lo[0], lo[1], lo[2]].iter().enumerate() {
        put(&mut sys, 32 + k * 4, &v.to_le_bytes())?;
    }
    for k in 0..3 {
        put(&mut sys, 64 + k * 4, &hi[k].to_le_bytes())?;
    }
    write_bound(&r, &mut sys, lo, hi, centre, radius)?;
    if lod_dist.len() > 4 {
        return Err("a drawable has four level-of-detail distances".into());
    }
    // Every used slot gets a distance that does not fall: the mesh's own, then its last one for the levels it does
    // not have (they draw that mesh too); the farthest used slot keeps the donor's when that is farther.
    if !lod_dist.is_empty() {
        let used: Vec<usize> = (0..4).filter(|&k| u32_(&sys, 112 + 4 * k).map(|w| w != 0).unwrap_or(false)).collect();
        for (i, &k) in used.iter().enumerate() {
            let mut d = lod_dist[i.min(lod_dist.len() - 1)];
            if i + 1 == used.len() {
                d = d.max(f32_(&sys, 112 + 4 * k)?);
            }
            put(&mut sys, 112 + 4 * k, &d.to_le_bytes())?;
        }
    }
    // Lay the graphics section out again: every pointer target in order, replaced buffers swapped in, 256-aligned.
    let ptrs: Vec<usize> = (0..sys.len().saturating_sub(7)).step_by(8).filter(|&o| {
        let p = u64::from_le_bytes(sys[o..o + 8].try_into().unwrap());
        (GFX..GFX + r.gfx.len() as u64).contains(&p)
    }).collect();
    let targets: BTreeSet<usize> = ptrs.iter().map(|&o| (u64::from_le_bytes(sys[o..o + 8].try_into().unwrap()) - GFX) as usize).collect();
    let targets: Vec<usize> = targets.into_iter().collect();
    for &t in &targets {
        for (&old, &len) in &old_len {
            if old < t && t < old + len {
                return Err(format!("a pointer leads into the middle of a buffer at {t:#x}"));
            }
        }
    }
    let mut gfx = Vec::new();
    let mut moved = HashMap::new();
    for (k, &t) in targets.iter().enumerate() {
        gfx.resize(gfx.len().div_ceil(256) * 256, 0);
        moved.insert(t, gfx.len());
        match new_blob.get(&t) {
            Some(b) => gfx.extend(b),
            None => {
                let end = targets.get(k + 1).copied().unwrap_or(r.gfx.len());
                gfx.extend(&r.gfx[t..end]);
            }
        }
    }
    for &o in &ptrs {
        let old = (u64::from_le_bytes(sys[o..o + 8].try_into().unwrap()) - GFX) as usize;
        sys[o..o + 8].copy_from_slice(&(GFX + moved[&old] as u64).to_le_bytes());
    }
    Ok((sys, gfx))
}

/// Shader count of a donor drawable (for refusing a .sxm whose material slots it does not have).
pub fn donor_shaders(sys: &[u8], gfx: &[u8]) -> R<usize> {
    let r = Res { sys: sys.to_vec(), gfx: gfx.to_vec() };
    Ok(drawable(&r)?.shader_names.len())
}

// ---- archetype files (map_types.py make) -----------------------------------------------------------------------------
const GTA6_TAG: &[u8] = b"0DRP\x7a\0\0\0";
const BLOCK_MASK: u64 = (1 << 20) - 1;
const OFFSET_MASK: u64 = (1 << 36) - 1;
const POINTER_BLOCK_TYPE: u32 = 7;

/// joaat as meta names hash it (as written, no lower-casing).
pub fn meta_hash(t: &str) -> u32 {
    let mut h: u32 = 0;
    for c in t.bytes() {
        h = h.wrapping_add(c as u32);
        h = h.wrapping_add(h << 10);
        h ^= h >> 6;
    }
    h = h.wrapping_add(h << 3);
    h ^= h >> 11;
    h.wrapping_add(h << 15)
}
/// joaat of the lower-cased name (model names).
pub fn joaat(t: &str) -> u32 { meta_hash(&t.to_ascii_lowercase()) }

struct Meta {
    s: Vec<u8>,
    root_block: u64,
    structs: HashMap<u32, (u32, HashMap<u32, i32>)>,
    blocks: Vec<(u32, u32, usize)>,
}
impl Meta {
    fn new(data: &[u8]) -> R<Self> {
        if data.get(0x10..0x18) != Some(GTA6_TAG) {
            return Err("not a GTA VI meta resource (no 0DRP tag at 0x10)".into());
        }
        let s = data.to_vec();
        let root_block = u64_(&s, 0x20)? & BLOCK_MASK;
        let (n_structs, n_blocks) = (u16_(&s, 0x48)? as usize, u16_(&s, 0x4C)? as usize);
        let base = |p: u64| p.checked_sub(SYS).map(|x| x as usize).ok_or("a pointer below the system section");
        let mut structs = HashMap::new();
        let sp = base(u64_(&s, 0x28)?)?;
        for i in 0..n_structs {
            let a = sp + i * 32;
            let ep = base(u64_(&s, a + 0x10)?)?;
            let count = u16_(&s, a + 0x1E)? as usize;
            let mut fields = HashMap::new();
            for e in 0..count {
                let q = ep + e * 16;
                let name = u32_(&s, q)?;
                if name != 0x100 {
                    fields.insert(name, i32::from_le_bytes(rd(&s, q + 4)?));
                }
            }
            structs.insert(u32_(&s, a)?, (u32_(&s, a + 0x18)?, fields));
        }
        let bp = base(u64_(&s, 0x38)?)?;
        let mut blocks = Vec::new();
        for i in 0..n_blocks {
            let a = bp + i * 16;
            blocks.push((u32_(&s, a)?, u32_(&s, a + 4)?, base(u64_(&s, a + 8)?)?));
        }
        Ok(Meta { s, root_block, structs, blocks })
    }
    fn field(&self, st: &str, f: &str) -> R<usize> {
        let (_, fields) = self.structs.get(&meta_hash(st)).ok_or_else(|| format!("no {st} in the archetype file"))?;
        let o = *fields.get(&meta_hash(f)).ok_or_else(|| format!("no {st}.{f}"))?;
        usize::try_from(o).map_err(|_| format!("{st}.{f} at a negative offset"))
    }
    fn at(&self, packed: u64, size: usize) -> R<usize> {
        let (block, offset) = ((packed & BLOCK_MASK) as usize, ((packed >> 20) & OFFSET_MASK) as usize);
        if block == 0 || block > self.blocks.len() {
            return Err(format!("pointer {packed:#x} names block {block}"));
        }
        let (_, length, at) = self.blocks[block - 1];
        if offset + size > length as usize || at + offset + size > self.s.len() {
            return Err(format!("pointer {packed:#x} past block {block}"));
        }
        Ok(at + offset)
    }
}

/// The new archetype's own box and how far away it is drawn (left out: the donor's stay).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Fit {
    pub lo: [f32; 3],
    pub hi: [f32; 3],
    pub distance: f32,
}
impl Fit {
    /// The box of the nearest level, `margin` metres larger all round.
    pub fn of(lod: &Lod, margin: f32, distance: f32) -> Fit {
        let boxes: Vec<_> = lod.iter().map(|(_, m)| m.bounds()).collect();
        Fit {
            lo: std::array::from_fn(|k| boxes.iter().map(|b| b.0[k]).fold(f32::MAX, f32::min) - margin),
            hi: std::array::from_fn(|k| boxes.iter().map(|b| b.1[k]).fold(f32::MIN, f32::max) + margin),
            distance,
        }
    }
}

/// An archetype file that lists one archetype: the donor model's, renamed `new_model` (VISE map_types.make).
pub fn map_types_make(donor: &[u8], donor_model: &str, new_model: &str, fit: Option<Fit>, key64: fn(&str) -> u64) -> R<Vec<u8>> {
    let mut m = Meta::new(donor)?;
    if m.root_block == 0 || m.root_block as usize > m.blocks.len() {
        return Err("the root names no block".into());
    }
    if m.blocks[m.root_block as usize - 1].0 != meta_hash("CMapTypes") {
        return Err("the root block is not CMapTypes".into());
    }
    let field = m.field("CMapTypes", "archetypes")?;
    let arr = m.at(u64_(&m.s, 0x20)?, field + 16)? + field;
    let (items_ptr, count) = (u64_(&m.s, arr)?, u16_(&m.s, arr + 8)? as usize);
    if count == 0 {
        return Err("the archetype file lists no archetypes".into());
    }
    let list_block = (items_ptr & BLOCK_MASK) as usize;
    if list_block == 0 || list_block > m.blocks.len() || m.blocks[list_block - 1].0 != POINTER_BLOCK_TYPE {
        return Err("the archetype list is not a pointer block".into());
    }
    let items = m.at(items_ptr, count * 8)?;
    let f_name = m.field("CBaseArchetypeDef", "name")?;
    let want = joaat(donor_model);
    let mut found = None;
    for k in 0..count {
        let p = u64_(&m.s, items + k * 8)?;
        if u32_(&m.s, m.at(p, f_name + 4)? + f_name)? == want {
            found = Some(p);
            break;
        }
    }
    let p = found.ok_or_else(|| format!("{donor_model} is not among the {count} archetypes"))?;
    put(&mut m.s, items, &p.to_le_bytes())?;  // the list: just this archetype
    put(&mut m.s, arr + 8, &[1, 0, 1, 0])?;
    // Rename it (VISE _rename): the two 64-bit name fields, name, assetName, guid and id.
    let at = m.at(p, 64)?;
    let (h64, old64) = (key64(new_model), key64(donor_model));
    for off in [8usize, 32] {
        if u64_(&m.s, at + off)? != old64 {
            return Err(format!("the archetype's field at +{off} is not the donor model's key"));
        }
        put(&mut m.s, at + off, &h64.to_le_bytes())?;
    }
    put(&mut m.s, at + f_name, &joaat(new_model).to_le_bytes())?;
    let f_asset = m.field("CBaseArchetypeDef", "assetName")?;
    if u32_(&m.s, at + f_asset)? != want {
        return Err("the archetype's assetName is not the donor's".into());
    }
    put(&mut m.s, at + f_asset, &joaat(new_model).to_le_bytes())?;
    let guid = key64(&format!("sixm-addon:{new_model}"));
    let (f_guid, f_id) = (m.field("CBaseArchetypeDef", "guid")?, m.field("CBaseArchetypeDef", "id")?);
    put(&mut m.s, at + f_guid, &guid.to_le_bytes())?;
    put(&mut m.s, at + f_id, &guid.to_le_bytes())?;
    if let Some(fit) = fit {
        let (lo, hi) = (fit.lo, fit.hi);
        let centre: [f32; 3] = std::array::from_fn(|k| (lo[k] + hi[k]) / 2.0);
        let radius = (0..3).map(|k| (hi[k] - centre[k]).powi(2)).sum::<f32>().sqrt();
        for (name, v) in [("bbMin", lo), ("bbMax", hi), ("bsCentre", centre)] {
            let f = at + m.field("CBaseArchetypeDef", name)?;
            for k in 0..3 {
                put(&mut m.s, f + 4 * k, &v[k].to_le_bytes())?;
            }
        }
        for (name, v) in [("bsRadius", radius), ("lodDist", fit.distance)] {
            let f = at + m.field("CBaseArchetypeDef", name)?;
            put(&mut m.s, f, &v.to_le_bytes())?;
        }
    }
    Ok(m.s)
}

// ---- .sxm (shared/sxm.hpp), read again here ---------------------------------------------------------------------------
/// The levels of detail of a .sxm (each a list of (material slot, mesh)) and their distances. Every rule of
/// shared/sxm.hpp's checkSxm is checked again.
pub fn read_sxm(d: &[u8]) -> R<(Vec<Lod>, Vec<f32>)> {
    if d.len() > 8 << 20 || d.get(0..4) != Some(b"SXM1") || u16_(d, 4)? != 1 || u16_(d, 6)? != 0 {
        return Err("not a SixM mesh (SXM1 version 1)".into());
    }
    let mut at = 8;
    let f = |at: &mut usize| -> R<f32> {
        let v = f32_(d, *at)?;
        *at += 4;
        if !v.is_finite() { Err("a number that is not finite".into()) } else { Ok(v) }
    };
    let mut bmin = [0f32; 3];
    let mut bmax = [0f32; 3];
    for k in 0..3 { bmin[k] = f(&mut at)?; }
    for k in 0..3 { bmax[k] = f(&mut at)?; }
    if (0..3).any(|k| bmin[k] > bmax[k] || bmin[k].abs() > 1000.0 || bmax[k].abs() > 1000.0) {
        return Err("bounds outside 1 km".into());
    }
    let (lods, materials) = (byte(d, at)? as usize, byte(d, at + 1)? as usize);
    if u16_(d, at + 2)? != 0 || !(1..=8).contains(&lods) || !(1..=64).contains(&materials) {
        return Err("1 to 8 levels of detail and 1 to 64 materials".into());
    }
    at += 4;
    for _ in 0..materials {
        let len = byte(d, at)? as usize;
        let name = d.get(at + 1..at + 1 + len).ok_or("a material name cut off")?;
        if !(1..=63).contains(&len) || !name.iter().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || *c == b'_') {
            return Err("material names are 1-63 of a-z 0-9 _".into());
        }
        at += 1 + len;
    }
    let mut out = Vec::new();
    let mut dist = Vec::new();
    let mut last = 0f32;
    let mut total = 0usize;
    for _ in 0..lods {
        let distance = f(&mut at)?;
        if distance <= last || distance > 5000.0 {
            return Err("level-of-detail distances rise, up to 5000 m".into());
        }
        last = distance;
        dist.push(distance);
        let parts = u16_(d, at)? as usize;
        if u16_(d, at + 2)? != 0 || !(1..=64).contains(&parts) {
            return Err("1 to 64 parts".into());
        }
        at += 4;
        let mut lod = Vec::new();
        for _ in 0..parts {
            let (material, attributes) = (byte(d, at)?, byte(d, at + 1)?);
            let (vc, ic) = (u32_(d, at + 4)? as usize, u32_(d, at + 8)? as usize);
            if u16_(d, at + 2)? != 0 || material as usize >= materials || attributes & !15 != 0 || !(3..=65535).contains(&vc)
                || !(3..=196605).contains(&ic) || ic % 3 != 0 {
                return Err("an invalid part".into());
            }
            total += vc;
            if total > 524_288 {
                return Err("more than 524288 vertices".into());
            }
            at += 12;
            let mut mesh = Mesh::default();
            for _ in 0..vc {
                let p = [f(&mut at)?, f(&mut at)?, f(&mut at)?];
                if (0..3).any(|k| p[k] < bmin[k] - 0.01 || p[k] > bmax[k] + 0.01) {
                    return Err("a vertex outside the bounds".into());
                }
                mesh.pos.push(p);
            }
            if attributes & 1 != 0 {
                for _ in 0..vc {
                    let n = [f(&mut at)?, f(&mut at)?, f(&mut at)?];
                    let len2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
                    if !(0.25..=2.25).contains(&len2) {
                        return Err("a normal that is not of unit length".into());
                    }
                    mesh.nrm.push(n);
                }
            } else {
                mesh.nrm = vec![[0.0, 0.0, 1.0]; vc];
            }
            for set in [2u8, 4] {
                if attributes & set != 0 {
                    for _ in 0..vc {
                        let uv = [f(&mut at)?, f(&mut at)?];
                        if uv[0].abs() > 64.0 || uv[1].abs() > 64.0 {
                            return Err("texture coordinates outside -64..64".into());
                        }
                        if set == 2 {
                            mesh.uv.push(uv);
                        }
                    }
                }
            }
            if mesh.uv.is_empty() {
                mesh.uv = vec![[0.0, 0.0]; vc];
            }
            if attributes & 8 != 0 {
                at += vc * 4;  // vertex colours: the donor's own are kept
            }
            for t in 0..ic / 3 {
                let mut tri = [0u32; 3];
                for k in 0..3 {
                    let i = u16_(d, at + (t * 3 + k) * 2)? as usize;
                    if i >= vc {
                        return Err("an index past the part's vertices".into());
                    }
                    tri[k] = i as u32;
                }
                mesh.tris.push(tri);
            }
            at += ic * 2;
            let pad = (4 - at % 4) % 4;
            if d.get(at..at + pad).ok_or("cut off in padding")?.iter().any(|b| *b != 0) {
                return Err("padding is not zero".into());
            }
            at += pad;
            lod.push((material as u16, mesh));
        }
        out.push(lod);
    }
    if at != d.len() {
        return Err("bytes after the last part".into());
    }
    Ok((out, dist))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn half_floats_round_up() {
        assert_eq!(f16_value(f16_bits(1.0)), 1.0);
        assert!(f16_value(half_up(0.1234) as u16) >= 0.1234);
        assert!(f16_value(half_up(3.3) as u16) >= 3.3);
    }

    #[test]
    fn octahedral_axes() {
        assert_eq!(octahedral([0.0, 0.0, 1.0]) & 0xFFFFF, 512 | 512 << 10);
        assert_eq!(octahedral([1.0, 0.0, 0.0]) & 0x3FF, 1023);
    }

    #[test]
    fn clusters_hold_128() {
        let mut m = Mesh::default();
        for i in 0..300u32 {
            m.pos.push([i as f32 * 0.01, 0.0, 0.0]);
            m.nrm.push([0.0, 0.0, 1.0]);
            m.uv.push([0.0, 0.0]);
        }
        for i in 0..298u32 {
            m.tris.push([i, i + 1, i + 2]);
        }
        let (data, clusters, tris, _) = index_buffer(&m).unwrap();
        assert_eq!(tris, 298);
        assert!(clusters >= 3);
        assert_eq!(data.len() % 4, 0);
    }

    #[test]
    fn fit_holds_every_material() {
        let part = |x: f32| Mesh { pos: vec![[x, -1.0, 0.5], [x + 1.0, 2.0, 0.75]], ..Mesh::default() };
        let fit = Fit::of(&vec![(0, part(-3.0)), (1, part(4.0))], 0.5, 300.0);
        assert_eq!((fit.lo, fit.hi, fit.distance), ([-3.5, -1.5, 0.0], [5.5, 2.5, 1.25], 300.0));
    }

    #[test]
    fn meta_names() {
        assert_eq!(meta_hash("CMapTypes"), meta_hash("CMapTypes"));
        assert_eq!(joaat("ABC"), meta_hash("abc"));
    }
}
