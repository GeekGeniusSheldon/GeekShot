//! The functions the lifted code's inline sites call while a mod's table is published (the `[[table]]`s of
//! `game/sites/sites.toml`): each is handed the table pointer the site loaded, casts it back to the `game-core` table it was
//! published as, and calls `game-core`'s safe function. A null table (none published) leaves the game's own value.
//!
//! The C names and arguments are the ones the inline sites were written against (host/game/rules.h, rewards.h,
//! actors.h, queries.h on the mod API's branch).

use core::ffi::c_void;

use game_core::actors::{LightTable, WriteTable};
use game_core::anim::{OpTable, RateTable};
use game_core::attach::BindTable;
use game_core::materials::MaterialTable;
use game_core::particles::NameTable;
use game_core::player::PickTable;
use game_core::pose::{HoldTable, PoseTable};
use game_core::queries::AnswerTable;
use game_core::rewards::{BottleTable, GiftTable, PriceTable, RewardTable};
use game_core::rules::{LifeTable, ScaleTable, SpawnTable};
use guest::{Ctx, GuestCtx};

/// The table a site handed over, as the `T` it was published as; `None` for a null one.
///
/// # Safety
///
/// `table` is null or the pointer `game-core` published for this site's table, of type `T`; the publisher keeps it alive
/// while any site can still hold it (readers are counted, retired tables reclaimed after them: `game-sites`).
unsafe fn table<'a, T>(table: *const c_void) -> Option<&'a T> {
    // SAFETY: as the caller promises.
    unsafe { table.cast::<T>().as_ref() }
}

/// The exports of one shape: each casts the table its site loaded back to the type it was published as and calls
/// `game-core`'s function with it. A function with an answer (`-> u32 ... else value`) answers `value`, the game's own,
/// while no table is published; one with none does nothing then; one that also takes its site's context (`g: GuestCtx`)
/// does nothing without it either.
macro_rules! table_fns {
    () => {};
    (
        $(#[$m:meta])* fn $name:ident($t:ident: &$T:ty $(, $a:ident: $at:ty)*) -> u32 { $f:expr } else $keep:expr;
        $($rest:tt)*
    ) => {
        $(#[$m])*
        ///
        /// # Safety
        ///
        #[doc = concat!(
            "`t` is null or the [`", stringify!($T), "`] `game-core` published for this site, kept alive while ",
            "the site can hold it."
        )]
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(_c: *mut Ctx, t: *const c_void $(, $a: $at)*) -> u32 {
            // SAFETY: the site hands the table published for it, of this type.
            match unsafe { table::<$T>(t) } {
                Some($t) => $f,
                None => $keep,
            }
        }
        table_fns!($($rest)*);
    };
    ($(#[$m:meta])* fn $name:ident($t:ident: &$T:ty $(, $a:ident: $at:ty)*) { $f:expr } $($rest:tt)*) => {
        $(#[$m])*
        ///
        /// # Safety
        ///
        #[doc = concat!(
            "`t` is null or the [`", stringify!($T), "`] `game-core` published for this site, kept alive while ",
            "the site can hold it."
        )]
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(_c: *mut Ctx, t: *const c_void $(, $a: $at)*) {
            // SAFETY: the site hands the table published for it, of this type.
            if let Some($t) = unsafe { table::<$T>(t) } {
                $f;
            }
        }
        table_fns!($($rest)*);
    };
    (
        $(#[$m:meta])* fn $name:ident($g:ident: GuestCtx, $t:ident: &$T:ty $(, $a:ident: $at:ty)*) { $f:expr }
        $($rest:tt)*
    ) => {
        $(#[$m])*
        ///
        /// # Safety
        ///
        #[doc = concat!(
            "`t` is null or the [`", stringify!($T), "`] `game-core` published for this site, kept alive while ",
            "the site can hold it; `c` is null or the calling site's own live context."
        )]
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(c: *mut Ctx, t: *const c_void $(, $a: $at)*) {
            // SAFETY: the site hands the table published for it, of this type, and its own live context.
            let (Some($t), Some(mut $g)) = (unsafe { table::<$T>(t) }, unsafe { GuestCtx::from_raw(c) }) else {
                return;
            };
            $f;
        }
        table_fns!($($rest)*);
    };
}

table_fns! {
    /// `rules.lifeHit`: the life to write (`next` as the game had it unless a damage rule applies).
    fn hos_rules_life(t: &LifeTable, target: u64, life: u64, old: u32, next: u32, hit: u32) -> u32 {
        game_core::rules::life(t, target, life, old, next, hit)
    } else next;
}

