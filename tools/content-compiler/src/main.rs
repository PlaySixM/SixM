//! sixm-compile: game files from a server's checked sources, built on the player's PC (docs/developers/STREAM_CONTENT.md).
//!
//!   sixm-compile ztd --out <dict.ztd> <texture>=<W>x<H>:<pixels.rgba> [...]
//!       a GTA VI texture dictionary (loose RSC8, as the game's raw streamer reads it) holding each texture: the RGBA
//!       pixels the SixM client decoded from a server's PNG and checked, scaled to powers of two (at most 2048 a
//!       side), mips down to a 4-pixel side, BC1 (opaque) or BC3 (alpha) UNORM as the game's own interface
//!       dictionaries hold them, tiled as the game stores them. Read back before it is written; nothing is written on
//!       any refusal.
//!   sixm-compile prop --sxm <mesh.sxm> --donor-dr <drawable> --dr-flags <v,p> --donor-model <name> --out-dir <dir>
//!                     (--name <new> --donor-typ <archetypes> --typ-flags <v,p> | --replace)
//!       a prop drawable: the donor drawable (as decoded from the player's own game: virtual then physical section; its
//!       row's two size words) with the .sxm's meshes, material slot i on the donor's shader i (VISE's transplant);
//!       with --name also an archetype file naming the new model after the donor's archetype (VISE's map_types make).
//!       Writes <dir>/<name>.zdr (and <name>.ztyp), or <dir>/<donor>.zdr with --replace.
//!       Optional: --colour <W>x<H>:<pixels.rgba> puts the picture into the drawable itself as the colour texture of
//!       shader 0 (BC1, the one-texture form OpenRAGE measured in the game's own drawables); --plain <n> gives shader 0
//!       the other textures (surface, normals, palette) of the donor's shader n, by name only; --chart <n> the same but for the palette the colours are multiplied with; --surface <key> gives
//!       it another one-value surface texture of the game (how shiny it is); --fit <metres> writes the
//!       mesh's own box into the archetype and draws it up to that far.
//!   sixm-compile donor --game <game folder> --path <archive.rpf>/<nested key>/.../<entry key> --out <file>
//!       a donor body read from the player's own game with the player's own executable's keys (or-io): the decoded
//!       resource (virtual then physical section) and its row's two size words ("ok <file> <v>,<p>"). Keys are
//!       64-bit name keys in hex.
//!   sixm-compile ztd --base <stock body> --base-words <v,p> --out <dict.ztd> <name>=<W>x<H>:<pixels.rgba> [...]
//!       the same, starting from a stock dictionary of the player's game: a texture of a name it holds is replaced at
//!       its own size, format (BC7 as BC3) and mip count; others are added; the rest are kept as they are.
//!   sixm-compile find --game <game folder> --archive <archive.rpf> --key <hex> [--depth <n>]
//!       where the entry of that name key is in one of the game's archives ("ok <archive>/<nested>/.../<entry>").
//!   sixm-compile info <file>
//!       the RSC8 header and, for a texture dictionary, its textures.
//!
//! Exit 0 and one line "ok ..." on success; exit 1 and "error: ..." otherwise. The game's formats are OpenRAGE's
//! (or-io, MIT); the loose RSC8 container follows VISE's rsc8.py (MIT): see third_party/vise and RESEARCH.md.

use or_io::authoring::{encode_texture_with_options, TextureBuildOptions};
use or_io::codec::texture::{GrcTextureFormat, RgbaImage};
use or_io::gta6::headerless::{read_dictionary, write_dictionary, DictionaryModel, Entry, ModelTexture};
use std::collections::HashMap;
use std::process::ExitCode;

mod prop;

const RSC8_MAGIC: u32 = 0x3843_5352;
const PAGE: usize = 0x1_0000;
/// The RSC8 version nibbles of a GTA VI 1.0.2.1 texture dictionary (stock rows of type 5: virtual 0, physical 3).
const ZTD_VERSION: (u32, u32) = (0, 3);
/// The largest side SixM writes; a bigger image is scaled down.
const MAX_SIDE: u32 = 2048;
const MAX_TEXTURES: usize = 256;

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let result = match args.first().map(String::as_str) {
        Some("ztd") => ztd(&args[1..]),
        Some("info") => info(&args[1..]),
        Some("prop") => prop_cmd(&args[1..]),
        Some("donor") => donor(&args[1..]),
        Some("find") => find(&args[1..]),
        _ => Err("usage: sixm-compile ztd --out <dict.ztd> <name>=<W>x<H>:<pixels.rgba> ... | prop ... | info <file>".into()),
    };
    match result {
        Ok(line) => {
            println!("ok {line}");
            ExitCode::SUCCESS
        }
        Err(e) => {
            println!("error: {e}");
            ExitCode::FAILURE
        }
    }
}

