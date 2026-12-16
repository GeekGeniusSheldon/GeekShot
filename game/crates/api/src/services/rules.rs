//! `longshot/rules` (rules.c): data rules (spec 8.2). A rule is a value the mod gives once; the service keeps every
//! running mod's rules and, at the frame's rules point after `update`, makes each changed kind into one table game-core
//! publishes, which the game applies on its own threads. No script runs where a rule applies.
//!
//! Kinds: the damage taken and dealt and the actors' life (one table), what placements and events give
//! (`rules.rewards`, under the claim `items.rewards`), skipped events, what shops ask (`rules.prices`, under the claim
//! `items.prices`), the heal, fall and rupee scales, and what bottles are filled with. A table is the running mods'
//! rules in load order, then the order each mod added them. While no rule of a kind was ever set nothing of it is
//! published (its sites cost one load); when its last rule goes its table is taken back.
//!
//! Every rule is a live effect in the journal: a stopped mod's are removed and the tables made again.

use std::rc::Rc;

use game_sites::MainThread;

use crate::bindings::{
    ActorLifeRule, BottleRule, DamageRule, DamageRulesApi, DamageRulesBinding, DamageSourceKind, HandleType, PriceRule,
    RewardRule, RulesActorLifeApi, RulesApi, RulesBottlesApi, RulesFallsApi, RulesHealsApi, RulesPricesApi,
    RulesRewardsApi, RulesRupeesApi, RulesSkipsApi, RupeeRule, ScaleRule, SkipRule,
};
use crate::call::{CallCx, ModId};
use crate::error::{ApiError, ApiResult};
use crate::journal::LiveKey;
use crate::value::Handle;

use game_core::rewards::{Bottle, Gift, ItemName, MapName, Price, Reward};
use game_core::rules::{LifeRule, ScaleKind, Side, SourceKind};

use super::Services;
use super::slots::Slots;

/// Life rules (damage taken, dealt, actor life), every mod's together.
pub const RULES_MAX: usize = 1024;
/// Life rules of one mod.
pub const RULES_PER_MOD: usize = 512;
/// The most a scale, an add, a min or a max of a life rule may be.
pub const RULE_LIMIT: i64 = 1000;
/// An actor type's name, at most this many bytes.
pub const TYPE_MAX: usize = 63;
/// Skipped events of one mod.
pub const SKIPS_PER_MOD: usize = 256;
/// Heal, fall and rupee rules, every mod's together.
pub const SCALES_MAX: usize = 256;
/// Of one mod.
pub const SCALES_PER_MOD: usize = 256;
/// Bottle rules of one mod.
pub const BOTTLES_PER_MOD: usize = 256;

const REWARD_CLAIM: &str = "items.rewards";
const PRICE_CLAIM: &str = "items.prices";

/// A rule's kind, which table it is in.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
enum Kind {
    Life,
    Reward,
    Skip,
    Price,
    Scale(ScaleKind),
    Bottle,
}

#[derive(Debug, Clone)]
enum Rule {
    Life(LifeRule),
    Reward(Reward),
    Gift(Gift),
    Skip(String),
    Price { price: Price, has_map: bool },
    Scale(ScaleKind, game_core::rules::ScaleRule),
    Bottle(Bottle),
}

impl Rule {
    fn kind(&self) -> Kind {
        match self {
            Rule::Life(_) => Kind::Life,
            Rule::Reward(_) | Rule::Gift(_) => Kind::Reward,
            Rule::Skip(_) => Kind::Skip,
            Rule::Price { .. } => Kind::Price,
            Rule::Scale(k, _) => Kind::Scale(*k),
            Rule::Bottle(_) => Kind::Bottle,
        }
    }

    fn needs_map(&self) -> bool {
        match self {
            Rule::Life(l) => l.has_map,
            Rule::Price { has_map, .. } => *has_map,
            _ => false,
        }
    }
}

struct Entry {
    rule: Rule,
    order: u64,
    live: LiveKey,
}

/// The rules of every running mod, and which kinds' tables to make again.
pub(crate) struct RulesService {
    rules: Slots<Entry>,
    added: u64,
    dirty: Vec<Kind>,
    published: Vec<Kind>,
    gifts_published: bool,
    map_published: bool,
    /// The last map read out of a load: the one a load leaves.
    map_before: Option<String>,
    rewards_told: u32,
    /// The game's actors ([`game_core::songs::actor_names`]), read at the first placement reward: `Some(None)` when
    /// there was no table to read.
    actors: Option<Option<Rc<Vec<Vec<u8>>>>>,
}

impl Default for RulesService {
    fn default() -> Self {
        let cap = RULES_MAX
            + game_core::layout::rewards::REWARDS_MAX
            + game_core::layout::skips::SKIPS_MAX
            + game_core::layout::rewards::PRICES_MAX
            + SCALES_MAX
            + game_core::layout::rewards::BOTTLES_MAX;
        Self {
            rules: Slots::new(HandleType::Rule, cap),
            added: 0,
            dirty: Vec::new(),
            published: Vec::new(),
            gifts_published: false,
            map_published: false,
            map_before: None,
            rewards_told: 0,
            actors: None,
        }
    }
}

impl RulesService {
    fn count(&self, owner: &ModId, kind: Kind) -> usize {
        self.rules.iter().filter(|(_, o, e)| *o == owner && e.rule.kind() == kind).count()
    }

    fn count_all(&self, kind: Kind) -> usize {
        self.rules.iter().filter(|(_, _, e)| e.rule.kind() == kind).count()
    }

    fn mark(&mut self, kind: Kind) {
        if !self.dirty.contains(&kind) {
            self.dirty.push(kind);
        }
    }
}

/// An actor type's name: a word of letters, digits and _, as the game names its actors.
fn word_ok(s: &str, cap: usize) -> bool {
    !s.is_empty() && s.len() <= cap && s.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_')
}