/// The hit after the rules, for Damage taken's scale.
#[unsafe(no_mangle)]
pub extern "C" fn hos_rules_hit(target: u64, old: u32, hit: u32) -> u32 {
    game_core::rules::hit(target, old, hit)
}

table_fns! {
    /// `rules.lifeInitMax`: the maximum life to store.
    fn hos_rules_spawn_max(t: &SpawnTable, target: u64, cell: u64, value: u32) -> u32 {
        game_core::rules::spawn_max(t, target, cell, value)
    } else value;
}

/// `rules.lifeInit`: the life to store (the table is not read: the maximum's site noted the answer).
#[unsafe(no_mangle)]
pub extern "C" fn hos_rules_spawn_life(_c: *mut Ctx, _t: *const c_void, target: u64, cell: u64, value: u32) -> u32 {
    game_core::rules::spawn_life(target, cell, value)
}

table_fns! {
    /// `rules.heal`, `rules.fall`, `rules.rupees`: the amount to keep.
    fn hos_rules_scale(t: &ScaleTable, key: u32, value: u32) -> u32 {
        game_core::rules::scale(t, key, value)
    } else value;

    /// `rules.price`, `rules.priceOther`: the price a shop asks.
    fn hos_rules_price(t: &PriceTable, node: u64, shop: u64, at: u64, price: u32) -> u32 {
        game_core::rewards::price(t, node, shop, at, price)
    } else price;

    /// `rules.bottle`: the content to fill a bottle with.
    fn hos_rules_bottle(t: &BottleTable, content: u32) -> u32 {
        game_core::rewards::bottle(t, content)
    } else content;

    /// `rewards.drop`, `rewards.dropOther`: what a placement gives, written over the drop's name.
    fn hos_rewards_drop(t: &RewardTable, drop: u64, info: u64) {
        game_core::rewards::drop(t, drop, info)
    }

    /// `rewards.content`: what a placement's actor makes (a game chest's item), by the reward of its place.
    fn hos_rewards_content(t: &RewardTable, node: u64, frame: u64) {
        game_core::rewards::content(t, node, frame)
    }

    /// `rewards.gift`: what an event gives.
    fn hos_rewards_gift(t: &GiftTable, frame: u64, node: u64) {
        game_core::rewards::gift(t, frame, node)
    }
}

/// `rewards.giftCount`: the count of the gift `rewards.gift` wrote for this frame (the table is not read); a dungeon's
/// item by Longshot's name `rewards.gift` found is given here, when the action gives.
///
/// # Safety
///
/// `c` is null or the calling site's own live context.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_rewards_gift_count(c: *mut Ctx, _t: *const c_void, frame: u64, count: u32) -> u32 {
    // SAFETY: the site hands its guest context (the named dungeon's flags are given by the game's flag setters, called
    // on this thread).
    match unsafe { GuestCtx::from_raw(c) } {
        Some(mut g) => game_core::rewards::gift_count_with(&mut g, frame, count),
        None => game_core::rewards::gift_count(frame, count),
    }
}

table_fns! {
    /// `rewards.giftMessage`, `rewards.giftCaption`: an item-get label's name, a gift's item's when a gift changes what
    /// the event gives.
    fn hos_rewards_text(t: &GiftTable, name: u64) {
        game_core::rewards::text_name(t, name)
    }
}

/// `rewards.giftMessageFound`: the message's label looked up; a gift's item without it gets the game's text back
/// (the table is not read).
///
/// # Safety
///
/// `c` is null or the calling site's own live context.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_rewards_text_found(
    c: *mut Ctx,
    _t: *const c_void,
    out: u64,
    name: u64,
    found: u32,
) -> u32 {
    // SAFETY: the site hands its guest context (the builder is called again on this thread).
    match unsafe { GuestCtx::from_raw(c) } {
        Some(mut g) => game_core::rewards::text_found(&mut g, out, name, found),
        None => game_core::rewards::found_alone(name, 0, true, found),
    }
}

/// `rewards.giftCaptionFound`: the caption's label looked up, as [`hos_rewards_text_found`].
///
/// # Safety
///
/// `c` is null or the calling site's own live context.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_rewards_caption_found(
    c: *mut Ctx,
    _t: *const c_void,
    out: u64,
    name: u64,
    second: u32,
    found: u32,
) -> u32 {
    // SAFETY: the site hands its guest context (the builder is called again on this thread).
    match unsafe { GuestCtx::from_raw(c) } {
        Some(mut g) => game_core::rewards::caption_found(&mut g, out, name, second, found),
        None => game_core::rewards::found_alone(name, second, false, found),
    }
}