/// A loose RSC8 resource: 16-byte head, then each section, padded to 64 KiB pages when longer than one page, else to
/// 16 bytes (VISE rsc8.py; FasterMP saw a crash from an unpadded section above 64 KiB).
fn rsc8(system: &[u8], graphics: &[u8], version: (u32, u32)) -> Result<Vec<u8>, String> {
    let pad = |s: &[u8]| {
        let align = if s.len() > PAGE { PAGE } else { 16 };
        let mut v = s.to_vec();
        v.resize(s.len().div_ceil(align) * align, 0);
        v
    };
    let (sys, gfx) = (pad(system), pad(graphics));
    if sys.len() > 0x7FFF_FFF0 || gfx.len() > 0xFFFF_FFF0 {
        return Err("a section is too large for the RSC8 head".into());
    }
    let mut out = Vec::with_capacity(16 + sys.len() + gfx.len());
    out.extend(RSC8_MAGIC.to_le_bytes());
    out.extend((0x1F00 | (version.0 & 0xF) << 4 | (version.1 & 0xF)).to_le_bytes());
    out.extend(((version.0 & 0xF) | sys.len() as u32).to_le_bytes());
    out.extend(((version.1 & 0xF) | gfx.len() as u32).to_le_bytes());
    out.extend(sys);
    out.extend(gfx);
    Ok(out)
}

/// The sections of a loose RSC8 file, checked against its head.
fn sections_of(file: &[u8]) -> Result<(&[u8], &[u8], u32), String> {
    if file.len() < 16 || u32::from_le_bytes(file[0..4].try_into().unwrap()) != RSC8_MAGIC {
        return Err("not an RSC8 resource".into());
    }
    let word = |at: usize| u32::from_le_bytes(file[at..at + 4].try_into().unwrap());
    let (version, sys, gfx) = (word(4), (word(8) & 0x7FFF_FFF0) as usize, (word(12) & 0xFFFF_FFF0) as usize);
    if 16 + sys + gfx != file.len() {
        return Err(format!("the head states {sys} + {gfx} bytes and the file holds {}", file.len() - 16));
    }
    Ok((&file[16..16 + sys], &file[16 + sys..], version))
}

/// The largest power of two at most `side`, between 4 and MAX_SIDE.
fn pot(side: u32) -> u32 {
    let mut p = 4;
    while p * 2 <= side && p * 2 <= MAX_SIDE {
        p *= 2;
    }
    p
}

/// `src` (w x h RGBA) scaled to (tw x th) by area averaging (box filter over the source pixels each target covers).
fn scale(src: &[u8], w: u32, h: u32, tw: u32, th: u32) -> Vec<u8> {
    if w == tw && h == th {
        return src.to_vec();
    }
    let mut out = vec![0u8; (tw * th * 4) as usize];
    for ty in 0..th {
        let (y0, y1) = ((ty as u64 * h as u64 / th as u64) as u32, (((ty + 1) as u64 * h as u64).div_ceil(th as u64)) as u32);
        for tx in 0..tw {
            let (x0, x1) = ((tx as u64 * w as u64 / tw as u64) as u32, (((tx + 1) as u64 * w as u64).div_ceil(tw as u64)) as u32);
            let mut acc = [0u64; 4];
            let mut n = 0u64;
            for y in y0..y1.max(y0 + 1).min(h) {
                for x in x0..x1.max(x0 + 1).min(w) {
                    let p = ((y * w + x) * 4) as usize;
                    for c in 0..4 {
                        acc[c] += src[p + c] as u64;
                    }
                    n += 1;
                }
            }
            let o = ((ty * tw + tx) * 4) as usize;
            for c in 0..4 {
                out[o + c] = (acc[c] / n.max(1)) as u8;
            }
        }
    }
    out
}

fn valid_name(n: &str) -> bool {
    (1..=63).contains(&n.len()) && n.bytes().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'_')
}

/// Checked RGBA pixels as a tiled game texture: powers of two, BC1 (opaque) or BC3, mips down to a 4-pixel side, as the
/// game's own interface dictionaries hold them. `srgb`: a colour texture of a model.
fn tiled_texture(name: &str, w: u32, h: u32, pixels: &[u8], srgb: bool) -> Result<(ModelTexture, String), String> {
    let (tw, th) = (pot(w), pot(h));
    let rgba = RgbaImage { width: tw, height: th, data: scale(pixels, w, h, tw, th), is_srgb: srgb };
    let alpha = rgba.data.chunks_exact(4).any(|p| p[3] != 0xFF);
    let (format, dxgi) = match (alpha, srgb) {
        (true, false) => (GrcTextureFormat::DXT5, 77u8),
        (true, true) => (GrcTextureFormat::DXT5, 78),
        (false, false) => (GrcTextureFormat::DXT1, 71),
        (false, true) => (GrcTextureFormat::DXT1, 72),
    };
    let mips = tw.min(th).trailing_zeros().saturating_sub(1).max(1);
    let opts = TextureBuildOptions { mip_levels: Some(mips), srgb, ..TextureBuildOptions::default() };
    let encoded = encode_texture_with_options(format, tw, th, &rgba, &opts).map_err(|e| format!("{name}: {e}"))?;
    let mut levels = Vec::new();
    let mut at = 0usize;
    for level in 0..u32::from(encoded.mip_count) {
        let (lw, lh) = (tw.checked_shr(level).unwrap_or(0).max(1), th.checked_shr(level).unwrap_or(0).max(1));
        let len = format.mip_size(lw, lh) as usize;
        let end = at.checked_add(len).filter(|e| *e <= encoded.data.len()).ok_or_else(|| format!("{name}: the encoder's levels are short"))?;
        levels.push(encoded.data[at..end].to_vec());
        at = end;
    }
    let texture = ModelTexture::tiled(name, tw as u16, th as u16, dxgi, &levels).map_err(|e| format!("{name}: {e}"))?;
    Ok((texture, format!("{name} {tw}x{th} {} {} mips", if alpha { "BC3" } else { "BC1" }, levels.len())))
}

