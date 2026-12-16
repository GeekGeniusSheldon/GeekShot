//! Calls into the game for the rewards: the pouch's name lookup a bottle's content is numbered by, and the item-get
//! texts' builders a gift's item without such a label is given the game's text back by.

use super::{Caller, GameCallError, func};
use crate::locations::Location;

/// The pouch's name lookup `(pouch, &name)` over the name record at `frame`, run on the stack at `frame`: the
/// content's number, negative for a name the pouch has not.
pub fn bottle_content(caller: &mut impl Caller, frame: u64, pouch: u64) -> Result<i32, GameCallError> {
    let f = func(Location::rules_bottleContent)?;
    // (the number is the function's int: the entry's +0x40, -1 for none)
    Ok(caller.call_at(f, frame, &[pouch, frame])? as i32)
}

/// The item-get message's builder `(out, &name)` (the site rewards.giftMessage's function): the message of the name
/// `slot` points at put in `out`, bit 0 of the answer whether its label was found.
pub fn message_label(caller: &mut impl Caller, out: u64, slot: u64) -> Result<u32, GameCallError> {
    let f = func(Location::rewards_messageLabel)?;
    Ok(caller.call(f, &[out, slot])? as u32)
}

/// The item-get caption's builder `(out, &name, second)` (rewards.giftCaption's function): as [`message_label`], its
/// second form with `second` bit 0.
pub fn caption_label(caller: &mut impl Caller, out: u64, slot: u64, second: u32) -> Result<u32, GameCallError> {
    let f = func(Location::rewards_captionLabel)?;
    Ok(caller.call(f, &[out, slot, u64::from(second)])? as u32)
}