/// A location as `items.checked` names it (`map/id`), or its id alone: the id, `None` when it is not one (or is 0).
#[must_use]
pub fn location_id(s: &str) -> Option<u64> {
    let (map, id) = s.rsplit_once('/').unwrap_or(("", s));
    if id.len() != 16 || !(map.is_empty() || word_ok(map, 64)) || s.contains("//") {
        return None;
    }
    u64::from_str_radix(id, 16).ok().filter(|&v| v != 0)
}

/// A placement's id as `read.placements` and `items.checked` give it: 16 hex digits, a `0x` before them or a `map/`
/// taken.
#[must_use]
pub fn placement_id(s: &str) -> Option<u64> {
    let s = s.strip_prefix("0x").or_else(|| s.strip_prefix("0X")).unwrap_or(s);
    location_id(s)
}

/// Why a placement's reward of `item` is refused: the game's actor table has no such actor (`known`, the table's
/// keys in byte order; `None`: no table, nothing refused). A chest given an item the game cannot make has nothing in
/// it, and stays shut. A dungeon's item by Longshot's name (`Item_Dungeon_SmallKey_ForestTemple`) is the game's own
/// item of its kind to the chest (`Item_Dungeon_SmallKey`), counted for the dungeon it names when given.
fn reward_item_refused(known: Option<&[Vec<u8>]>, item: &str) -> Option<ApiError> {
    let actor = match game_core::items::dungeon_kind(item) {
        Some(kind) => kind.actor(),
        None => item,
    };
    if known?.binary_search_by(|k| k.as_slice().cmp(actor.as_bytes())).is_ok() {
        return None;
    }
    let why = if actor != item {
        format!(
            "{item:?} is a dungeon's item, which a chest makes as the game's own {actor}, and this game has no actor of \
             that name (its actor table, the mods' own items with it)"
        )
    } else if item.starts_with("Item_Dungeon_") {
        format!(
            "{item:?} is no item of the game's, nor a dungeon's item by Longshot's name \
             (Item_Dungeon_<Map|Compass|BossKey|SmallKey>_<dungeon>, as Item_Dungeon_SmallKey_ForestTemple)"
        )
    } else {
        format!(
            "{item:?} is not an actor of this game (its actor table) nor one a mod's content declared: a chest could not make it"
        )
    };
    Some(arg(why))
}

/// Why a reward of a dungeon's item by Longshot's name is refused: the player's game has no flag of that dungeon's
/// (`known`, [`game_core::items::dungeon_known`]; `None`: no such name, or no game data yet to ask, nothing refused).
fn dungeon_name_refused(item: &str, known: Option<bool>) -> Option<ApiError> {
    (known == Some(false)).then(|| {
        arg(format!(
            "{item:?} names a dungeon this game has no flags of (its DungeonInfo.<dungeon>): no dungeon could count it"
        ))
    })
}

fn item_ok(s: &str) -> bool {
    !s.is_empty() && s.len() < game_core::layout::rewards::ITEM_CAP && game_core::items::name_ok(s)
}

fn arg(m: impl Into<String>) -> ApiError {
    ApiError::argument(m)
}

/// The scale, add, min and max of a life rule checked into `g`; `lo`: the least min and max.
fn life_amounts(
    g: &mut LifeRule,
    scale: Option<f64>,
    add: Option<i64>,
    min: Option<i64>,
    max: Option<i64>,
    lo: i64,
) -> ApiResult<()> {
    if let Some(s) = scale {
        if !(0.0..=RULE_LIMIT as f64).contains(&s) {
            return Err(arg(format!("a rule's scale is 0 to {RULE_LIMIT}, not {s}")));
        }
        g.has_scale = true;
        g.scale = s;
    }
    if let Some(a) = add {
        if !(-RULE_LIMIT..=RULE_LIMIT).contains(&a) {
            return Err(arg(format!("a rule's add is -{RULE_LIMIT} to {RULE_LIMIT}, not {a}")));
        }
        g.has_add = true;
        g.add = a as i32;
    }
    if let Some(m) = min {
        if !(lo..=RULE_LIMIT).contains(&m) {
            return Err(arg(format!("a rule's min is {lo} to {RULE_LIMIT}, not {m}")));
        }
        g.has_min = true;
        g.min = m as i32;
    }
    if let Some(m) = max {
        if !(lo..=RULE_LIMIT).contains(&m) {
            return Err(arg(format!("a rule's max is {lo} to {RULE_LIMIT}, not {m}")));
        }
        g.has_max = true;
        g.max = m as i32;
    }
    Ok(())
}

fn hash(s: &str) -> u32 {
    game_core::flags::hash(s.as_bytes())
}

impl Services {
    /// A rule kept for the calling mod: its handle. `per_mod`: the most of this kind a mod holds (`None`: no limit
    /// of its own), `all`: the most of every mod's.
    fn rule_add(
        &self,
        cx: &CallCx<'_>,
        rule: Rule,
        per_mod: Option<(usize, &str)>,
        all: (usize, &str),
        claim: Option<&str>,
    ) -> ApiResult<Handle> {
        let main = cx.main()?;
        let id = cx.mod_id.clone();
        let kind = rule.kind();
        let first = {
            let r = self.rules.borrow();
            let mine = r.count(&id, kind);
            if let Some((n, why)) = per_mod
                && mine >= n
            {
                return Err(ApiError::limit(why.to_owned()));
            }
            if r.count_all(kind) >= all.0 {
                return Err(ApiError::limit(all.1.to_owned()));
            }
            mine == 0
        };
        // (the mod's first of a claimed kind: the claim, once)
        if first && let Some(c) = claim {
            self.claims.borrow_mut().take(main, id.as_str(), c)?;
        }
        let h = {
            let mut r = self.rules.borrow_mut();
            r.added += 1;
            let order = r.added;
            let h = r.rules.insert(&id, Entry { rule, order, live: LiveKey::default() });
            if h.is_some() {
                r.mark(kind);
            }
            h
        };
        let Some(h) = h else {
            if first && let Some(c) = claim {
                self.claims.borrow_mut().release(main, id.as_str(), c);
            }
            return Err(ApiError::limit("no room for another rule now"));
        };
        let owner = id.clone();
        let live = self.live_add(main, &id, format!("a rule ({kind:?})"), move |s, main| {
            s.rule_drop(main, &owner, h);
        });
        if let Some(e) = self.rules.borrow_mut().rules.get_mut(&id, h) {
            e.live = live;
        }
        Ok(h)
    }