table_fns! {
    /// `actors.write`: the mods' pending writes to this actor, made the game's own way on this thread.
    fn hos_actor_writes(g: GuestCtx, t: &WriteTable, actor: u64) {
        game_core::actors::site_writes(&mut g, t, actor)
    }

    /// `actors.bind`: the mods' attachments asked for this actor, at the entry of its frame.
    fn hos_actor_binds(g: GuestCtx, t: &BindTable, actor: u64) {
        game_core::attach::site_binds(&mut g, t, actor)
    }

    /// `actors.animate`: the mods' animation plays and variables asked for this actor, made the game's own way on this
    /// thread.
    fn hos_actor_animate(g: GuestCtx, t: &OpTable, actor: u64) {
        game_core::anim::site_animate(&mut g, t, actor)
    }

    /// `actors.animAdvance`: the mods' held slot speeds written in the controller's slots before it advances them.
    fn hos_anim_advance(t: &RateTable, controller: u64) {
        game_core::anim::site_advance(t, controller)
    }

    /// `actors.material`: the materials of this actor's model the mods hide, held hidden or given back, at the entry of
    /// its frame.
    fn hos_actor_materials(g: GuestCtx, t: &MaterialTable, actor: u64) {
        game_core::materials::site_materials(&mut g, t, actor)
    }

    /// `actors.materialSet`: a model unit's material about to be set by its own setter, the game's own change noted;
    /// the value to set (a material a mod holds stays hidden).
    fn hos_material_set(t: &MaterialTable, unit: u64, index: u32, shown: u32) -> u32 {
        u32::from(game_core::materials::site_set(t, unit, index, shown & 1 != 0))
    } else shown;

    /// `actors.hold`: a held actor's update skipped this frame, right after the game rebuilt its frame flags.
    fn hos_actor_hold(t: &HoldTable, actor: u64) {
        game_core::pose::site_hold(t, actor)
    }

    /// `actors.pose`: the mods' poses written in a skeleton's local transforms, before it makes its world matrices.
    fn hos_actor_pose(t: &PoseTable, skeleton: u64) {
        game_core::pose::site_pose(t, skeleton)
    }

    /// `actors.light`: a lit bomb's answer to QueryShootableGetState.
    fn hos_actor_lights(t: &LightTable, slot: u64, state: u32) -> u32 {
        game_core::actors::site_lights(t, slot, state)
    } else state;

    /// `actors.answers.*`: a mod's answer to a behaviour-tree query, at the query's store.
    fn hos_query_answer(t: &AnswerTable, node: u64, answer: u32) -> u32 {
        game_core::queries::site_answer(t, node, answer)
    } else answer;
}

/// `player.lockOnPick`: the node Link's lock-on takes, a mod's preferred target when it is among his candidates.
///
/// # Safety
///
/// `t` is null or the [`PickTable`] `game-core` published for this site, kept alive while the site can hold it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_lock_on_pick(_c: *mut Ctx, t: *const c_void, component: u64, node: u64) -> u64 {
    // SAFETY: the site hands the published player.lockOnPick table.
    match unsafe { table::<PickTable>(t) } {
        Some(t) => game_core::player::site_pick(t, component, node),
        None => node,
    }
}

/// `particles.id`: the pair an effect link makes its effect from, a replacement's when the game has it (called only for a
/// name in the pool of replacement names: the inline C tests that), as `resource | set << 16`.
///
/// # Safety
///
/// `t` is null or the [`NameTable`] `game-core` published for particles.name, kept alive while the site can hold it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_particle_id(
    _c: *mut Ctx,
    t: *const c_void,
    name: u64,
    system: u64,
    resource: u32,
    set: u32,
) -> u32 {
    // SAFETY: the site hands the published particles.name table; only whether there is one is read here.
    match unsafe { table::<NameTable>(t) } {
        Some(_) => game_core::particles::site_id(name, system, resource, set),
        None => (resource & 0xffff) | (set & 0xffff) << 16,
    }
}

/// `particles.name`: the text an effect link plays by, a mod's replacement's or the empty text for an effect a mod hid.
///
/// # Safety
///
/// `t` is null or the [`NameTable`] `game-core` published for this site, kept alive while the site can hold it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_particle_name(_c: *mut Ctx, t: *const c_void, name: u64) -> u64 {
    // SAFETY: the site hands the published particles.name table.
    match unsafe { table::<NameTable>(t) } {
        Some(t) => game_core::particles::site_name(t, name),
        None => name,
    }
}