fn ztd(args: &[String]) -> Result<String, String> {
    let mut out = None;
    let (mut base, mut base_words) = (None, None);
    let mut inputs = Vec::new();
    let mut i = 0;
    while i < args.len() {
        if args[i] == "--out" && i + 1 < args.len() {
            out = Some(args[i + 1].clone());
            i += 2;
            continue;
        }
        if args[i] == "--base" && i + 1 < args.len() {
            base = Some(args[i + 1].clone());
            i += 2;
            continue;
        }
        if args[i] == "--base-words" && i + 1 < args.len() {
            base_words = Some(flags(&args[i + 1])?);
            i += 2;
            continue;
        }
        inputs.push(args[i].clone());
        i += 1;
    }
    let out = out.ok_or("--out <dict.ztd> is required")?;
    if let Some(base) = base {
        return ztd_on_base(&base, base_words.ok_or("--base needs --base-words")?, &out, &inputs);
    }
    if inputs.is_empty() || inputs.len() > MAX_TEXTURES {
        return Err(format!("give 1 to {MAX_TEXTURES} textures"));
    }
    let mut model = DictionaryModel { textures: Vec::new(), capacity: inputs.len() as u16 };
    let mut said = Vec::new();
    for spec in &inputs {
        // <name>=<W>x<H>:<path>
        let (name, rest) = spec.split_once('=').ok_or_else(|| format!("{spec}: expected <name>=<W>x<H>:<pixels.rgba>"))?;
        let (dims, path) = rest.split_once(':').ok_or_else(|| format!("{spec}: expected <W>x<H>:<path>"))?;
        let (w, h) = dims.split_once('x').ok_or_else(|| format!("{spec}: expected <W>x<H>"))?;
        let (w, h): (u32, u32) = (w.parse().map_err(|_| "bad width")?, h.parse().map_err(|_| "bad height")?);
        if !valid_name(name) {
            return Err(format!("{name}: a texture name is 1-63 of a-z 0-9 _"));
        }
        if model.textures.iter().any(|t| t.name == name) {
            return Err(format!("{name}: twice"));
        }
        if !(1..=4096).contains(&w) || !(1..=4096).contains(&h) {
            return Err(format!("{name}: {w}x{h} is outside 1-4096"));
        }
        let pixels = std::fs::read(path).map_err(|e| format!("{path}: {e}"))?;
        if pixels.len() != (w * h * 4) as usize {
            return Err(format!("{name}: {} bytes, not {w}x{h} RGBA", pixels.len()));
        }
        let (texture, line) = tiled_texture(name, w, h, &pixels, false)?;
        model.textures.push(texture);
        said.push(line);
    }
    let written = write_dictionary(&model).map_err(|e| e.to_string())?;
    let file = rsc8(&written.virtual_section, &written.physical, ZTD_VERSION)?;
    // Read back: the same textures, of the same sizes and formats, before anything is written.
    let (v, p, _) = sections_of(&file)?;
    let back = read_dictionary(v, Some(p)).map_err(|e| format!("the written dictionary does not read back: {e}"))?;
    let mut seen = 0;
    for (_, entry) in &back.entries {
        match entry {
            Ok(Entry::Texture(t)) => {
                let want = model.textures.iter().find(|m| m.name == t.name).ok_or_else(|| format!("read back an unknown texture {}", t.name))?;
                if t.width != want.width || t.height != want.height || t.texture.is_err() {
                    return Err(format!("{} reads back otherwise", t.name));
                }
                seen += 1;
            }
            _ => return Err("the written dictionary holds an entry that is no texture".into()),
        }
    }
    if seen != model.textures.len() {
        return Err(format!("read back {seen} of {} textures", model.textures.len()));
    }
    let tmp = format!("{out}.part");
    std::fs::write(&tmp, &file).map_err(|e| format!("{tmp}: {e}"))?;
    std::fs::rename(&tmp, &out).map_err(|e| format!("{out}: {e}"))?;
    Ok(format!("{out} {} bytes: {}", file.len(), said.join(", ")))
}

/// The written drawable as OpenRAGE reads it: every part of the nearest level found in a geometry of its shader with
/// the same triangle count and positions within 1 mm.
fn check_with_openrage(v: &[u8], p: &[u8], lod0: &prop::Lod) -> Result<(), String> {
    use or_io::gta6::headerless::read_drawable;
    let d = read_drawable(v, Some(p)).map_err(|e| format!("OpenRAGE does not read the written drawable: {e}"))?;
    let models = d.levels[0].as_ref().ok_or("OpenRAGE finds no nearest level")?;
    for (shader, mesh) in lod0 {
        let found = models.iter().flat_map(|m| m.geometries.iter()).filter_map(|g| g.as_ref().ok()).any(|g| {
            g.shader == *shader && g.triangles.len() == mesh.tris.len() && g.vertex_count as usize == mesh.pos.len()
                && g.positions.as_ref().map(|pos| pos.iter().zip(&mesh.pos).all(|(a, b)| (0..3).all(|k| (a[k] - b[k]).abs() < 0.001))).unwrap_or(false)
        });
        if !found {
            return Err(format!("OpenRAGE does not read a geometry of shader {shader} with the part's {} triangles at its positions", mesh.tris.len()));
        }
    }
    Ok(())
}

