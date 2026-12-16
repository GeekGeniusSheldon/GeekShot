//! The layout of camera: the few fields of the game's a mod's camera rig writes.
//!
//! The camera service ([`crate::camera`]) is handed what it records by the sites that already sit on the game's
//! camera: the free camera's view site (camera zero's view, after the game's own camera update) gives its eye, target
//! and view matrix, and the field of view's lens site gives the projection's vertical angle. It reads none of that
//! itself.
//!
//! What a rig writes: the player camera's yaw at `camera.update` (below), and the near plane of the gameplay
//! projection at the lens site. The site (`camera.lens`, in f_804e48c0 at +0xa38, build e0f3ccfa) is after `ldr s0,
//! [x19, #0x13c]`, and the next instruction stores the angle with `str s0, [x20, #0xa0]`: x20 is the camera's
//! `sead::PerspectiveProjection` there, whose angle is at +0xa0. The rest of the projection's layout is sead's own and agrees with what the repository already reads of it: +0x8 its
//! dirty byte (the same update's `strb w21, [x20, #8]` at `wide.cameraRatio`), the near plane at +0x98 and the far at
//! +0x9c just before the angle, the half-angle's sine, cosine and tangent after it, and the ratio at +0xb0
//! (`wide.projectionRatio`'s `ldp s0, s1, [x0, #0xac]`, the tangent and the ratio). Read from the code, not yet seen in
//! a run.
//!
//! The player camera (`camera.update`, f_80644c80's entry, x0) is the one [`crate::camera::mouse`] turns with the mouse:
//! its pitch limits at +0x178, its pitch at +0x18c and its yaw at +0x1a4 (degrees; the yaw falls as the view turns
//! right, wrapped at 180), its state at +0x204 (3 while it follows Link by itself, 4 while the player turns it; any
//! other, another camera draws). Found there with write watchpoints; the same fields, read the same way.

use crate::mem::Field;

/// `camera.update`: the register holding the player camera.
pub const PLAYER_CAMERA_REG: usize = 0;
/// Of the player camera: its lowest and highest pitch (two f32, degrees). (also crate::camera::mouse)
pub const PLAYER_CAMERA_LIMITS: u64 = 0x178;
/// Of the player camera: its pitch (f32, degrees). (also crate::camera::mouse)
pub const PLAYER_CAMERA_PITCH: Field<f32> = Field::new(0x18c);
/// Of the player camera: the pitch it draws less +0x18c, blended out after another camera (f32, degrees): the camera
/// draws +0x18c plus (1 - its blend) times this (f_80644c80 at 80646ba0). (crate::camera::mouse, the aim's end)
pub const PLAYER_CAMERA_PITCH_BLEND: Field<f32> = Field::new(0x190);
/// Of the player camera: its yaw (f32, degrees). (also crate::camera::mouse)
pub const PLAYER_CAMERA_YAW: Field<f32> = Field::new(0x1a4);
/// Of the player camera: its state (u32). (also crate::camera::mouse)
pub const PLAYER_CAMERA_STATE: Field<u32> = Field::new(0x204);
/// The player camera's states while it is the view: following Link by itself, and turned by the player.
pub const PLAYER_CAMERA_FREE: [u32; 2] = [3, 4];
/// Of the player camera: its state block, as an input recording keeps it (14 words from the limits on).
pub const PLAYER_CAMERA_BLOCK: u64 = PLAYER_CAMERA_LIMITS;
/// Of the object at `camera.viewInputs`: the player camera's inputs, as an input recording keeps them (13 words).
pub const VIEW_INPUTS_AT: u64 = 0x45c;

/// `camera.lens`: the register holding the gameplay camera's perspective projection.
pub const LENS_PROJECTION_REG: usize = 20;
/// Of a perspective projection: its dirty byte; not 0, its matrix is built again before it is used.
pub const PROJECTION_DIRTY: Field<u8> = Field::new(0x8);
/// Of a perspective projection: the near plane, in metres (f32).
pub const PROJECTION_NEAR: Field<f32> = Field::new(0x98);
/// Of a perspective projection: the vertical angle, in radians (f32): what the lens site's next instruction stores.
pub const PROJECTION_ANGLE: Field<f32> = Field::new(0xa0);

