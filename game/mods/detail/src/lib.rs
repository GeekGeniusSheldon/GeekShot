//! Model and vegetation hooks adapted from siantm (#3082) and Jiro113 (#1784).
use api::mods::{Mod, ModCx, ModError};
use api::settings::{SettingValue, view_distance as view};
use game_core::mem;
use game_sites::SiteCx;
use guest::GuestCtx;
use std::sync::{
    Arc,
    atomic::{AtomicU32, Ordering},
};

/// Native mod id.
pub const ID: &str = "system/detail";
/// A model-detail site's register past the 32 vector ones: the model in x(n - [`MODEL`]). Each such site is where a
/// model has read the scene's model LOD coefficient (scene+0xd90), which is scaled there, never where the scene stores
/// it: a read takes whatever the game stored, and a change of the setting reaches every model at once. A model with a
/// progressive transition (its +0x8b bit 0: the trees) keeps the game's own coefficient: scaled, a far pine drew as a
/// bare trunk (#3929), as the older port of these hooks found (#227).
const MODEL: usize = 32;
/// The flag of a model with a progressive transition: bit 0 of its byte at +0x8b.
const PROGRESSIVE: (u64, u8) = (0x8b, 1);
const SITES: [(&str, usize, &[usize]); 11] = [
    ("lod.modelCoefRead1", 0, &[4, MODEL + 25]),
    ("lod.modelCoefRead2", 0, &[4, MODEL + 24]),
    ("lod.modelCoefRead3", 0, &[4, MODEL + 25]),
    ("lod.modelCoefRead4", 0, &[10, MODEL + 22]),
    ("lod.modelCoefRead5", 0, &[5, MODEL + 8]),
    ("lod.modelCoefRead6", 0, &[5, MODEL + 20]),
    ("lod.modelCoefRead7", 0, &[4, MODEL + 20]),
    ("lod.modelCoefRead8", 0, &[5, MODEL + 23]),
    ("foliage.lodDistances", 1, &[8, 9, 11, 12, 13, 0]),
    ("foliage.undergrowthDistances", 1, &[8, 0]),
    ("foliage.groundDetail", 2, &[]),
];
const FACTORS: [&[f32]; 3] =
    [&[0.75, 0.88, 1., 1.25, 1.5, 2.], &[0.6, 0.75, 1., 1.25, 1.5], &[1., 1., 1.5, 2., 2.5, 3., 3.5, 4.]];

fn ground(end: f32, squared: f32, f: f32) -> Option<(f32, f32)> {
    if !(end > 0. && end < 1e9 && squared > 0. && squared < 1e9) {
        return None;
    }
    Some((end * f, squared * f * f))
}
fn apply(g: &mut GuestCtx<'_>, regs: &[usize], f: f32) {
    if f == 1. {
        return;
    }
    if regs.is_empty() {
        let sp = g.sp();
        if let (Some(a), Some(b)) = (mem::read::<f32>(sp, 0x16c), mem::read::<f32>(sp, 0x2b0))
            && let Some((end, sq)) = ground(a, b, f)
        {
            let _ = mem::write(sp, 0x16c, end);
            let _ = mem::write(sp, 0x2b0, sq);
        }
    } else if let &[coef, model] = regs
        && model >= MODEL
    {
        let model = g.x(model - MODEL);
        if model == 0 || !mem::read::<u8>(model, PROGRESSIVE.0).is_some_and(|b| b & PROGRESSIVE.1 != 0) {
            g.set_vreg_f32(coef, g.vreg_f32(coef) * f);
        }
    } else {
        for &reg in regs {
            g.set_vreg_f32(reg, g.vreg_f32(reg) * f);
        }
    }
}
// Both effects use the original per-view input on every draw, never the last scaled value.
const EFFECTS: [(&str, &str); 2] =
    [("bloom_resolution", "bloom.resolutionScale"), ("fog_resolution_limit", "volumeFog.resScale")];