/// The parameter name hash (joaat "DiffuseTex", as OpenRAGE names it) of a shader's colour texture.
const DIFFUSE_TEX: u32 = 0xC8E8_C282;
/// "TintPaletteTex": what the colour texture is multiplied with. The one of the camera donor's plain shader turns white into pink
/// (12-27, in the game); its body shader's own leaves the colours as they are.
const TINT_PALETTE_TEX: u32 = 0x2C8D_7182;
/// The game's shared 4 x 4 surface texture of the camera donor's plain shader: roughness 215/255, no metal, one value all
/// over (measured). `--surface` puts another of the game's one-value surfaces in its place, e.g. F6468C467A836102 (108/255).
const MATTE: u64 = 0x00CF_BD18_239C_7B54;

/// Shader 0's textures: those of shader `plain.0` in every slot both bind under the same parameter (`plain.1`: but for the
/// tint palette), and `colour` (its name
/// and RGBA pixels) inside the drawable as the colour texture. Returns the new sections.
fn dress(sys: Vec<u8>, gfx: Vec<u8>, plain: Option<(usize, bool)>, surface: Option<u64>, colour: Option<(String, u32, u32, Vec<u8>)>) -> Result<(Vec<u8>, Vec<u8>, String), String> {
    use or_io::container::rpf::{Rpf9Form, Rpf9Role, Rpf9Sections};
    use or_io::gta6::headerless::{embed_texture, read_drawable, write_shaders, ParameterValue};
    let read = |v: &[u8], p: &[u8]| read_drawable(v, Some(p)).map(|d| d.shaders).map_err(|e| format!("the drawable's shaders: {e}"));
    let mut shaders = read(&sys, &gfx)?;
    let slot_of = |s: &or_io::gta6::headerless::Shader, hash: u32| s.parameters.iter().find(|p| p.hash == hash).and_then(|p| match p.value {
        ParameterValue::Texture { slot } => Some(slot as usize),
        _ => None,
    });
    if let Some((n, own_tint)) = plain {
        let from = shaders.get(n).ok_or_else(|| format!("the donor has no shader {n}"))?.clone();
        let to = shaders.first_mut().ok_or("the donor has no shader")?;
        if from.name_hash != to.name_hash {
            return Err(format!("shader {n} is of another kind than shader 0"));
        }
        for p in to.parameters.clone().iter().filter(|p| !own_tint || p.hash != TINT_PALETTE_TEX) {
            if let (ParameterValue::Texture { slot }, Some(other)) = (&p.value, slot_of(&from, p.hash)) {
                if let (Some(Some(key)), Some(Some(_))) = (from.texture_keys.get(other).copied(), to.texture_keys.get(*slot as usize)) {
                    to.texture_keys[*slot as usize] = Some(key);
                }
            }
        }
    }
    if let Some(key) = surface {
        let to = shaders.first_mut().ok_or("the donor has no shader")?;
        let flat = to.texture_keys.iter_mut().filter(|k| **k == Some(MATTE)).map(|k| *k = Some(key)).count();
        if flat != 1 {
            return Err(format!("--surface: shader 0 binds the donor's matte surface {flat} times (give --plain with its shader)"));
        }
    }
    let mut said = String::new();
    let texture = match colour {
        None => None,
        Some((name, w, h, pixels)) => {
            let (texture, line) = tiled_texture(&name, w, h, &pixels, true)?;
            let key = or_io::gta6::hash::name_hash64(name.as_bytes());
            let to = shaders.first_mut().ok_or("the donor has no shader")?;
            let slot = slot_of(to, DIFFUSE_TEX).ok_or("the donor's shader 0 has no colour texture")?;
            to.texture_keys[slot] = Some(key);
            said = format!(", inside it {line}");
            Some((key, prop::joaat(&name), texture))
        }
    };
    let mut s = Rpf9Sections { form: Rpf9Form::BlockMapped, virtual_section: sys, physical: gfx };
    write_shaders(Rpf9Role::Drawable, &mut s.virtual_section, None, &shaders).map_err(|e| format!("the shaders' textures: {e}"))?;
    if let Some((key, word, texture)) = &texture {
        embed_texture(&mut s, false, *key, *word, texture).map_err(|e| format!("the colour texture: {e}"))?;
    }
    if read(&s.virtual_section, &s.physical)? != shaders {
        return Err("the shaders read back otherwise".into());
    }
    if let Some((key, _, texture)) = &texture {
        let head = or_io::gta6::headerless::read_drawable_head(&s.virtual_section, Some(&s.physical), false).map_err(|e| format!("the drawable's head: {e}"))?;
        let back = head.textures.iter().filter_map(|t| t.as_ref().ok()).find(|t| t.key == *key).ok_or("the colour texture does not read back")?;
        if (back.texture.width, back.texture.height, back.texture.mip_levels) != (texture.width, texture.height, texture.mip_levels) || back.texture.texture.is_err() {
            return Err("the colour texture reads back otherwise".into());
        }
    }
    Ok((s.virtual_section, s.physical, said))
}

fn flags(text: &str) -> Result<(u32, u32), String> {
    let num = |t: &str| {
        let t = t.trim();
        match t.strip_prefix("0x") {
            Some(h) => u32::from_str_radix(h, 16),
            None => t.parse(),
        }
        .map_err(|_| format!("{text}: expected two numbers, e.g. 0x5DAB,0x11D71"))
    };
    let (a, b) = text.split_once(',').ok_or_else(|| format!("{text}: expected <virtual word>,<physical word>"))?;
    Ok((num(a)?, num(b)?))
}