/// `camera.lens` (after the camera update loads its vertical angle into s0; x19 the camera), before the game builds its
/// projection (including the cached half-angle tangent CPU culling uses): the gameplay view's angle, its camera, and
/// the links that tell camera zero's gameplay view from the others ([`crate::camera::lens`]).
pub mod lens {
    use crate::mem::Field;

    /// The camera, at the site.
    pub const CAMERA_REG: usize = 19;
    /// The vertical angle the game just loaded, in radians (`s0`).
    pub const ANGLE_VREG: usize = 0;
    /// A camera's views.
    pub const CAMERA_VIEWS: Field<u64> = Field::new(0x18);
    /// The views' first: the view the camera builds.
    pub const VIEWS_FIRST: Field<u64> = Field::new(8);
    /// The vtable of `sead::LookAtCamera`: only such a view is a gameplay view (0: this build names none, and then
    /// no view is the gameplay one).
    pub fn look_at_camera_vtable() -> u64 {
        crate::locations::Location::camera_lookAtVtable.addr()
    }
    /// The pointer to CameraMgr's pointer (0: this build names none, so there is no manager to read; the free view
    /// makes the same check).
    pub fn camera_mgr_holder() -> u64 {
        crate::locations::Location::camera_managerHolder.addr()
    }
    /// CameraMgr's count of cameras.
    pub const CAMERA_MGR_COUNT: Field<u32> = Field::new(32);
    /// CameraMgr's cameras: the first is camera zero, the one that supplies the gameplay view.
    pub const CAMERA_MGR_CAMERAS: Field<u64> = Field::new(40);
    /// A camera's view (camera zero's is the gameplay view).
    pub const CAMERA_VIEW: Field<u64> = Field::new(120);
    /// A camera's own ratio (16:9 the main ones, another for a portrait): the update's `ldr s0, [x19, #0x140]`, the
    /// field after the angle's.
    pub const CAMERA_RATIO: Field<f32> = Field::new(0x140);
    /// 16:9, the game's ratio.
    pub const SIXTEEN_NINE: f32 = 16.0 / 9.0;
    /// A ratio within this of 16:9 is 16:9.
    pub const RATIO_NEAR: f32 = 0.01;
    /// The smallest vertical lens a scaled angle keeps: 5 degrees, in radians.
    pub const ANGLE_MIN: f32 = 0.087_266_46;
    /// The largest: 140 degrees, in radians.
    pub const ANGLE_MAX: f32 = 2.443_461;
    /// An angle at or past this (pi) is no lens.
    pub const ANGLE_PI: f32 = core::f32::consts::PI;
}

/// The player camera's other nodes that the native mouse turns ([`crate::camera::mouse`]'s `nodes`): the aim, the
/// locked-on aim and Z-targeting, each a node with the camera state they share at +0x20. Found with write watchpoints
/// and read from their updates (build e0f3ccfa); the sites' comments in `game/sites/sites.toml` say where.
pub mod nodes {
    use crate::mem::Field;

    /// Of any of these nodes: the camera state the player camera's nodes share.
    pub const SHARED: Field<u64> = Field::new(0x20);
    /// Of the shared state: the flags with which the aim's update turns by nothing (bits 30 and 53).
    pub const SHARED_FLAGS: Field<u64> = Field::new(0x218);
    /// ... those two bits.
    pub const SHARED_NO_INPUT: u64 = (1 << 30) | (1 << 53);
    /// Of the shared state: the view's yaw, which the aim reads each frame (f32, degrees).
    pub const SHARED_YAW: Field<f32> = Field::new(0x52c);
    /// Of the shared state: the point the view looks at and the eye (three f32 each): the view's pitch is their
    /// difference's, as f_80738800 reads it.
    pub const SHARED_VIEW_TO: u64 = 0x450;
    /// ... the eye.
    pub const SHARED_VIEW_FROM: u64 = 0x45c;
    /// Of the shared state: with this bit of the first byte and one of the second's, the game masks the stick
    /// (f_82b8e1f0): the locked-on aim and Z-targeting turn by nothing.
    pub const SHARED_MASK_A: Field<u8> = Field::new(0x7db);
    /// ... the first byte's bit.
    pub const SHARED_MASK_A_BIT: u8 = 0x10;
    /// ... the second byte.
    pub const SHARED_MASK_B: Field<u8> = Field::new(0x7d5);
    /// ... its bits, one of which is enough.
    pub const SHARED_MASK_B_BITS: u8 = 0x48;

