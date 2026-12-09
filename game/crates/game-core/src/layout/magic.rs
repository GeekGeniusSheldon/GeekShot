//! The native magic meter's save context, player component and HUD widget (build e0f3ccfa).

use crate::mem::Field;

/// The component's vtable, checked against the located native magic vtable.
pub const COMPONENT_VTABLE: Field<u64> = Field::new(0);
/// The Link actor owning the component.
pub const COMPONENT_OWNER: Field<u64> = Field::new(0x18);
/// Above zero while the native component refuses a refill.
pub const REFILL_GUARD: Field<i32> = Field::new(0x1b90);
/// The displayed value as the native animation advances.
pub const DISPLAY_VALUE: Field<i32> = Field::new(0x1bbc);
/// The current displayed amount read by the full-meter widget.
pub const WIDGET_CURRENT: Field<i32> = Field::new(0x88);
/// The widget's maximum amount.
pub const WIDGET_CAPACITY: Field<i32> = Field::new(0x8c);