fn prop_cmd(args: &[String]) -> Result<String, String> {
    let mut opt: HashMap<&str, String> = HashMap::new();
    let mut replace = false;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--replace" => replace = true,
            k @ ("--sxm" | "--donor-dr" | "--dr-flags" | "--donor-model" | "--out-dir" | "--name" | "--donor-typ" | "--typ-flags" | "--colour" | "--plain" | "--chart" | "--surface" | "--fit") => {
                let v = args.get(i + 1).ok_or_else(|| format!("{k} needs a value"))?;
                opt.insert(k, v.clone());
                i += 1;
            }
            other => return Err(format!("unknown argument {other}")),
        }
        i += 1;
    }
    let need = |k: &str| opt.get(k).cloned().ok_or_else(|| format!("{k} is required"));
    let (sxm, donor, out_dir, donor_model) = (need("--sxm")?, need("--donor-dr")?, need("--out-dir")?, need("--donor-model")?);
    let dr_flags = flags(&need("--dr-flags")?)?;
    if !valid_name(&donor_model) {
        return Err("--donor-model is a game name (a-z 0-9 _)".into());
    }
    let name = if replace { donor_model.clone() } else { need("--name")? };
    if !valid_name(&name) {
        return Err("--name is a game name (a-z 0-9 _)".into());
    }
    let (lods, dist) = prop::read_sxm(&std::fs::read(&sxm).map_err(|e| format!("{sxm}: {e}"))?)?;
    let donor_bytes = std::fs::read(&donor).map_err(|e| format!("{donor}: {e}"))?;
    let v_len = (dr_flags.0 & 0x7FFF_FFF0) as usize;
    let p_len = (dr_flags.1 & 0xFFFF_FFF0) as usize;
    if v_len + p_len != donor_bytes.len() {
        return Err(format!("the donor is {} bytes; its words say {v_len} + {p_len}", donor_bytes.len()));
    }
    let (v, p) = donor_bytes.split_at(v_len);
    let shaders = prop::donor_shaders(v, p)?;
    let slots = lods.iter().flatten().map(|(m, _)| *m as usize).max().unwrap_or(0) + 1;
    if slots > shaders {
        return Err(format!("the mesh uses {slots} material slots and the donor draws with {shaders} shaders"));
    }
    let (sys, gfx) = prop::transplant(v, p, &lods, &dist)?;
    let shader_of = |k: &str| opt.get(k).map(|n| n.parse::<usize>().map_err(|_| format!("{k} {n}: a shader number"))).transpose();
    let plain = match (shader_of("--plain")?, shader_of("--chart")?) {
        (Some(_), Some(_)) => return Err("--plain or --chart, not both".into()),
        (Some(n), None) => Some((n, false)),
        (None, n) => n.map(|n| (n, true)),
    };
    let surface = opt.get("--surface").map(|k| u64::from_str_radix(k, 16).map_err(|_| format!("--surface {k}: a texture's 16 digit key"))).transpose()?;
    if surface.is_some() && !matches!(plain, Some((_, false))) {
        return Err("--surface needs --plain with it".into());
    }
    let colour = opt.get("--colour").map(|spec| texture_input(&format!("{name}_c={spec}"))).transpose()?;
    let (sys, gfx, inside) = if plain.is_some() || colour.is_some() { dress(sys, gfx, plain, surface, colour)? } else { (sys, gfx, String::new()) };
    let fit = match opt.get("--fit") {
        None => None,
        Some(d) => match d.parse::<f32>() {
            Ok(d) if (10.0..=2000.0).contains(&d) => Some(prop::Fit::of(&lods[0], 0.02, d)),
            _ => return Err(format!("--fit {d}: 10 to 2000 metres")),
        },
    };
    let zdr = rsc8(&sys, &gfx, (dr_flags.0 & 0xF, dr_flags.1 & 0xF))?;
    // Read back, twice: our own walk, and OpenRAGE's independent drawable reader, which must decode the nearest
    // level's meshes to the same triangles and (within the fixed-point step) the same positions.
    let (v2, p2, _) = sections_of(&zdr)?;
    prop::donor_shaders(v2, p2).map_err(|e| format!("the written drawable does not read back: {e}"))?;
    check_with_openrage(v2, p2, &lods[0])?;
    let mut files = vec![(format!("{name}.zdr"), zdr)];
    if !replace {
        let typ_path = need("--donor-typ")?;
        let typ_flags = flags(&need("--typ-flags")?)?;
        let typ = std::fs::read(&typ_path).map_err(|e| format!("{typ_path}: {e}"))?;
        let v_len = (typ_flags.0 & 0x7FFF_FFF0) as usize;
        if typ.len() < v_len {
            return Err("the donor archetype file is shorter than its words say".into());
        }
        let made = prop::map_types_make(&typ[..v_len], &donor_model, &name, fit, |t| or_io::gta6::hash::name_hash64(t.as_bytes()))?;
        // Read back with OpenRAGE's map reader: one archetype, named after the new model, drawing its drawable.
        match or_io::gta6::map::from_sections(&made, &[]) {
            Ok(or_io::gta6::map::MapBody::Types(types)) => {
                let new_key = or_io::gta6::hash::name_hash64(name.as_bytes());
                let a = types.archetypes.first().ok_or("the archetype file reads back with no archetype")?;
                if types.archetypes.len() != 1 || a.name != prop::joaat(&name) || a.model_word() != new_key {
                    return Err(format!("the archetype file reads back otherwise ({} archetypes, name {:08X}, model {:016X})",
                                       types.archetypes.len(), a.name, a.model_word()));
                }
            }
            Ok(_) => return Err("the archetype file reads back as another kind of map file".into()),
            Err(e) => return Err(format!("OpenRAGE does not read the archetype file: {e}")),
        }
        files.push((format!("{name}.ztyp"), rsc8(&made, &[], (typ_flags.0 & 0xF, typ_flags.1 & 0xF))?));
    }
    // Both files made before either is written.
    let mut said = Vec::new();
    for (file, bytes) in &files {
        let to = std::path::Path::new(&out_dir).join(file);
        let tmp = to.with_extension("part");
        std::fs::write(&tmp, bytes).map_err(|e| format!("{}: {e}", tmp.display()))?;
        std::fs::rename(&tmp, &to).map_err(|e| format!("{}: {e}", to.display()))?;
        said.push(format!("{file} {} bytes", bytes.len()));
    }
    let verts: usize = lods[0].iter().map(|(_, m)| m.pos.len()).sum();
    Ok(format!("{} ({verts} vertices in the nearest level, {} level(s){inside}; key {:016X})", said.join(", "), lods.len(),
               or_io::gta6::hash::name_hash64(name.as_bytes())))
}

