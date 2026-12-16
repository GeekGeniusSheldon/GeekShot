//! What the Debug tab's tools read and write in the game: Link's record and his character controller, the gameplay
//! camera's view, the world clock. Build e0f3ccfa's addresses.

use guest::GameFn;

use crate::mem::Field;

// ---- Link's record ----

/// The actor's components.
pub const ACTOR_COMPONENTS: Field<u64> = Field::new(624);
/// The components' movement.
pub const COMPONENTS_MOVEMENT: Field<u64> = Field::new(800);
/// The movement's actor: it points back at Link's actor.
pub const MOVEMENT_ACTOR: Field<u64> = Field::new(24);
/// The movement is this far into the player's record (the record [`crate::session::is_player`] checks).
pub const MOVEMENT_IN_PLAYER: u64 = 0x1d50;
/// Where the guest's heap starts (`HOS_HEAP_BASE`): a movement below it plus [`MOVEMENT_IN_PLAYER`] is no record.
pub const HEAP_BASE: u64 = 0x10_0000_0000;
/// Link's position, three floats (`+0x31c`). (also layout::travel)
pub const ACTOR_POS: u64 = 796;
/// The x of the way Link faces (his yaw is `atan2(x, z)`).
pub const ACTOR_FACING_X: Field<f32> = Field::new(816);
/// ... its z.
pub const ACTOR_FACING_Z: Field<f32> = Field::new(840);

// ---- his character controller (the one OneShotPhysicsCctChangePosition moves) ----

/// The pointers followed from his components to his controller, in order.
pub const CONTROLLER_CHAIN: [u64; 4] = [80, 32, 16, 8];
/// The controller's vtable: what the chain ends at is his controller only when its first word is this (0: this build
/// names none, and the chain ends at nothing we call a controller).
pub fn cct_vtable() -> u64 {
    crate::locations::Location::actors_cctVtable.addr()
}
/// The vtable's slot of the position change (the named location actors.cctChangePosition when it is this build's).
pub const CONTROLLER_MOVE_SLOT: u64 = 0xe8;
/// The room below the stack pointer the new position is put in (x1 points at it; the call's stack is there).
pub const PUT_GAP: u64 = 16;

// ---- the gameplay camera ----

/// The camera manager's holder (0: this build names none, so there is no manager to read).
pub fn camera_holder() -> u64 {
    crate::locations::Location::camera_managerHolder.addr()
}
/// The manager's camera count.
pub const CAMERA_COUNT: Field<u32> = Field::new(32);
/// The manager's camera list (camera zero first).
pub const CAMERA_LIST: Field<u64> = Field::new(40);
/// A camera's view.
pub const CAMERA_VIEW: Field<u64> = Field::new(120);
/// The gameplay view's vtable: camera zero's view is the gameplay one only while it is this type (in a cutscene it
/// can be another object, whose floats mean nothing). The same matrix routine serves other cameras too. (0: this build
/// names none, and no view is taken for the gameplay one.)
pub fn view_vtable() -> u64 {
    crate::locations::Location::camera_lookAtVtable.addr()
}
/// The view's matrix: world to view, row-major 3x4 floats, rows right, up and back, column 3 `-dot(row, eye)`.
pub const VIEW_MATRIX: u64 = 8;
/// The matrix's first row's x (the camera's right, x) ...
pub const VIEW_RIGHT_X: Field<f32> = Field::new(8);
/// ... and z.
pub const VIEW_RIGHT_Z: Field<f32> = Field::new(16);
/// The view's eye, three doubles.
pub const VIEW_EYE: u64 = 96;
/// The view's target, three doubles.
pub const VIEW_TARGET: u64 = 120;

// ---- the pose matrix the flight turns (player.pose's and player.flightRotation's) ----

/// A rotation row's stride: four floats a row, the first three the rotation.
pub const ROTATION_ROW_STRIDE: u64 = 16;

// ---- the world clock ----

/// The world's clock (the world is the one the named location state.world holds): 0 while it has none, and the
/// clock is not set then.
pub const WORLD_CLOCK: Field<u64> = Field::new(0x510);
/// `ExecuteWmSetTime`'s call: (world, seconds since midnight). (0: this build names none, and the caller refuses.)
pub fn set_time() -> GameFn {
    GameFn(crate::locations::Location::debug_setTime.addr())
}

/// The clock setter of a fake build, named in the table the way a real build's names its own. Tests only.
#[cfg(test)]
pub fn fake_functions() {
    crate::locations::fake::set(crate::locations::Location::debug_setTime, FAKE_SET_TIME);
}

/// Where a fake build's clock setter stands (nobody maps it: it is only ever called through the fake host).
#[cfg(test)]
pub const FAKE_SET_TIME: u64 = 0x9e00_2000;

// ---- the Cheats page's pouch edits (actions 200 and up) ----

/// The pouch contents the pouch edit changes, by its action's `(action - 200) / 32`.
pub const POUCH_EDIT_ITEMS: [&str; 5] =
    ["Item_DekuSeed", "Item_DekuNut", "Item_DekuStick", "Item_Bomb", "Item_Arrow_Normal"];

// ---- Link's own speeds (his gait, `player.speeds`) ----

/// The build the speeds below are this game's for (1.1.1): on another, his gait is not classed and his speeds are not
/// known.
pub const SPEEDS_BUILD: &str = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348";
/// The child's run, in metres a second: the forward speed the game sets on his character controller at a full run.
/// The game's own speed, measured in runs on 1.1.1 (his velocity's length at a full run on flat ground).
pub const RUN_CHILD: f32 = 4.5;
/// The adult's run, in metres a second, measured as [`RUN_CHILD`].
pub const RUN_ADULT: f32 = 5.4;
/// His sprint, as a multiple of his run (either age), measured in the same runs.
pub const SPRINT_OF_RUN: f32 = 1.18;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_matrix_rows_fit_the_view() {
        assert_eq!(VIEW_RIGHT_X.offset(), VIEW_MATRIX);
        const { assert!(VIEW_MATRIX + 48 <= VIEW_EYE, "the matrix is before the eye") }
        assert_eq!(VIEW_TARGET, VIEW_EYE + 24);
        assert_eq!(ACTOR_POS, 0x31c);
    }
}