    /// The aiming node (ExecutePlayerCameraAiming, `camera.aim`): its pitch's goal (f32, degrees).
    pub const AIM_PITCH_GOAL: Field<f32> = Field::new(0x18c);
    /// ... its yaw's goal.
    pub const AIM_YAW_GOAL: Field<f32> = Field::new(0x190);
    /// ... its pitch, which follows the goal.
    pub const AIM_PITCH: Field<f32> = Field::new(0x194);
    /// ... what the aim's start differs from the view's pitch by, blended in (f_827bfed0, the aim's start, is its only
    /// writer: a new value is a new aim).
    pub const AIM_BLEND: Field<f32> = Field::new(0x198);
    /// ... its lowest and highest pitch (two f32).
    pub const AIM_LIMITS: u64 = 0x224;

    /// The locked-on aim (ExecutePlayerCameraLockOnAimingAt, `camera.lockOnAim`): the view's pitch and yaw, which ease
    /// toward the target's direction plus the offsets (f32, degrees).
    pub const LOCK_AIM_VIEW_PITCH: Field<f32> = Field::new(0x1c0);
    /// ... the view's yaw.
    pub const LOCK_AIM_VIEW_YAW: Field<f32> = Field::new(0x1c4);
    /// ... the pitch's offset the stick turns.
    pub const LOCK_AIM_PITCH: Field<f32> = Field::new(0x1d0);
    /// ... the yaw's offset the stick turns.
    pub const LOCK_AIM_YAW: Field<f32> = Field::new(0x1d4);
    /// ... the pitch offset's limits (two f32).
    pub const LOCK_AIM_PITCH_LIMITS: u64 = 0x1d8;
    /// ... the yaw offset's limits (two f32).
    pub const LOCK_AIM_YAW_LIMITS: u64 = 0x1e0;
    /// ... the limits of the pitch toward the target plus the pitch's offset (two f32).
    pub const LOCK_AIM_TOWARD_LIMITS: u64 = 0x1a4;
    /// ... the pitch toward the target.
    pub const LOCK_AIM_TOWARD: Field<f32> = Field::new(0x1ac);

    /// Z-targeting's node (ExecutePlayerCameraLockOn and ExecutePlayerCameraTarget, `camera.lockOn`): its pitch.
    pub const LOCK_ON_PITCH: Field<f32> = Field::new(0xd8);
    /// ... its yaw's offset from the direction behind Link.
    pub const LOCK_ON_YAW: Field<f32> = Field::new(0xec);
    /// ... its mode: 2 as it begins, 0 while the game turns it, 1 once the right stick has (the player's).
    pub const LOCK_ON_MODE: Field<i32> = Field::new(0x164);
    /// The player's mode, in which the right stick turns the view.
    pub const LOCK_ON_PLAYERS: u32 = 1;
    /// The vtable of LockOn's node (0: this build names none, and the log says "unknown").
    pub fn lock_on_vtable() -> u64 {
        crate::locations::Location::camera_lockOnVtable.addr()
    }
    /// ... and Target's.
    pub fn target_vtable() -> u64 {
        crate::locations::Location::camera_targetVtable.addr()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_projection_is_seads() {
        // (near, far, then the angle; the ratio 0x10 after it, sine, cosine and tangent between: the widescreen mod's
        // layout checks that one)
        assert_eq!(PROJECTION_NEAR.offset() + 8, PROJECTION_ANGLE.offset());
    }
}