fn donor(args: &[String]) -> Result<String, String> {
    use or_io::container::rpf::{Gta6Mount, GtaViKeys};
    let mut opt: HashMap<&str, String> = HashMap::new();
    let mut i = 0;
    while i + 1 < args.len() {
        match args[i].as_str() {
            k @ ("--game" | "--path" | "--out") => {
                opt.insert(k, args[i + 1].clone());
            }
            other => return Err(format!("unknown argument {other}")),
        }
        i += 2;
    }
    let need = |k: &str| opt.get(k).cloned().ok_or_else(|| format!("{k} is required"));
    let (game, path, out) = (need("--game")?, need("--path")?, need("--out")?);
    let mut parts = path.split('/');
    let top = parts.next().ok_or("--path names an archive")?;
    if top.contains("..") || top.contains('\\') || !top.ends_with(".rpf") {
        return Err("--path starts with an archive file name of the game folder".into());
    }
    let keys_of = |t: &str| u64::from_str_radix(t.trim_start_matches("0x"), 16).map_err(|_| format!("{t}: not a 64-bit key in hex"));
    let chain: Vec<u64> = parts.map(keys_of).collect::<Result<_, _>>()?;
    let (entry_key, nested) = chain.split_last().ok_or("--path names an entry")?;
    let exe = std::path::Path::new(&game).join("game_scarlett_master.exe");
    let keys = GtaViKeys::for_install_with(None, Some(&exe)).map_err(|e| format!("keys: {e}"))?.ok_or("no keys from the game's executable")?;
    let mut f = std::fs::File::open(std::path::Path::new(&game).join(top)).map_err(|e| format!("{top}: {e}"))?;
    let mut mount = Gta6Mount::open_root(&mut f, &keys).map_err(|e| format!("{top}: {e}"))?;
    for key in nested {
        let entry = mount.archive.entries.iter().find(|e| e.name64 == *key).ok_or_else(|| format!("no archive {key:016x}"))?.clone();
        mount = mount.open_nested(&mut f, &entry, &keys).map_err(|e| format!("{key:016x}: {e}"))?;
    }
    let extras = mount.archive.entry_extras();
    let (at, entry) = mount.archive.entries.iter().enumerate().find(|(_, e)| e.name64 == *entry_key)
        .ok_or_else(|| format!("no entry {entry_key:016x}"))?;
    let row = extras.get(at).and_then(|x| x.nested).ok_or("the entry is no headerless resource")?;
    let body = if entry.cipher.is_some() { mount.read_entry_decrypted(&mut f, entry, &keys) } else { mount.read_entry(&mut f, entry) }
        .map_err(|e| format!("{entry_key:016x}: {e}"))?;
    let (v, p) = ((row.virtual_size & 0x7FFF_FFF0) as usize, (row.flags & 0xFFFF_FFF0) as usize);
    if body.len() != v + p {
        return Err(format!("the body is {} bytes; its row says {v} + {p}", body.len()));
    }
    std::fs::write(&out, &body).map_err(|e| format!("{out}: {e}"))?;
    Ok(format!("{out} {:#x},{:#x}", row.virtual_size, row.flags))
}

/// One `<name>=<W>x<H>:<path>` input: its name and RGBA pixels.
fn texture_input(spec: &str) -> Result<(String, u32, u32, Vec<u8>), String> {
    let (name, rest) = spec.split_once('=').ok_or_else(|| format!("{spec}: expected <name>=<W>x<H>:<pixels.rgba>"))?;
    let (dims, path) = rest.split_once(':').ok_or_else(|| format!("{spec}: expected <W>x<H>:<path>"))?;
    let (w, h) = dims.split_once('x').ok_or_else(|| format!("{spec}: expected <W>x<H>"))?;
    let (w, h): (u32, u32) = (w.parse().map_err(|_| "bad width")?, h.parse().map_err(|_| "bad height")?);
    if !valid_name(name) {
        return Err(format!("{name}: a texture name is 1-63 of a-z 0-9 _"));
    }
    if !(1..=4096).contains(&w) || !(1..=4096).contains(&h) {
        return Err(format!("{name}: {w}x{h} is outside 1-4096"));
    }
    let pixels = std::fs::read(path).map_err(|e| format!("{path}: {e}"))?;
    if pixels.len() != (w * h * 4) as usize {
        return Err(format!("{name}: {} bytes, not {w}x{h} RGBA", pixels.len()));
    }
    Ok((name.to_string(), w, h, pixels))
}