    /// The game's actors, read once (at the first placement reward, the mods' content in the RomFS by then); `None`
    /// when there is no table to read, or the RomFS is not ready (read again at the next).
    fn game_actors(&self) -> Option<Rc<Vec<Vec<u8>>>> {
        if let Some(a) = &self.rules.borrow().actors {
            return a.clone();
        }
        if !host_sys::romfs::ready() {
            return None;
        }
        let t0 = host_sys::time::now_ns();
        let a = game_core::songs::actor_names().map(Rc::new);
        host_sys::log::info(&format!(
            "script runtime: rewards: the game's actors read for the rewards' items ({}, {:.1} ms)",
            a.as_ref().map_or_else(|| "no table".to_owned(), |a| format!("{} actors", a.len())),
            (host_sys::time::now_ns() - t0) as f64 / 1e6
        ));
        self.rules.borrow_mut().actors = Some(a.clone());
        a
    }

    /// A rule taken out: its live key; the kind's claim given back with its last.
    fn rule_drop(&self, main: &MainThread, id: &ModId, h: Handle) -> Option<LiveKey> {
        let (kind, live, last) = {
            let mut r = self.rules.borrow_mut();
            let e = r.rules.remove(id, h)?;
            let kind = e.rule.kind();
            r.mark(kind);
            (kind, e.live, r.count(id, kind) == 0)
        };
        let claim = match kind {
            Kind::Reward => Some(REWARD_CLAIM),
            Kind::Price => Some(PRICE_CLAIM),
            _ => None,
        };
        if last && let Some(c) = claim {
            self.claims.borrow_mut().release(main, id.as_str(), c);
        }
        Some(live)
    }

    /// The rules of a kind, running mods in load order, each mod's in the order added.
    fn rules_of(&self, kind: Kind) -> Vec<Rule> {
        let order = Rc::clone(&self.load_order.borrow());
        let r = self.rules.borrow();
        let mut out = Vec::new();
        for id in order.iter() {
            let mut mine: Vec<&Entry> =
                r.rules.iter().filter(|(_, o, e)| *o == id && e.rule.kind() == kind).map(|(_, _, e)| e).collect();
            mine.sort_by_key(|e| e.order);
            out.extend(mine.into_iter().map(|e| e.rule.clone()));
        }
        out
    }

    /// The rules' frame, after `update`: each changed kind's table made and published; the host's map for the rules
    /// that name one.
    pub(crate) fn rules_step(&mut self, _main: &MainThread) {
        {
            let r = self.rules.get_mut();
            if r.published.contains(&Kind::Reward) && game_core::rewards::given() != r.rewards_told {
                r.rewards_told = game_core::rewards::given();
                host_sys::log::info(&format!("script runtime: {} placements' drops rewarded so far", r.rewards_told));
            }
        }
        let dirty = std::mem::take(&mut self.rules.get_mut().dirty);
        let mut again = Vec::new();
        for kind in dirty {
            let rules = self.rules_of(kind);
            let r = self.rules.get_mut();
            if rules.is_empty() && !r.published.contains(&kind) {
                continue;
            }
            let ok = match kind {
                Kind::Life => {
                    let t: Vec<LifeRule> =
                        rules.iter().filter_map(|x| if let Rule::Life(l) = x { Some(*l) } else { None }).collect();
                    game_core::rules::life_set(&t).is_ok()
                }
                Kind::Reward => {
                    let drops: Vec<Reward> =
                        rules.iter().filter_map(|x| if let Rule::Reward(d) = x { Some(*d) } else { None }).collect();
                    let gifts: Vec<Gift> =
                        rules.iter().filter_map(|x| if let Rule::Gift(g) = x { Some(*g) } else { None }).collect();
                    // (a dungeon's item by Longshot's name by place: in the gifts' table, apart from the gifts, so the
                    // place's reward wins over any gift and the gifts' bound never drops it)
                    let places = game_core::rewards::dungeon_places(&drops);
                    // (the gifts' table only once a gift was ever made: a mod of other drops alone publishes none)
                    let any = !gifts.is_empty() || !places.is_empty();
                    let gifts_ok = if !any && !r.gifts_published {
                        true
                    } else {
                        game_core::rewards::gifts_set(&gifts, &places).is_ok()
                    };
                    if gifts_ok {
                        r.gifts_published = any;
                    }
                    game_core::rewards::set(&drops).is_ok() && gifts_ok
                }
                Kind::Skip => {
                    let mut names: Vec<String> = Vec::new();
                    for x in &rules {
                        if let Rule::Skip(n) = x
                            && !names.contains(n)
                        {
                            names.push(n.clone());
                        }
                    }
                    game_core::skips::set(&names).is_ok()
                }
                Kind::Price => {
                    let t: Vec<Price> = rules
                        .iter()
                        .filter_map(|x| if let Rule::Price { price, .. } = x { Some(*price) } else { None })
                        .collect();
                    game_core::rewards::prices_set(&t).is_ok()
                }
                Kind::Scale(k) => {
                    let t: Vec<game_core::rules::ScaleRule> =
                        rules.iter().filter_map(|x| if let Rule::Scale(_, s) = x { Some(*s) } else { None }).collect();
                    game_core::rules::scale_set(k, &t).is_ok()
                }
                Kind::Bottle => {
                    let t: Vec<Bottle> =
                        rules.iter().filter_map(|x| if let Rule::Bottle(b) = x { Some(*b) } else { None }).collect();
                    game_core::rewards::bottles_set(&t).is_ok()
                }
            };
            if ok {
                r.published.retain(|k| *k != kind);
                if !rules.is_empty() {
                    r.published.push(kind);
                }
            } else {
                // (not now, or out of memory: tried again next frame)
                again.push(kind);
            }
        }
        for k in again {
            self.rules.get_mut().mark(k);
        }
        let need = {
            let r = self.rules.get_mut();
            r.rules.iter().any(|(_, _, e)| e.rule.needs_map())
        };
        self.rules_map(need);
    }