fn scale(choice: i64) -> f32 {
    match choice {
        0 => 0.5,
        1 => 0.75,
        _ => 1.0,
    }
}
fn capped(value: f32, cap: f32) -> Option<f32> {
    (cap < 1.0 && value.is_finite() && value > cap).then_some(cap)
}
fn effect(g: &mut GuestCtx<'_>, site: &str, factor: f32) {
    if factor == 1.0 {
        return;
    }
    if site == "bloom.resolutionScale" {
        g.set_vreg_f32(10, g.vreg_f32(10) * factor);
    } else if site == "volumeFog.resScale" {
        let fog = g.x(19);
        if fog == 0 {
            return;
        }
        for offset in [0x1168, 0x116c, 0x1170] {
            if let Some(v) = mem::read::<f32>(fog, offset).and_then(|v| capped(v, factor)) {
                let _ = mem::write(fog, offset, v);
            }
        }
    }
}
#[derive(Default)]
/// Main-thread settings shared with the foliage and scene workers.
pub struct Detail {
    revision: usize,
    effects: [Arc<AtomicU32>; 2],
    factors: [Arc<AtomicU32>; 3],
}
impl Detail {
    fn refresh(&mut self, cx: &mut ModCx<'_>) {
        self.revision = view::revision();
        for ((key, _), factor) in EFFECTS.into_iter().zip(&self.effects) {
            let value = match cx.settings().get(key) {
                Ok(SettingValue::Int(c)) => scale(c),
                _ => 1.0,
            };
            factor.store(value.to_bits(), Ordering::Relaxed);
        }
        for (i, f) in self.factors.iter().enumerate() {
            let (key, auto) = view::ROWS[i];
            let choice = match cx.settings().get(key) {
                Ok(SettingValue::Int(c)) => c,
                _ => auto,
            };
            let n = usize::try_from(view::resolve(i, choice, view::current())).unwrap_or(usize::MAX);
            f.store(FACTORS[i].get(n).copied().unwrap_or(1.).to_bits(), Ordering::Relaxed);
        }
    }
}
impl Mod for Detail {
    fn start(&mut self, cx: &mut ModCx<'_>) -> Result<(), ModError> {
        cx.api.require(api::bindings::Permission::HooksUnsafe)?;
        self.refresh(cx);
        for (name, row, regs) in SITES {
            let factor = self.factors[row].clone();
            let handler = move |scx: &mut SiteCx<'_, '_>| {
                let answer = scx.next();
                apply(scx.guest(), regs, f32::from_bits(factor.load(Ordering::Relaxed)));
                answer
            };
            let _ = cx.api.site_handler(name, 0, Arc::new(handler))?;
        }
        for ((_, site), value) in EFFECTS.into_iter().zip(&self.effects) {
            let factor = value.clone();
            let handler = move |scx: &mut SiteCx<'_, '_>| {
                let answer = scx.next();
                effect(scx.guest(), site, f32::from_bits(factor.load(Ordering::Relaxed)));
                answer
            };
            let _ = cx.api.site_handler(site, 0, Arc::new(handler))?;
        }
        Ok(())
    }
    fn frame(&mut self, cx: &mut ModCx<'_>) {
        if self.revision != view::revision() {
            self.refresh(cx);
        }
    }
    fn setting_changed(&mut self, cx: &mut ModCx<'_>, _: &str) {
        self.refresh(cx);
    }
}
api::native_mod!(Detail::default(), keys: [
    "lod_distance", "foliage_distance", "ground_detail_distance", "view_distance_preset", "bloom_resolution", "fog_resolution_limit"
]);
#[test]
fn ground_keeps_fade_shape() {
    assert_eq!(ground(35., 125., 4.), Some((140., 2000.)));
    assert_eq!(ground(0., 125., 4.), None);
    assert_eq!(ground(35., f32::NAN, 4.), None);
}