/// A stock dictionary with textures replaced at their own shape, or added (see the module comment).
fn ztd_on_base(base: &str, words: (u32, u32), out: &str, inputs: &[String]) -> Result<String, String> {
    use or_io::container::rpf::{Rpf9Form, Rpf9Sections};
    use or_io::gta6::headerless::{write_dictionary_textures, HeldTexture};
    let body = std::fs::read(base).map_err(|e| format!("{base}: {e}"))?;
    let (v_len, p_len) = ((words.0 & 0x7FFF_FFF0) as usize, (words.1 & 0xFFFF_FFF0) as usize);
    if v_len + p_len != body.len() {
        return Err(format!("the stock dictionary is {} bytes; its words say {v_len} + {p_len}", body.len()));
    }
    let mut sections = Rpf9Sections { form: Rpf9Form::BlockMapped, virtual_section: body[..v_len].to_vec(), physical: body[v_len..].to_vec() };
    let read = read_dictionary(&sections.virtual_section, Some(&sections.physical)).map_err(|e| format!("the stock dictionary does not read: {e}"))?;
    let mut held = Vec::new();
    for (_, entry) in read.entries {
        if let Ok(Entry::Texture(t)) = entry {
            let texture = t.texture.ok();
            let format = texture.as_ref().map(|x| x.format);
            held.push(HeldTexture {
                name: t.name,
                width: t.width,
                height: t.height,
                format: format.map(|f| f.format()).unwrap_or_default(),
                srgb: format.is_some_and(|f| f.is_srgb()),
                mips: texture.as_ref().map_or(t.mip_levels, |x| x.levels as u8),
                pixels: texture.map(|x| x.pixels).unwrap_or_default(),
            });
        }
    }
    if held.is_empty() {
        return Err("the stock body holds no textures".into());
    }
    let mut said = Vec::new();
    for spec in inputs {
        let (name, w, h, pixels) = texture_input(spec)?;
        let alpha = pixels.chunks_exact(4).any(|p| p[3] != 0xFF);
        let (tw, th, format, srgb, mips) = match held.iter().find(|t| t.name.eq_ignore_ascii_case(&name)) {
            Some(t) => {
                // Its own shape; BC7 (no encoder here) becomes BC3, anything else not encodable is refused.
                let f = match t.format {
                    GrcTextureFormat::BC7 => GrcTextureFormat::DXT5,
                    GrcTextureFormat::DXT1 | GrcTextureFormat::DXT5 | GrcTextureFormat::DXT3 => t.format,
                    other => return Err(format!("{name}: the stock texture is {other:?}, which SixM does not write")),
                };
                (u32::from(t.width), u32::from(t.height), f, t.srgb, u32::from(t.mips.max(1)))
            }
            None => {
                let (tw, th) = (pot(w), pot(h));
                (tw, th, if alpha { GrcTextureFormat::DXT5 } else { GrcTextureFormat::DXT1 }, false, tw.min(th).trailing_zeros().saturating_sub(1).max(1))
            }
        };
        let rgba = RgbaImage { width: tw, height: th, data: scale(&pixels, w, h, tw, th), is_srgb: srgb };
        let opts = TextureBuildOptions { mip_levels: Some(mips), srgb, allow_npot: true, ..TextureBuildOptions::default() };
        let encoded = encode_texture_with_options(format, tw, th, &rgba, &opts).map_err(|e| format!("{name}: {e}"))?;
        let replaced = held.iter().any(|t| t.name.eq_ignore_ascii_case(&name));
        held.retain(|t| !t.name.eq_ignore_ascii_case(&name));
        held.push(HeldTexture { name: name.clone(), width: tw as u16, height: th as u16, format, srgb, mips: encoded.mip_count, pixels: encoded.data });
        said.push(format!("{name} {} {tw}x{th}", if replaced { "replaced" } else { "added" }));
    }
    write_dictionary_textures(&mut sections, &held).map_err(|e| e.to_string())?;
    let file = rsc8(&sections.virtual_section, &sections.physical, (words.0 & 0xF, words.1 & 0xF))?;
    let (v, p, _) = sections_of(&file)?;
    let back = read_dictionary(v, Some(p)).map_err(|e| format!("the written dictionary does not read back: {e}"))?;
    let names: Vec<String> = back.entries.iter().filter_map(|(_, e)| match e { Ok(Entry::Texture(t)) => Some(t.name.clone()), _ => None }).collect();
    if held.iter().any(|h| !names.iter().any(|n| n.eq_ignore_ascii_case(&h.name))) || names.len() != held.len() {
        return Err("the written dictionary reads back with other textures".into());
    }
    let tmp = format!("{out}.part");
    std::fs::write(&tmp, &file).map_err(|e| format!("{tmp}: {e}"))?;
    std::fs::rename(&tmp, out).map_err(|e| format!("{out}: {e}"))?;
    Ok(format!("{out} {} bytes: {} ({} textures in all)", file.len(), said.join(", "), names.len()))
}