    /// The host's map for the rules that name one: out of a load the current map, during one the map being loaded
    /// when the game has it, else none until the load ends; "" when no such rule runs.
    fn rules_map(&mut self, need: bool) {
        let r = self.rules.get_mut();
        if !need && !r.map_published {
            return;
        }
        let mut map = String::new();
        if need && let Some(mgr) = game_core::flags::GameData::current() {
            let current = game_core::state::map(mgr).unwrap_or_default();
            let loading = game_core::state::loading(mgr) == Some(true);
            let reserved =
                if loading { game_core::state::reserved_map(mgr).unwrap_or_default() } else { String::new() };
            if !loading {
                r.map_before = Some(current.clone());
            }
            map = game_core::rules::map_pick(loading, &reserved, &current, r.map_before.as_deref());
        }
        game_core::rules::map_set(&map);
        r.map_published = need;
    }
}

impl RulesApi for Services {
    fn remove(&self, cx: &mut CallCx<'_>, rule: Handle) -> ApiResult<bool> {
        let main = cx.main()?;
        match self.rule_drop(main, cx.mod_id, rule) {
            Some(live) => {
                self.live_end(live);
                Ok(true)
            }
            None => Ok(false),
        }
    }
}

impl DamageRulesApi for Services {
    fn add(&self, cx: &mut CallCx<'_>, binding: DamageRulesBinding, rule: &DamageRule) -> ApiResult<Handle> {
        let mut g = LifeRule {
            side: if binding == DamageRulesBinding::RulesDamageTaken { Side::Taken } else { Side::Dealt },
            last: rule.last.unwrap_or(false),
            ..LifeRule::default()
        };
        life_amounts(&mut g, rule.scale, rule.add, rule.min, rule.max, 0)?;
        if let Some(w) = &rule.r#where {
            if let Some(t) = &w.target {
                if !word_ok(t, TYPE_MAX) {
                    return Err(arg(format!(
                        "a rule's where.target is an actor's type, a word of up to {TYPE_MAX} letters, digits and _ (as `Enemy_Octorok`)"
                    )));
                }
                g.has_target = true;
                g.target_hash = hash(t);
            }
            if let Some(d) = w.damage_type {
                // (the schema's name is the game's with its first letter lowered)
                let name = d.name();
                let game = name[..1].to_uppercase() + &name[1..];
                g.has_damage_type = true;
                g.damage_types = game_core::rules::damage_type_bit(&game).unwrap_or(0);
            }
            if let Some(k) = w.source_kind {
                g.has_source_kind = true;
                g.source_kind = if k == DamageSourceKind::Player { SourceKind::Player } else { SourceKind::Other };
            }
            if let Some(s) = &w.source {
                if s.r#type.as_deref().is_some_and(|t| !word_ok(t, TYPE_MAX))
                    || s.owner.as_deref().is_some_and(|t| !word_ok(t, TYPE_MAX))
                {
                    return Err(arg(format!(
                        "a rule's where.source.type and .owner are actors' types, words of up to {TYPE_MAX} letters, digits and _ (as `Enemy_Octorok`)"
                    )));
                }
                if let Some(t) = &s.r#type {
                    g.has_source_type = true;
                    g.source_type_hash = hash(t);
                }
                if let Some(o) = &s.owner {
                    g.has_source_owner = true;
                    g.source_owner_hash = hash(o);
                }
            }
            if let Some(d) = &w.damage {
                let bad = |v: Option<i64>| v.is_some_and(|v| !(0..=i64::from(i32::MAX)).contains(&v));
                if bad(d.min) || bad(d.max) {
                    return Err(arg("a rule's where.damage is a range of hits from 0, in quarter hearts"));
                }
                if let Some(m) = d.min {
                    g.has_damage_min = true;
                    g.damage_min = m as i32;
                }
                if let Some(m) = d.max {
                    g.has_damage_max = true;
                    g.damage_max = m as i32;
                }
            }
        }
        self.life_rule_add(cx, g)
    }
}

impl Services {
    fn life_rule_add(&self, cx: &CallCx<'_>, g: LifeRule) -> ApiResult<Handle> {
        let per = format!("a mod may have {RULES_PER_MOD} rules at once (remove one first)");
        let all = format!("the mods together have {RULES_MAX} rules: no more can be added now");
        self.rule_add(cx, Rule::Life(g), Some((RULES_PER_MOD, &per)), (RULES_MAX, &all), None)
    }

    fn scale_add(
        &self,
        cx: &CallCx<'_>,
        kind: ScaleKind,
        scale: f64,
        limit: f64,
        key: Option<u32>,
    ) -> ApiResult<Handle> {
        if !(0.0..=limit).contains(&scale) {
            return Err(arg(format!("a rule's scale is 0 to {limit}, not {scale}")));
        }
        let rule = game_core::rules::ScaleRule { scale, has_key: key.is_some(), key: key.unwrap_or(0) };
        let per = format!("a mod may have {SCALES_PER_MOD} heal, fall and rupee rules at once (remove one first)");
        // (the three kinds share one pool: counted together)
        let id = cx.mod_id;
        let all_kinds = ScaleKind::ALL.map(Kind::Scale);
        {
            let r = self.rules.borrow();
            let mine: usize = all_kinds.iter().map(|k| r.count(id, *k)).sum();
            let all: usize = all_kinds.iter().map(|k| r.count_all(*k)).sum();
            if mine >= SCALES_PER_MOD {
                return Err(ApiError::limit(per));
            }
            if all >= SCALES_MAX {
                return Err(ApiError::limit(format!(
                    "no room for another heal, fall or rupee rule now ({SCALES_MAX} at most)"
                )));
            }
        }
        self.rule_add(cx, Rule::Scale(kind, rule), None, (usize::MAX, ""), None)
    }
}