#[test]
fn a_progressive_tree_reads_the_games_own_model_lod_coefficient() {
    // #3929: the scene's model LOD coefficient passes the model-detail sites (factor row 0) on its way to a model:
    // where the scene stores it (lod.modelStartCoef*) if the mod hooks the store, then where a model reads it if the
    // mod hooks the reads. At 200% a model with a progressive transition (model+0x8b bit 0: the trees) must end with
    // the game's own coefficient (scaled, a far pine drew as a bare trunk); every other model with twice it.
    use host_sys::fake;
    let model = 0x9200_0000;
    let rows = |store: bool| -> Vec<_> {
        SITES.iter().filter(|s| s.1 == 0 && s.0.starts_with("lod.modelStartCoef") == store).collect()
    };
    // (the fix hooks the reads alone; main hooked the stores alone, and this test is first run there)
    let (stores, reads) = (rows(true), rows(false));
    assert!(!stores.is_empty() || !reads.is_empty(), "no model-detail site");
    // (the guest as a site sees it: every x register the model, every s register the coefficient)
    let at = |regs: &[usize], coef: f32| {
        let mut raw = guest::Ctx::zeroed();
        raw.x.fill(model);
        let mut g = GuestCtx::new(&mut raw);
        for v in 0..32 {
            g.set_vreg_f32(v, coef);
        }
        apply(&mut g, regs, 2.0);
        g.vreg_f32(regs[0])
    };
    // (bit 0 alone: the byte's other bits don't exempt a model)
    for (flags, want) in [(0_u8, 2.0_f32), (1, 1.0), (2, 2.0), (3, 1.0)] {
        fake::reset();
        fake::map(model, 0x100);
        assert!(mem::write(model, 0x8b, flags));
        let stored: Vec<(&str, f32)> = if stores.is_empty() {
            vec![("the game's store", 1.0)]
        } else {
            stores.iter().map(|s| (s.0, at(s.2, 1.0))).collect()
        };
        for (store, coef) in stored {
            let read: Vec<(&str, f32)> = if reads.is_empty() {
                vec![("the stored value", coef)]
            } else {
                reads.iter().map(|r| (r.0, at(r.2, coef))).collect()
            };
            for (site, value) in read {
                assert_eq!(
                    value, want,
                    "{store}, then {site}: model flags {flags:#x} read {value} at 200%, not {want}"
                );
            }
        }
    }
}

#[test]
fn each_model_read_site_names_the_registers_its_table_entry_uses() {
    // (the handler finds the coefficient and the model by the registers in SITES: the site's args must say the same)
    let table = include_str!("../sites.toml");
    let mut reads = 0;
    for (name, _, regs) in SITES {
        let &[coef, model] = regs else { continue };
        if model < MODEL {
            continue;
        }
        reads += 1;
        let site = table.split("[[site]]").find(|s| s.contains(&format!("name = \"{name}\""))).expect(name);
        let args = site.lines().find(|l| l.starts_with("args = ")).expect(name);
        let want = format!("args = [\"x{}:ptr:model\", \"s{coef}:f32:coef\"]", model - MODEL);
        assert_eq!(args, want, "{name}");
    }
    assert_eq!(reads, 8, "the eight places a model reads the coefficient");
}

#[test]
fn effects_leave_original_and_lower_fog_scales_alone() {
    assert_eq!(scale(0), 0.5);
    assert_eq!(scale(1), 0.75);
    assert_eq!(scale(2), 1.0);
    assert_eq!(scale(-1), 1.0);
    assert_eq!(capped(0.7, scale(0)), Some(0.5));
    assert_eq!(capped(0.7, scale(1)), None);
    assert_eq!(capped(1.2, scale(2)), None);
    assert_eq!(capped(f32::NAN, scale(0)), None);
}

#[test]
fn effect_sites_only_touch_their_own_values() {
    use host_sys::fake;
    let fog = 0x9100_0000;
    fake::reset();
    fake::map(fog, 0x1200);
    let mut raw = guest::Ctx::zeroed();
    raw.x[19] = fog;
    let mut g = GuestCtx::new(&mut raw);
    g.set_vreg_f32(10, 0.25);
    let offsets = [0x1168, 0x116c, 0x1170];
    for (offset, value) in offsets.into_iter().zip([1.0_f32, 0.4, 0.7]) {
        assert!(mem::write(fog, offset, value));
    }
    let read = || offsets.map(|offset| mem::read::<f32>(fog, offset).unwrap());
    for (_, site) in EFFECTS {
        effect(&mut g, site, scale(2));
    }
    assert_eq!(g.vreg_f32(10), 0.25);
    assert_eq!(read(), [1.0, 0.4, 0.7]);
    effect(&mut g, EFFECTS[0].1, scale(1));
    assert_eq!(g.vreg_f32(10), 0.1875);
    assert_eq!(read(), [1.0, 0.4, 0.7]);
    effect(&mut g, EFFECTS[1].1, scale(0));
    assert_eq!(g.vreg_f32(10), 0.1875);
    assert_eq!(read(), [0.5, 0.4, 0.5]);
}
