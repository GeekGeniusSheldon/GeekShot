//! The live panes of a pause layout, in the order of its resource's pane names.

use crate::layout::menus as at;
use crate::mem::{self, Field};
use crate::menus::text_at;

pub(super) const DIRTY_RECT: u32 = 4;
pub(super) const NATIVE_WIDTH: Field<f32> = Field::new(0x58);
pub(super) const NATIVE_HEIGHT: Field<f32> = Field::new(0x5c);
pub(super) const NATIVE_SCALE_Y: Field<f32> = Field::new(0x64);

pub(super) fn resize(pane: u64, field: Field<f32>, value: f32, dirty: u32) {
    if field.read(pane) != Some(value) && field.write(pane, value) {
        mark(pane, dirty);
    }
}

/// Move a native pane and ask the game to propagate its new transform to its children.
pub(super) fn move_x(pane: u64, x: f32) -> bool {
    if !at::OVERLAY_LOCAL_X.write(pane, x) {
        return false;
    }
    mark(pane, at::OVERLAY_DIRTY_TRANSFORM);
    true
}

pub(super) fn set_visible(pane: u64, visible: bool) {
    if let Some(flags) = at::OVERLAY_VISIBILITY.read(pane) {
        let next = if visible { flags | 1 } else { flags & !1 };
        if next != flags {
            let _ = at::OVERLAY_VISIBILITY.write(pane, next);
        }
    }
}

pub(super) fn set_alpha(pane: u64, alpha: f32) -> bool {
    if at::OVERLAY_LOCAL_ALPHA.read(pane) == Some(alpha) {
        return true;
    }
    if !at::OVERLAY_LOCAL_ALPHA.write(pane, alpha) {
        return false;
    }
    mark(pane, at::OVERLAY_DIRTY_ALPHA);
    true
}

pub(super) fn mark(pane: u64, dirty: u32) {
    if let Some(flags) = at::OVERLAY_DIRTY.read(pane) {
        let _ = at::OVERLAY_DIRTY.write(pane, flags | dirty);
    }
}

pub(super) struct PaneTable {
    pub(super) panes: u64,
    pub(super) count: usize,
    names: u64,
    resource: u64,
}

impl PaneTable {
    pub(super) fn read(table: u64, layout: &str) -> Option<Self> {
        let resource = at::OVERLAY_RESOURCE.read_ptr(table)?;
        let name = at::OVERLAY_NAME.read_ptr(resource)?;
        if text_at(name, 32) != layout {
            return None;
        }
        let panes = at::OVERLAY_PANES.read_ptr(table)?;
        let names = at::OVERLAY_PANE_NAMES.read_ptr(resource)?;
        let count = usize::from(at::OVERLAY_PANE_COUNT.read(table)?);
        Some(Self { panes, count, names, resource })
    }

    pub(super) fn index(&self, wanted: &str) -> Option<usize> {
        (0..self.count)
            .find(|&i| mem::read_ptr(self.names, 8 * i as u64).is_some_and(|name| text_at(name, 32) == wanted))
    }

    pub(super) fn pane(&self, name: &str) -> Option<u64> {
        self.panes.checked_add(self.index(name)? as u64 * at::OVERLAY_PANE_SIZE)
    }

    /// The resource keeps a pointer per pane record at +0x28. Its parent is an index in the live pane array.
    pub(super) fn parent(&self, name: &str) -> Option<u64> {
        let records = mem::read_ptr(self.resource, 0x28)?;
        let record = mem::read_ptr(records, self.index(name)? as u64 * 8)?;
        let parent = u64::from(mem::read::<u32>(record, 0x28)?);
        (parent < self.count as u64).then(|| self.panes + parent * at::OVERLAY_PANE_SIZE)
    }
}