impl RulesActorLifeApi for Services {
    fn add(&self, cx: &mut CallCx<'_>, rule: &ActorLifeRule) -> ApiResult<Handle> {
        let mut g = LifeRule { side: Side::Spawn, ..LifeRule::default() };
        life_amounts(&mut g, rule.scale, rule.add, rule.min, rule.max, 1)?;
        if let Some(w) = &rule.r#where {
            if let Some(t) = &w.target {
                if !word_ok(t, TYPE_MAX) {
                    return Err(arg(format!(
                        "a rule's where.target is an actor's type, a word of up to {TYPE_MAX} letters, digits and _ (as `Enemy_Octorok`)"
                    )));
                }
                g.has_target = true;
                g.target_hash = hash(t);
            }
            if let Some(m) = &w.map {
                if !word_ok(m, 63) {
                    return Err(arg("an actor-life rule's where.map is a map's name (as state().map gives it)"));
                }
                g.has_map = true;
                g.map_hash = hash(m);
            }
            if let Some(p) = &w.placement {
                g.placement = placement_id(p).ok_or_else(|| {
                    arg("an actor-life rule's where.placement is a placement's id (16 hex digits, not all 0)")
                })?;
                g.has_placement = true;
            }
        }
        self.life_rule_add(cx, g)
    }
}

impl RulesRewardsApi for Services {
    fn add(&self, cx: &mut CallCx<'_>, rule: &RewardRule) -> ApiResult<Handle> {
        let shape = || arg("a reward is { where: { location } or { gives, map?, giver? }, give: { item } }");
        let w = rule.r#where.as_ref().ok_or_else(shape)?;
        let give = rule.give.as_ref().ok_or_else(shape)?;
        let item = give.item.as_deref().ok_or_else(shape)?;
        let gift = w.gives.is_some();
        if w.location.is_some() == gift || (!gift && (w.map.is_some() || w.giver.is_some())) {
            return Err(shape());
        }
        if !item_ok(item) {
            return Err(arg(format!(
                "a reward's give.item is an item by its actor's name (as Item_Bomb), up to {} bytes",
                game_core::layout::rewards::ITEM_CAP - 1
            )));
        }
        // (a dungeon's item by Longshot's name of no dungeon of the player's game: its give would find no flag)
        if let Some(e) = dungeon_name_refused(item, game_core::items::dungeon_known(item)) {
            return Err(e);
        }
        let r = if gift {
            let gives = w.gives.as_deref().unwrap_or_default();
            if !item_ok(gives) {
                return Err(arg("a reward's where.gives is an item by its actor's name (as Item_Melody_SariaSong)"));
            }
            // (a dungeon's item by Longshot's name, in place of any item: no actor has that name, so the action
            // gives the game's own item of its kind, and the named dungeon's flags are given, game_core::rewards::gift)
            let mut g = Gift {
                giver: 0,
                map: MapName::EMPTY,
                gives: ItemName::new(gives),
                item: ItemName::new(item),
                count: 0,
                text: game_core::rewards::GIFT_TEXT_ITEM,
            };
            if let Some(m) = &w.map {
                if !word_ok(m, game_core::layout::rewards::MAP_CAP - 1) {
                    return Err(arg("a reward's where.map is a map's name (as state().map gives it)"));
                }
                g.map = MapName::new(m);
            }
            if let Some(gv) = &w.giver {
                g.giver = location_id(gv)
                    .ok_or_else(|| arg("a reward's where.giver is a placement's id (16 hex digits, not all 0)"))?;
            }
            if let Some(c) = give.count {
                let max = game_core::layout::rewards::GIFT_COUNT_MAX;
                if !(1..=i64::from(max)).contains(&c) {
                    return Err(arg(format!("a reward's give.count is 1 to {max}, not {c}")));
                }
                g.count = c as i32;
            }
            match give.text.as_deref() {
                None => {}
                Some("keep") => g.text = game_core::rewards::GIFT_TEXT_KEEP,
                Some(t) => return Err(arg(format!("a reward's give.text is \"keep\" or left out, not {t:?}"))),
            }
            Rule::Gift(g)
        } else {
            if give.count.is_some() {
                return Err(arg(
                    "a reward's give.count is for an event's give (where.gives) only: a placement gives one of its item, so give a bundle item for more",
                ));
            }
            if give.text.is_some() {
                return Err(arg(
                    "a reward's give.text is for an event's give (where.gives) only: a placement's item is made as the reward's, its texts with it",
                ));
            }
            let id = w.location.as_deref().and_then(location_id).ok_or_else(|| {
                arg("a reward's where.location is a place as items.checked names it (map/id: the id 16 hex digits, not all 0), or its id alone")
            })?;
            // (a mod's own item or actor is in no RomFS table: its content is patched in as the game loads)
            if !self.content_declares(item)
                && let Some(e) = reward_item_refused(self.game_actors().as_deref().map(Vec::as_slice), item)
            {
                return Err(e);
            }
            Rule::Reward(Reward { id, item: ItemName::new(item) })
        };
        let max = game_core::layout::rewards::REWARDS_MAX;
        let per = format!("a mod may have {max} rewards at once (remove one first)");
        self.rule_add(cx, r, Some((max, &per)), (max, "no room for another reward now"), Some(REWARD_CLAIM))
    }
}

impl RulesSkipsApi for Services {
    fn add(&self, cx: &mut CallCx<'_>, rule: &SkipRule) -> ApiResult<Handle> {
        let cap = game_core::layout::skips::NAME_CAP;
        let e = rule.event.as_deref().unwrap_or_default();
        if !word_ok(e, cap - 1) {
            return Err(arg(format!(
                "a skip is {{ event }}: the event's name, 1 to {} letters, digits and _",
                cap - 1
            )));
        }
        let per = format!("a mod may skip {SKIPS_PER_MOD} events at once (remove one first)");
        let all = format!(
            "no room for another skip now ({} skips at most, every mod's)",
            game_core::layout::skips::SKIPS_MAX
        );
        self.rule_add(
            cx,
            Rule::Skip(e.to_owned()),
            Some((SKIPS_PER_MOD, &per)),
            (game_core::layout::skips::SKIPS_MAX, &all),
            None,
        )
    }
}