fn find(args: &[String]) -> Result<String, String> {
    use or_io::container::rpf::{Gta6Mount, GtaViKeys};
    let mut opt: HashMap<&str, String> = HashMap::new();
    let mut i = 0;
    while i + 1 < args.len() {
        match args[i].as_str() {
            k @ ("--game" | "--archive" | "--key" | "--depth") => {
                opt.insert(k, args[i + 1].clone());
            }
            other => return Err(format!("unknown argument {other}")),
        }
        i += 2;
    }
    let need = |k: &str| opt.get(k).cloned().ok_or_else(|| format!("{k} is required"));
    let (game, archive) = (need("--game")?, need("--archive")?);
    if archive.contains("..") || archive.contains('/') || archive.contains('\\') || !archive.ends_with(".rpf") {
        return Err("--archive is an archive file name of the game folder".into());
    }
    let key = u64::from_str_radix(need("--key")?.trim_start_matches("0x"), 16).map_err(|_| "--key is a 64-bit key in hex")?;
    let depth: usize = opt.get("--depth").map(|d| d.parse().unwrap_or(2)).unwrap_or(2).min(4);
    let exe = std::path::Path::new(&game).join("game_scarlett_master.exe");
    let keys = GtaViKeys::for_install_with(None, Some(&exe)).map_err(|e| format!("keys: {e}"))?.ok_or("no keys from the game's executable")?;
    let mut f = std::fs::File::open(std::path::Path::new(&game).join(&archive)).map_err(|e| format!("{archive}: {e}"))?;
    let root = Gta6Mount::open_root(&mut f, &keys).map_err(|e| format!("{archive}: {e}"))?;
    fn walk(f: &mut std::fs::File, mount: &Gta6Mount, keys: &GtaViKeys, key: u64, depth: usize, path: &str) -> Option<String> {
        let extras = mount.archive.entry_extras();
        for (i, e) in mount.archive.entries.iter().enumerate() {
            if e.name64 == key && extras.get(i).and_then(|x| x.nested).is_some() {
                return Some(format!("{path}/{:016x}", e.name64));
            }
        }
        if depth == 0 {
            return None;
        }
        for e in &mount.archive.entries {
            if e.class.is_some() && matches!(mount.entry_begins_archive(&mut *f, e), Ok(true)) {
                if let Ok(child) = mount.open_nested(&mut *f, e, keys) {
                    if let Some(p) = walk(f, &child, keys, key, depth - 1, &format!("{path}/{:016x}", e.name64)) {
                        return Some(p);
                    }
                }
            }
        }
        None
    }
    walk(&mut f, &root, &keys, key, depth, &archive).ok_or_else(|| format!("no resource {key:016x} in {archive}"))
}

fn info(args: &[String]) -> Result<String, String> {
    let path = args.first().ok_or("info <file>")?;
    let file = std::fs::read(path).map_err(|e| format!("{path}: {e}"))?;
    let (v, p, version) = sections_of(&file)?;
    let mut line = format!("{path}: RSC8 version {version:#06x}, {} + {} bytes", v.len(), p.len());
    if let Ok(or_io::gta6::map::MapBody::Types(types)) = or_io::gta6::map::from_sections(v, p) {
        line += &format!("; map types, {} archetypes", types.archetypes.len());
        for a in types.archetypes.iter().take(64) {
            line += &format!("; archetype {:08X} model {:016X} textures {:016X} lod {}", a.name, a.model_word(), a.texture_dictionary, a.lod_dist);
        }
    } else if let Ok(d) = or_io::gta6::headerless::read_drawable(v, Some(p)) {
        line += &format!("; drawable, {} shaders, LOD distances {:?}", d.shaders.len(), d.lod_distances);
        for (li, level) in d.levels.iter().enumerate() {
            if let Some(models) = level {
                let g: Vec<String> = models.iter().flat_map(|m| m.geometries.iter()).map(|g| match g {
                    Ok(g) => format!("shader {} {}v/{}t", g.shader, g.vertex_count, g.triangles.len()),
                    Err(e) => format!("unreadable ({e})"),
                }).collect();
                line += &format!("; level {li}: {}", g.join(", "));
            }
        }
    } else if let Ok(d) = read_dictionary(v, Some(p)) {
        for (code, entry) in &d.entries {
            if let Ok(Entry::Texture(t)) = entry {
                line += &format!("; {} ({code:#010x}) {}x{} dxgi {} {} mips{}", t.name, t.width, t.height, t.format, t.mip_levels,
                                 if t.texture.is_ok() { "" } else { " (unreadable)" });
            }
        }
    }
    Ok(line)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rsc8_head_and_padding() {
        let f = rsc8(&[1u8; 20], &[2u8; 0x10001], (0, 3)).unwrap();
        let (v, p, version) = sections_of(&f).unwrap();
        assert_eq!(version, 0x1F03);
        assert_eq!(v.len(), 32);
        assert_eq!(p.len(), 0x20000);
        assert_eq!(u32::from_le_bytes(f[12..16].try_into().unwrap()) & 0xF, 3);
    }

    #[test]
    fn pot_sides() {
        assert_eq!(pot(1), 4);
        assert_eq!(pot(100), 64);
        assert_eq!(pot(4096), 2048);
        assert_eq!(pot(256), 256);
    }

    #[test]
    fn scale_keeps_a_flat_colour() {
        let src = vec![10u8, 20, 30, 255].repeat(7 * 5);
        let out = scale(&src, 7, 5, 4, 4);
        assert!(out.chunks_exact(4).all(|p| p == [10, 20, 30, 255]));
    }
}
