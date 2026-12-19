//! The objects a mod holds by handle (an action, an override, a rule, a sound): a table of slots, each with the mod
//! that owns it and a generation, so a handle of a slot used again, or another mod's, is stale.

use std::cmp::Reverse;
use std::collections::BinaryHeap;

use crate::bindings::HandleType;
use crate::call::ModId;
use crate::value::Handle;

struct Slot<T> {
    generation: u32,
    owner: ModId,
    value: T,
}

/// A table of objects held by handle, of one handle type.
pub(crate) struct Slots<T> {
    ty: HandleType,
    items: Vec<Option<Slot<T>>>,
    /// The empty slots below `items.len()`, the lowest on top: an insert takes the lowest, as a walk from the first
    /// would, with no walk (a mod's thousands of world shapes, each added in a frame).
    free: BinaryHeap<Reverse<usize>>,
    generation: u32,
    cap: usize,
}

impl<T> Slots<T> {
    /// A table of at most `cap` objects at once, of handle type `ty`.
    pub(crate) fn new(ty: HandleType, cap: usize) -> Self {
        Self { ty, items: Vec::new(), free: BinaryHeap::new(), generation: 0, cap }
    }

    /// An object put in a free slot for `owner`: its handle, `None` when every slot is taken.
    pub(crate) fn insert(&mut self, owner: &ModId, value: T) -> Option<Handle> {
        let i = match self.free.pop() {
            Some(Reverse(i)) => i,
            None if self.items.len() < self.cap => {
                self.items.push(None);
                self.items.len() - 1
            }
            None => return None,
        };
        // (never 0: a handle of generation 0 is no handle's)
        self.generation = self.generation.wrapping_add(1).max(1);
        self.items[i] = Some(Slot { generation: self.generation, owner: owner.clone(), value });
        Some(Handle { ty: self.ty as u16, id: u32::try_from(i + 1).unwrap_or(u32::MAX), generation: self.generation })
    }

    fn index(&self, h: Handle) -> Option<usize> {
        if h.ty != self.ty as u16 || h.id == 0 {
            return None;
        }
        let i = (h.id - 1) as usize;
        self.items.get(i)?.as_ref().filter(|s| s.generation == h.generation).map(|_| i)
    }

    /// The object of a live handle of `owner`'s.
    pub(crate) fn get(&self, owner: &ModId, h: Handle) -> Option<&T> {
        let i = self.index(h)?;
        self.items[i].as_ref().filter(|s| &s.owner == owner).map(|s| &s.value)
    }

    /// The same, to change.
    pub(crate) fn get_mut(&mut self, owner: &ModId, h: Handle) -> Option<&mut T> {
        let i = self.index(h)?;
        self.items[i].as_mut().filter(|s| &s.owner == owner).map(|s| &mut s.value)
    }

    /// A live handle of `owner`'s taken out: its object.
    pub(crate) fn remove(&mut self, owner: &ModId, h: Handle) -> Option<T> {
        let i = self.index(h)?;
        if self.items[i].as_ref().is_some_and(|s| &s.owner == owner) {
            self.free.push(Reverse(i));
            self.items[i].take().map(|s| s.value)
        } else {
            None
        }
    }

    /// Every object of `owner`'s taken out, with its handle.
    pub(crate) fn remove_owner(&mut self, owner: &ModId) -> Vec<(Handle, T)> {
        let ty = self.ty as u16;
        let mut out = Vec::new();
        for (i, slot) in self.items.iter_mut().enumerate() {
            if slot.as_ref().is_some_and(|s| &s.owner == owner)
                && let Some(s) = slot.take()
            {
                self.free.push(Reverse(i));
                let id = u32::try_from(i + 1).unwrap_or(u32::MAX);
                out.push((Handle { ty, id, generation: s.generation }, s.value));
            }
        }
        out
    }

    /// Every object `keep` refuses taken out (whoever holds it).
    pub(crate) fn retain(&mut self, mut keep: impl FnMut(&T) -> bool) {
        for (i, slot) in self.items.iter_mut().enumerate() {
            if slot.as_ref().is_some_and(|s| !keep(&s.value)) {
                *slot = None;
                self.free.push(Reverse(i));
            }
        }
    }

    /// How many objects `owner` holds.
    pub(crate) fn count_of(&self, owner: &ModId) -> usize {
        self.items.iter().flatten().filter(|s| &s.owner == owner).count()
    }

    /// How many objects are held, all mods together.
    pub(crate) fn len(&self) -> usize {
        self.items.iter().flatten().count()
    }

    /// Every live object, with its handle and owner, in slot order.
    pub(crate) fn iter(&self) -> impl Iterator<Item = (Handle, &ModId, &T)> {
        let ty = self.ty as u16;
        self.items.iter().enumerate().filter_map(move |(i, s)| {
            s.as_ref().map(|s| {
                (
                    Handle { ty, id: u32::try_from(i + 1).unwrap_or(u32::MAX), generation: s.generation },
                    &s.owner,
                    &s.value,
                )
            })
        })
    }

    /// The same, to change.
    pub(crate) fn iter_mut(&mut self) -> impl Iterator<Item = (Handle, &ModId, &mut T)> {
        let ty = self.ty as u16;
        self.items.iter_mut().enumerate().filter_map(move |(i, s)| {
            s.as_mut().map(|s| {
                (
                    Handle { ty, id: u32::try_from(i + 1).unwrap_or(u32::MAX), generation: s.generation },
                    &s.owner,
                    &mut s.value,
                )
            })
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_handle_of_a_slot_used_again_or_of_another_mod_is_stale() {
        let (a, b) = (ModId::new("a/x"), ModId::new("b/x"));
        let mut s: Slots<u8> = Slots::new(HandleType::Action, 2);
        let h1 = s.insert(&a, 1).unwrap();
        let h2 = s.insert(&b, 2).unwrap();
        assert!(s.insert(&a, 3).is_none(), "full");
        assert_eq!(s.get(&a, h1), Some(&1));
        assert_eq!(s.get(&a, h2), None, "another mod's");
        assert_eq!(s.remove(&a, h1), Some(1));
        let h3 = s.insert(&a, 4).unwrap();
        assert_eq!(h3.id, h1.id);
        assert_eq!(s.get(&a, h1), None, "stale: the slot was used again");
        assert_eq!(s.remove_owner(&b).len(), 1);
        assert_eq!(s.len(), 1);
    }

    #[test]
    fn an_insert_takes_the_lowest_empty_slot() {
        let a = ModId::new("a/x");
        let mut s: Slots<u32> = Slots::new(HandleType::Action, 8);
        let h: Vec<Handle> = (0..6).map(|v| s.insert(&a, v).unwrap()).collect();
        assert_eq!(s.remove(&a, h[4]), Some(4));
        assert_eq!(s.remove(&a, h[1]), Some(1));
        s.retain(|v| *v != 3);
        assert_eq!([0, 1, 2, 3].map(|_| s.insert(&a, 9).unwrap().id), [2, 4, 5, 7], "slots 1, 3, 4, then a new one");
        assert_eq!(s.remove(&a, h[4]), None, "stale");
        assert_eq!(s.remove_owner(&a).len(), 7);
        assert_eq!(s.insert(&a, 1).unwrap().id, 1, "the first again");
        assert_eq!(s.len(), 1);
    }
}