impl RulesPricesApi for Services {
    fn add(&self, cx: &mut CallCx<'_>, rule: &PriceRule) -> ApiResult<Handle> {
        let shape = || arg("a price is { where: { item?, map?, giver? } (one of them at least), price }");
        let w = rule.r#where.as_ref().ok_or_else(shape)?;
        let price = rule.price.ok_or_else(shape)?;
        if w.item.is_none() && w.map.is_none() && w.giver.is_none() {
            return Err(shape());
        }
        let max = game_core::layout::rewards::PRICE_MAX;
        if !(0..=i64::from(max)).contains(&price) {
            return Err(arg(format!("a price is 0 to {max} rupees, not {price}")));
        }
        let mut p = Price { item: ItemName::EMPTY, map: 0, price: price as u32, giver: 0 };
        if let Some(i) = &w.item {
            if !item_ok(i) {
                return Err(arg("a price's where.item is an item by its actor's name (as Item_Shield_Deku)"));
            }
            p.item = ItemName::new(i);
        }
        if let Some(m) = &w.map {
            if !word_ok(m, 63) {
                return Err(arg("a price's where.map is a map's name (as state().map gives it)"));
            }
            p.map = hash(m);
        }
        if let Some(g) = &w.giver {
            p.giver = placement_id(g)
                .ok_or_else(|| arg("a price's where.giver is a placement's id (16 hex digits, not all 0)"))?;
        }
        let n = game_core::layout::rewards::PRICES_MAX;
        let per = format!("a mod may have {n} prices at once (remove one first)");
        self.rule_add(
            cx,
            Rule::Price { price: p, has_map: w.map.is_some() },
            Some((n, &per)),
            (n, "no room for another price now"),
            Some(PRICE_CLAIM),
        )
    }
}

impl RulesHealsApi for Services {
    fn add(&self, cx: &mut CallCx<'_>, rule: &ScaleRule) -> ApiResult<Handle> {
        let s = rule.scale.ok_or_else(|| arg("a heal rule is { scale }"))?;
        self.scale_add(cx, ScaleKind::Heal, s, 100.0, None)
    }
}

impl RulesFallsApi for Services {
    fn add(&self, cx: &mut CallCx<'_>, rule: &ScaleRule) -> ApiResult<Handle> {
        let s = rule.scale.ok_or_else(|| arg("a fall rule is { scale }"))?;
        self.scale_add(cx, ScaleKind::Fall, s, 100.0, None)
    }
}

impl RulesRupeesApi for Services {
    fn add(&self, cx: &mut CallCx<'_>, rule: &RupeeRule) -> ApiResult<Handle> {
        let s = rule.scale.ok_or_else(|| arg("a rupee rule is { scale, where?: { reason? } }"))?;
        let key = match rule.r#where.as_ref().and_then(|w| w.reason) {
            None => None,
            // (the game's number of the reason: the site compares the pouch's add's own)
            Some(r) => Some(super::items::reason_game_value(r).ok_or_else(|| {
                arg("a rupee rule's where.reason is a reason the pouch's add gives (not learned or unknown)")
            })?),
        };
        self.scale_add(cx, ScaleKind::Rupees, s, 10.0, key)
    }
}

impl RulesBottlesApi for Services {
    fn add(&self, cx: &mut CallCx<'_>, rule: &BottleRule) -> ApiResult<Handle> {
        let shape = || arg("a bottle rule is { where: { gives }, give: { item } }: contents by their pouch names");
        let gives = rule.r#where.as_ref().and_then(|w| w.gives.as_deref()).ok_or_else(shape)?;
        let item = rule.give.as_ref().and_then(|g| g.item.as_deref()).ok_or_else(shape)?;
        if !item_ok(gives) || !item_ok(item) {
            return Err(shape());
        }
        let per = format!("a mod may have {BOTTLES_PER_MOD} bottle rules at once (remove one first)");
        let max = game_core::layout::rewards::BOTTLES_MAX;
        self.rule_add(
            cx,
            Rule::Bottle(Bottle { gives: ItemName::new(gives), item: ItemName::new(item) }),
            Some((BOTTLES_PER_MOD, &per)),
            (max, "no room for another bottle rule now"),
            None,
        )
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::call::{CallHost, HeapCharge, HeapCounter, Settlements};
    use crate::disk::MemDisk;
    use crate::error::ErrorClass;
    use crate::value::{CallbackId, Value};
    use std::sync::Arc;

    struct Host(Arc<Settlements>);

    impl CallHost for Host {
        fn promise(&mut self) -> crate::call::Promise {
            self.0.promise(1)
        }
        fn call_now(&mut self, _cb: CallbackId) -> ApiResult<Value> {
            Err(ApiError::host("none"))
        }
        fn keep(&mut self, _cb: CallbackId) {}
        fn release(&mut self, _cb: CallbackId) {}
        fn charge(&mut self, bytes: usize) -> Option<HeapCharge> {
            HeapCharge::take(&HeapCounter::new(1 << 20), bytes)
        }
        fn fault(&mut self, _at: &str, _what: &str) {}
    }

    /// A reward of `item` for the place `id`.
    fn reward(id: &str, item: &str) -> RewardRule {
        RewardRule {
            r#where: Some(crate::bindings::RewardWhere { location: Some(id.into()), ..Default::default() }),
            give: Some(crate::bindings::RewardGive { item: Some(item.into()), ..Default::default() }),
        }
    }

    /// A chest rewarded with an item the game cannot make has nothing to make, and stays shut (PR 3645's run: a
    /// made-up name in Kokiri Forest's chests). A placement's reward is an item of the game's actor table (the
    /// player's RomFS, a mod's own items in it), the game's own dungeon key among them, or a dungeon's item by
    /// Longshot's name, which the chest makes as the game's own item of its kind (when the table has it); a made-up
    /// name is refused; with no actor table to read, nothing is refused.
    #[test]
    fn a_reward_by_place_is_an_actor_of_the_game() {
        host_sys::fake::reset();
        host_sys::fake::put_romfs(
            "RSDB/ActorInfo.Product.100.rstbl.byml.zs",
            &game_core::songs::fake::table(&["Item_Boomerang", "Item_Dungeon_SmallKey"]),
        );
        let main = MainThread::for_tests();
        let s = Services::for_tests(Arc::new(MemDisk::new()));
        let id = ModId::new("a/rando");
        let mut h = Host(Arc::default());
        let mut cx = CallCx::on_main(&main, &id, &mut h);
        let add = |cx: &mut CallCx<'_>, item: &str| RulesRewardsApi::add(&s, cx, &reward("00a1b2c3d4e5f607", item));
        assert!(add(&mut cx, "Item_Boomerang").is_ok());
        assert!(add(&mut cx, "Item_Dungeon_SmallKey").is_ok(), "the game's own dungeon key");
        let e = add(&mut cx, "Item_NoSuchThing").expect_err("a made-up item");
        assert_eq!(e.class, ErrorClass::Argument);
        assert!(e.message.contains("Item_NoSuchThing"), "{}", e.message);
        assert!(
            add(&mut cx, "Item_Dungeon_SmallKey_ForestTemple").is_ok(),
            "Longshot's name of a dungeon's key: the chest makes the game's own key, counted for the Forest Temple"
        );
        let e = add(&mut cx, "Item_Dungeon_Map_ForestTemple").expect_err("the game has no map actor here");
        assert_eq!(e.class, ErrorClass::Argument);
        assert!(e.message.contains("Item_Dungeon_Map"), "{}", e.message);
        // (an event's gift is not a chest's: unchanged)
        let gift = RewardRule {
            r#where: Some(crate::bindings::RewardWhere { gives: Some("Item_Bomb".into()), ..Default::default() }),
            give: Some(crate::bindings::RewardGive { item: Some("Item_Boomerang".into()), ..Default::default() }),
        };
        assert!(RulesRewardsApi::add(&s, &mut cx, &gift).is_ok());
        // (a gift of a dungeon's item by Longshot's name, in place of the game's own item of its kind or of any other:
        // the event gives the game's item of the kind, #3924)
        let dungeon_gift = |gives: &str| RewardRule {
            r#where: Some(crate::bindings::RewardWhere { gives: Some(gives.into()), ..Default::default() }),
            give: Some(crate::bindings::RewardGive {
                item: Some("Item_Dungeon_SmallKey_ForestTemple".into()),
                ..Default::default()
            }),
        };
        assert!(RulesRewardsApi::add(&s, &mut cx, &dungeon_gift("Item_Dungeon_SmallKey")).is_ok());
        assert!(RulesRewardsApi::add(&s, &mut cx, &dungeon_gift("Item_Bomb")).is_ok(), "in place of a bomb");

        host_sys::fake::reset();
        let s = Services::for_tests(Arc::new(MemDisk::new()));
        let id = ModId::new("a/other");
        let mut h = Host(Arc::default());
        let mut cx = CallCx::on_main(&main, &id, &mut h);
        let r = RulesRewardsApi::add(&s, &mut cx, &reward("00a1b2c3d4e5f607", "Item_NoSuchThing"));
        assert!(r.is_ok(), "no actor table to read: nothing refused");
    }

    /// An event's give names its gift's item in its item-get texts unless `give.text` is "keep" (Willow Woods' report,
    /// part 9): "keep" is taken for a gift, any other text is refused, and so is a text on a placement's reward, whose
    /// item is made as the reward's, its texts with it.
    #[test]
    fn a_gifts_text_is_keep_or_left_out() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let s = Services::for_tests(Arc::new(MemDisk::new()));
        let id = ModId::new("a/rando");
        let mut h = Host(Arc::default());
        let mut cx = CallCx::on_main(&main, &id, &mut h);
        let gift = |text: Option<&str>| RewardRule {
            r#where: Some(crate::bindings::RewardWhere { gives: Some("Item_Bomb".into()), ..Default::default() }),
            give: Some(crate::bindings::RewardGive {
                item: Some("Item_Boomerang".into()),
                text: text.map(Into::into),
                ..Default::default()
            }),
        };
        assert!(RulesRewardsApi::add(&s, &mut cx, &gift(None)).is_ok(), "left out: the gift's item's texts");
        assert!(RulesRewardsApi::add(&s, &mut cx, &gift(Some("keep"))).is_ok(), "the game's texts");
        let e = RulesRewardsApi::add(&s, &mut cx, &gift(Some("Keep"))).expect_err("not \"keep\"");
        assert_eq!(e.class, ErrorClass::Argument);
        assert!(e.message.contains("give.text"), "{}", e.message);
        let mut placed = reward("00a1b2c3d4e5f607", "Item_Boomerang");
        placed.give.as_mut().expect("a give").text = Some("keep".into());
        let e = RulesRewardsApi::add(&s, &mut cx, &placed).expect_err("a placement's text");
        assert_eq!(e.class, ErrorClass::Argument);
        assert!(e.message.contains("where.gives"), "{}", e.message);
    }

    /// A gift of a dungeon's item by Longshot's name in place of any item an event gives (#3924: a randomizer's key as
    /// an NPC's prize): accepted for a dungeon of the player's game, with its count; a dungeon the game has no flags of
    /// (a typo) is still refused. A fake game with the Forest Temple's small keys' Int flag alone; made-up addresses.
    #[test]
    fn a_gift_of_a_dungeons_item_in_place_of_any_item_is_taken_and_a_typo_is_not() {
        use game_core::locations::{Location, fake as places};
        use host_sys::fake;
        const HOLDER: u64 = 0x8000_0000;
        const MGR: u64 = 0x8001_0000;
        const ENTRIES: u64 = 0x8002_0000;
        const TABLE: u64 = 0x8003_0000;
        fake::reset();
        places::reset();
        for at in [HOLDER, MGR, ENTRIES, TABLE] {
            fake::map(at, 0x1000);
        }
        fake::write_u64(HOLDER, HOLDER + 0x100);
        fake::write_u64(HOLDER + 0x100, MGR);
        places::set(Location::flags_manager, HOLDER);
        let keys = game_core::flags::hash(b"DungeonInfo.ForestTemple.SmallKeyNum");
        let c = game_core::flags::FlagKind::Int.container();
        fake::write_u32(MGR + c.at + 8, 1);
        fake::write_u64(MGR + c.at + 16, ENTRIES);
        fake::write_u64(MGR + c.at + 24, TABLE);
        fake::write_u32(MGR + c.at + 36, 4);
        fake::write_u32(TABLE + u64::from(keys % 4) * 8, keys);
        assert_eq!(game_core::items::dungeon_known("Item_Dungeon_SmallKey_ForestTemple"), Some(true));

        let main = MainThread::for_tests();
        let s = Services::for_tests(Arc::new(MemDisk::new()));
        let id = ModId::new("a/rando");
        let mut h = Host(Arc::default());
        let mut cx = CallCx::on_main(&main, &id, &mut h);
        let gift = |gives: &str, item: &str, count: Option<i64>| RewardRule {
            r#where: Some(crate::bindings::RewardWhere {
                gives: Some(gives.into()),
                map: Some("KokiriForest".into()),
                ..Default::default()
            }),
            give: Some(crate::bindings::RewardGive { item: Some(item.into()), count, ..Default::default() }),
        };
        let key = "Item_Dungeon_SmallKey_ForestTemple";
        for gives in ["Item_Shield_Deku", "Item_Bomb", "Item_Dungeon_Map", "Item_Dungeon_SmallKey"] {
            let r = RulesRewardsApi::add(&s, &mut cx, &gift(gives, key, None));
            assert!(r.is_ok(), "in place of {gives}: {:?}", r.err().map(|e| e.message));
        }
        assert!(RulesRewardsApi::add(&s, &mut cx, &gift("Item_Bomb", key, Some(3))).is_ok(), "three keys");
        let e = RulesRewardsApi::add(&s, &mut cx, &gift("Item_Bomb", key, Some(0))).expect_err("a count of 0");
        assert_eq!(e.class, ErrorClass::Argument);
        let typo = "Item_Dungeon_SmallKey_ForestTempl";
        let e = RulesRewardsApi::add(&s, &mut cx, &gift("Item_Bomb", typo, None)).expect_err("a typo");
        assert_eq!(e.class, ErrorClass::Argument);
        assert!(e.message.contains(typo), "{}", e.message);
        fake::reset();
        places::reset();
    }

    /// A dungeon's item by Longshot's name of a dungeon the player's game has no flags of (a typo) is refused, as no
    /// give could count it; with no game data yet to ask, nothing is (the game's flags: game-core's tests).
    #[test]
    fn a_dungeon_item_of_no_dungeon_of_the_game_is_refused() {
        let e = dungeon_name_refused("Item_Dungeon_SmallKey_ForestTempl", Some(false)).expect("refused");
        assert_eq!(e.class, ErrorClass::Argument);
        assert!(e.message.contains("Item_Dungeon_SmallKey_ForestTempl"), "{}", e.message);
        assert!(dungeon_name_refused("Item_Dungeon_SmallKey_ForestTemple", Some(true)).is_none());
        assert!(dungeon_name_refused("Item_Dungeon_SmallKey_ForestTempl", None).is_none(), "no game data yet");
    }

    /// A mod's own items reach the game as patches made while it loads, not in its RomFS's actor table (PR 3645's run:
    /// a mod's copy of the blue rupee and of the Boomerang were refused). A reward of an item or actor a mod's content
    /// declared, by its game name, is accepted; one no mod declared still is not.
    #[test]
    fn a_mods_own_item_is_a_reward_by_place() {
        host_sys::fake::reset();
        host_sys::fake::put_romfs(
            "RSDB/ActorInfo.Product.100.rstbl.byml.zs",
            &game_core::songs::fake::table(&["Item_Boomerang", "Obj_Rupee_Blue"]),
        );
        let main = MainThread::for_tests();
        let s = Services::for_tests(Arc::new(MemDisk::new()));
        let mut c = content::plan::Content::new("me/items", "en");
        let rupee = c.declare("item", br#"{"id":"Rupee7","from":"Obj_Rupee_Blue"}"#).expect("an item");
        s.content_added(&ModId::new("me/items"), c);
        let id = ModId::new("a/rando");
        let mut h = Host(Arc::default());
        let mut cx = CallCx::on_main(&main, &id, &mut h);
        let r = RulesRewardsApi::add(&s, &mut cx, &reward("00a1b2c3d4e5f607", &rupee));
        assert!(r.is_ok(), "{rupee}, another mod's item: {r:?}");
        let other = rupee.replace("Rupee7", "Rupee8");
        assert!(RulesRewardsApi::add(&s, &mut cx, &reward("00a1b2c3d4e5f607", &other)).is_err(), "{other}: no mod's");
    }

    #[test]
    fn locations_and_placements_read_as_the_game_names_them() {
        assert_eq!(location_id("Field_Hyrule/00000000000000ff"), Some(0xff));
        assert_eq!(location_id("00000000000000ff"), Some(0xff));
        assert_eq!(location_id("0000000000000000"), None);
        assert_eq!(location_id("bad map/00000000000000ff"), None);
        assert_eq!(placement_id("0x00000000000000Ab"), Some(0xab));
        assert_eq!(placement_id("12"), None);
    }

    #[test]
    fn life_amounts_are_held_to_their_limits() {
        let mut g = LifeRule::default();
        assert!(life_amounts(&mut g, Some(2.0), Some(-3), Some(0), Some(10), 0).is_ok());
        assert!(g.has_scale && g.add == -3 && g.max == 10);
        assert!(life_amounts(&mut g, Some(1001.0), None, None, None, 0).is_err());
        assert!(life_amounts(&mut g, None, None, Some(0), None, 1).is_err(), "an actor's life is at least 1");
    }
}
